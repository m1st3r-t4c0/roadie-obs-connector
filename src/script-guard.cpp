#include "script-guard.hpp"
#include <browser-panel.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
// A null CefFrame's vtable is read at address 0, so the fault is an access violation reading (or,
// through a null function pointer, executing) the first page. Anything else is not ours to catch.
constexpr ULONG_PTR nullPageEnd = 0x10000;

int nullFrameOnly(const EXCEPTION_POINTERS *info)
{
  const EXCEPTION_RECORD *record = info->ExceptionRecord;
  if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record->NumberParameters < 2)
    return EXCEPTION_CONTINUE_SEARCH;
  const ULONG_PTR kind = record->ExceptionInformation[0]; // 0 read, 1 write, 8 execute
  const ULONG_PTR address = record->ExceptionInformation[1];
  if ((kind == 0 || kind == 8) && address < nullPageEnd)
    return EXCEPTION_EXECUTE_HANDLER;
  return EXCEPTION_CONTINUE_SEARCH;
}

// No C++ object with a destructor lives in this frame, which __try requires. Nothing in
// obs-browser's executeJavaScript is held when the frame is null: its CefRefPtr is empty and the
// URL string is not built yet, so leaving it here leaks nothing.
bool guarded(void (*call)(void *), void *context)
{
  __try {
    call(context);
    return true;
  } __except (nullFrameOnly(GetExceptionInformation())) {
    return false;
  }
}
} // namespace

bool ScriptGuard::run(void (*call)(void *context), void *context) { return guarded(call, context); }
#else
bool ScriptGuard::run(void (*call)(void *context), void *context)
{
  call(context);
  return true;
}
#endif

namespace {
struct Call {
  QCefWidget *browser;
  const std::string *script;
};
} // namespace

bool ScriptGuard::executeJavaScript(QCefWidget *browser, const std::string &script)
{
  if (!browser)
    return false;
  Call call{browser, &script};
  return run([](void *context) {
    auto *each = static_cast<Call *>(context);
    each->browser->executeJavaScript(*each->script);
  }, &call);
}
