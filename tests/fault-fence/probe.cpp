// obs-plugin.md §25.3: the fence catches a fault in its own module and nothing else.
#include "../../src/fault-fence.hpp"
#include "../../src/versions.hpp"
#include <QCoreApplication>
#include <QProcess>
#include <QString>
#include <cstdio>
#include <cstring>
#include <windows.h>

// Stand-ins for the connector (safety.cpp, versions.cpp) and libobs.
static Safety::Mode currentMode = Safety::Mode::Full;
static QString offWhere;
static QString offReport;
static int offCalls = 0;
Safety::Mode Safety::mode() { return currentMode; }
void Safety::turnOff(const QString &where, const QString &report)
{
  currentMode = Safety::Mode::Off;
  offWhere = where;
  offReport = report;
  ++offCalls;
}
QString connectorVersion() { return QStringLiteral("9.9.9"); }
extern "C" const char *obs_get_version_string(void) { return "33.0.3"; }

static int failures = 0;
static void check(bool ok, const char *what)
{
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok)
    ++failures;
}

// A fault in another module: the C runtime's memset writing to address 0.
static int faultElsewhere()
{
  using Memset = void *(*)(void *, int, size_t);
  HMODULE crt = LoadLibraryW(L"ucrtbase.dll");
  auto set = reinterpret_cast<Memset>(GetProcAddress(crt, "memset"));
  if (!set)
    return 3;
  // Inside the fence: it must not catch this one.
  Fence::guard("probe::elsewhere", [set] { set(nullptr, 1, 64); });
  return 0; // reached only if the fence swallowed it
}

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  if (argc > 1 && std::strcmp(argv[1], "--elsewhere") == 0)
    return faultElsewhere();

  bool ran = false;
  check(Fence::guard("probe::fine", [&ran] { ran = true; }) && ran, "a fenced call runs and returns true");

  const bool caught = !Fence::guard("probe::own", [] { Fence::faultForTest(); });
  check(caught, "a fault in the fence's own module is caught");
  check(currentMode == Safety::Mode::Off && offCalls == 1, "a caught fault turns the connector off once");
  check(offWhere == QLatin1String("probe::own"), "the report names the entry point");
  check(offReport.startsWith("Unhandled exception: c0000005"), "the report starts like OBS's");
  check(offReport.contains("Caught by Roadie: OBS kept running."), "the report says it was caught");
  check(offReport.contains("(Crashed)") && offReport.contains("fault-fence-probe.exe!0x"),
        "the crashed thread names the faulting module");
  check(offReport.contains("Loaded modules:"), "the report ends with the module list");

  ran = false;
  check(!Fence::guard("probe::after", [&ran] { ran = true; }) && !ran, "once off, a fenced call does not run");

  QProcess child;
  child.start(QCoreApplication::applicationFilePath(), {"--elsewhere"});
  child.waitForFinished(30000);
  const auto code = static_cast<unsigned>(child.exitCode());
  std::printf("child exit 0x%08x\n", code);
  check(child.exitStatus() == QProcess::CrashExit || code == 0xC0000005u,
        "a fault inside another DLL is not caught (OBS's crash handler gets it)");

  std::printf("%d failure(s)\n", failures);
  return failures ? 1 : 0;
}
