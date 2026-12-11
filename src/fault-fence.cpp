#include "fault-fence.hpp"
#include "versions.hpp"
#include <obs-module.h>
#include <QDateTime>
#include <QString>
#include <QStringList>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

constexpr int maxFrames = 48;

// What the filter saw, before the stack unwinds. One per thread; a second fault on the same thread
// cannot arrive before the first has been handled.
struct Caught {
  DWORD code = 0;
  void *address = nullptr;
  ULONG_PTR access = 0;
  ULONG_PTR target = 0;
  DWORD thread = 0;
  int frames = 0;
  DWORD64 stack[maxFrames] = {};
};
thread_local Caught caught;

HMODULE moduleOf(const void *address)
{
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCWSTR>(address), &module))
    return nullptr;
  return module;
}

HMODULE ownModule()
{
  static HMODULE own = moduleOf(reinterpret_cast<const void *>(&ownModule));
  return own;
}

// The faulting thread's frames, from the context the fault left (x64 unwind data).
int walk(const CONTEXT *context, DWORD64 *out, int max)
{
#if defined(_M_X64)
  CONTEXT frame = *context;
  int count = 0;
  while (count < max && frame.Rip) {
    out[count++] = frame.Rip;
    DWORD64 base = 0;
    PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(frame.Rip, &base, nullptr);
    if (!function) {
      // A leaf function: its return address is on top of the stack.
      frame.Rip = *reinterpret_cast<DWORD64 *>(frame.Rsp);
      frame.Rsp += 8;
      continue;
    }
    PVOID handlerData = nullptr;
    DWORD64 establisher = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, frame.Rip, function, &frame, &handlerData, &establisher, nullptr);
  }
  return count;
#else
  (void)context;
  (void)out;
  (void)max;
  return 0;
#endif
}

int filter(EXCEPTION_POINTERS *info)
{
  const EXCEPTION_RECORD *record = info->ExceptionRecord;
  if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION && record->ExceptionCode != EXCEPTION_INT_DIVIDE_BY_ZERO)
    return EXCEPTION_CONTINUE_SEARCH;
  // Only a fault in the connector itself or in obs-browser (the call into a dock page). OBS and Qt
  // may hold their own locks when they fault; their crash handler is the right end for those.
  const HMODULE at = moduleOf(record->ExceptionAddress);
  if (!at || (at != ownModule() && at != GetModuleHandleW(L"obs-browser.dll")))
    return EXCEPTION_CONTINUE_SEARCH;
  caught = Caught{};
  caught.code = record->ExceptionCode;
  caught.address = record->ExceptionAddress;
  if (record->NumberParameters >= 2) {
    caught.access = record->ExceptionInformation[0];
    caught.target = record->ExceptionInformation[1];
  }
  caught.thread = GetCurrentThreadId();
  caught.frames = walk(info->ContextRecord, caught.stack, maxFrames);
  return EXCEPTION_EXECUTE_HANDLER;
}

QString moduleName(const void *address, DWORD64 *offset)
{
  const HMODULE module = moduleOf(address);
  if (!module) {
    *offset = reinterpret_cast<DWORD64>(address);
    return QStringLiteral("<unknown>");
  }
  *offset = reinterpret_cast<DWORD64>(address) - reinterpret_cast<DWORD64>(module);
  wchar_t path[MAX_PATH] = {};
  const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
  return QString::fromWCharArray(path, int(length));
}

QString hex(DWORD64 value, int width = 16)
{
  return QStringLiteral("%1").arg(value, width, 16, QLatin1Char('0')).toUpper();
}

// OBS's crash-report layout, so Roadie reads it like any other: the exception, the fault address and
// its module, then the crashed thread's frames as `file!0xaddress`.
QString report(const char *where)
{
  DWORD64 offset = 0;
  const QString faultModule = moduleName(caught.address, &offset);
  QStringList lines;
  lines << QStringLiteral("Unhandled exception: %1").arg(QString::number(caught.code, 16));
  lines << QStringLiteral("Date/Time: %1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd, HH:mm:ss")));
  lines << QStringLiteral("Fault address: %1 (%2)").arg(hex(reinterpret_cast<DWORD64>(caught.address)), faultModule.toLower());
  lines << QStringLiteral("libobs version: %1").arg(QString::fromLatin1(obs_get_version_string()));
  lines << QStringLiteral("Caught by Roadie: OBS kept running. The Roadie connector %1 turned itself off until OBS "
                          "restarts (in %2).")
               .arg(connectorVersion(), QString::fromLatin1(where));
  if (caught.code == EXCEPTION_ACCESS_VIOLATION)
    lines << QStringLiteral("Access: %1 at %2")
                 .arg(caught.access == 0 ? QStringLiteral("read") : caught.access == 1 ? QStringLiteral("write")
                                                                                      : QStringLiteral("execute"),
                      hex(caught.target));
  lines << QString();
  lines << QStringLiteral("Thread %1: (Crashed)").arg(QString::number(caught.thread, 16).toUpper());
  lines << QStringLiteral("Stack            EIP              Address");
  for (int i = 0; i < caught.frames; ++i) {
    DWORD64 frameOffset = 0;
    const QString file = moduleName(reinterpret_cast<const void *>(caught.stack[i]), &frameOffset);
    const QString base = file.section(QLatin1Char('\\'), -1).toLower();
    lines << QStringLiteral("%1 %2 %3!0x%4 (+0x%5)")
                 .arg(hex(i), hex(caught.stack[i]), base, QString::number(caught.stack[i], 16),
                      QString::number(frameOffset, 16));
  }
  lines << QString();
  lines << QStringLiteral("Loaded modules:");
  lines << QStringLiteral("Base Address      Module");
  const HMODULE own = ownModule();
  DWORD64 ignored = 0;
  lines << QStringLiteral("%1 %2").arg(hex(reinterpret_cast<DWORD64>(own)),
                                       moduleName(reinterpret_cast<const void *>(own), &ignored));
  return lines.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");
}

// No C++ object with a destructor lives in this frame, which __try requires.
bool fenced(void (*call)(void *), void *context)
{
  __try {
    call(context);
    return true;
  } __except (filter(GetExceptionInformation())) {
    return false;
  }
}

} // namespace

bool Fence::run(const char *where, void (*call)(void *), void *context)
{
  if (Safety::off())
    return false;
  if (fenced(call, context))
    return true;
  Safety::turnOff(QString::fromLatin1(where), report(where));
  return false;
}

void Fence::faultForTest()
{
  volatile int *nowhere = nullptr;
  *nowhere = 1;
}

#else

bool Fence::run(const char *, void (*call)(void *), void *context)
{
  if (Safety::off())
    return false;
  call(context);
  return true;
}

void Fence::faultForTest() {}

#endif
