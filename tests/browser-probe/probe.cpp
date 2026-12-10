#include <browser-panel.hpp>
#include "script-gate.hpp"
#include "script-guard.hpp"
#include "hidden-start.hpp"
#include <QApplication>
#include <QMainWindow>
#include <QDialog>
#include <QDockWidget>
#include <QVBoxLayout>
#include <QTimer>
#include <QDir>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>

class BrowserOwner : public QWidget {
public:
  QCefWidget *browser = nullptr;
  ~BrowserOwner() override { std::puts("PROBE owner destructor"); delete browser; }
};

class Relay : public QObject {
  Q_OBJECT
public:
  using QObject::QObject;
  std::function<void()> onUrl, onTitle;
public slots:
  void url(const QString &) { onUrl(); }
  void title(const QString &) { onTitle(); }
};

// #304: the plugin's timers call executeJavaScript every few milliseconds while the page reloads,
// changes URL, sits under a nested dialog loop, and closes. "gate" routes every call through the
// plugin's ScriptGate (src/script-gate.hpp) and counts what it sent and dropped in each phase;
// "ungated" makes the same calls straight into obs-browser, as the plugin did on Windows before.
struct GateRun {
  static constexpr const char *phases[] = {"load", "reload", "navigate", "dialog", "close"};
  int phase = 0;
  long sent[5] = {};
  long dropped[5] = {};
  int urls[5] = {};
  int titles[5] = {};
  void report() const
  {
    for (int i = 0; i < 5; ++i)
      std::printf("PROBE gate phase=%s sent=%ld dropped=%ld urls=%d titles=%d\n", phases[i], sent[i], dropped[i],
                  urls[i], titles[i]);
    std::fflush(stdout);
  }
};

static void runGate(QApplication &app, QMainWindow &main, QDockWidget *dock, BrowserOwner *owner,
                    bool gated, std::unique_ptr<QCefCookieManager> &cookies,
                    std::unique_ptr<QCef> &cef)
{
  auto *run = new GateRun;
  auto *gate = new ScriptGate;
  gate->loading(); // as SignalDock: shut until the first page reports its title
  QCefWidget *browser = owner->browser;
  // String-based connections, as the plugin makes them: obs-browser exports no metaobject symbols.
  auto *relay = new Relay(&app);
  relay->onUrl = [run, gate] {
    ++run->urls[run->phase];
    gate->loading();
  };
  relay->onTitle = [run, gate] {
    ++run->titles[run->phase];
    gate->titleSeen();
  };
  QObject::connect(browser, SIGNAL(urlChanged(QString)), relay, SLOT(url(QString)));
  QObject::connect(browser, SIGNAL(titleChanged(QString)), relay, SLOT(title(QString)));
  // The plugin's 100 ms audio timer, much faster, so the not-ready window is hit every time.
  auto *hammer = new QTimer(&app);
  hammer->setInterval(2);
  QObject::connect(hammer, &QTimer::timeout, &app, [run, gate, browser, gated] {
    if (gated && !gate->open()) {
      ++run->dropped[run->phase];
      return;
    }
    browser->executeJavaScript("void window.roadieProbe;");
    ++run->sent[run->phase];
  });
  hammer->start();
  QTimer::singleShot(3000, &app, [run, browser] {
    run->phase = 1;
    std::puts("PROBE phase reload");
    browser->executeJavaScript("location.reload();");
  });
  QTimer::singleShot(6000, &app, [run, browser] {
    run->phase = 2;
    std::puts("PROBE phase navigate");
    // Another site (localhost, not 127.0.0.1), so Chromium swaps the page into a new renderer.
    browser->executeJavaScript("location.href='http://localhost:'+location.port+'/gate-next';");
  });
  QTimer::singleShot(9000, &app, [run, &main] {
    run->phase = 3;
    std::puts("PROBE phase dialog");
    std::fflush(stdout);
    QDialog dialog(&main);
    dialog.setAttribute(Qt::WA_DontShowOnScreen);
    QTimer::singleShot(1000, &dialog, &QDialog::accept);
    dialog.exec();
    std::puts("PROBE dialog closed");
  });
  QTimer::singleShot(12000, &app, [run, gate, browser] {
    run->phase = 4;
    std::puts("PROBE phase close");
    std::fflush(stdout);
    gate->close();
    browser->closeBrowser();
  });
  QTimer::singleShot(13500, &app, [&app, run, hammer, dock, &cookies, &cef] {
    hammer->stop();
    run->report();
    delete dock;
    std::puts("PROBE dock destroyed");
    cookies->FlushStore();
    cookies.reset();
    cef.reset();
    QTimer::singleShot(500, &app, &QApplication::quit);
  });
}

// #428: the page loses its main frame with no word to the plugin, while a timer keeps calling in, the
// way the 1.1.3 and 1.1.4 crash reports show it (SignalDock::publish -> runScript -> executeJavaScript,
// gate open). Two ways: the page's renderer exits ("kill": run.py ends the renderer process when the
// phase starts, as a renderer crash or an out-of-memory kill would; no urlChanged), and the
// browser is closed and built again under the running timer ("rebuild": closeBrowser, then the show
// event that makes obs-browser create a new one, whose frame comes later on CEF's own thread).
// Neither makes CEF 127 hand back a null frame in this probe (the frame object outlives its
// renderer), so a third phase ("null-frame") makes the exact fault obs-browser makes on a null
// frame, a virtual call through an empty pointer, from the same timer in the same process.
// "frameless" sends every call through the plugin's ScriptGuard (src/script-guard.hpp) and, like
// SignalDock::frameLost, shuts the gate on a dropped call and reloads the page after a second one;
// it must keep running and count the dropped calls. "frameless-control" makes the same calls
// straight into obs-browser, as 1.1.4 did: OBS's c0000005 when the frame is missing.
struct FramelessRun {
  static constexpr const char *phases[] = {"load", "kill", "rebuild", "null-frame", "after"};
  int phase = 0;
  long sent[5] = {};
  long frameless[5] = {};
  long shut[5] = {};
  int titles[5] = {};
  int reloads[5] = {};
  int streak = 0;
  bool noFrame = false;
  void report() const
  {
    for (int i = 0; i < 5; ++i)
      std::printf("PROBE frameless phase=%s sent=%ld frameless=%ld shut=%ld titles=%d reloads=%d\n", phases[i], sent[i],
                  frameless[i], shut[i], titles[i], reloads[i]);
    std::fflush(stdout);
  }
};

// What QCefWidgetInternal::executeJavaScript does when CEF returns no main frame:
// frame->GetURL() through an empty CefRefPtr, a virtual call that reads address 0.
struct FrameLike {
  virtual ~FrameLike() = default;
  virtual std::string url() const = 0;
};
static FrameLike *volatile missingFrame = nullptr;
static void callMissingFrame(void *) { (void)missingFrame->url(); }

static void runFrameless(QApplication &app, QDockWidget *dock, BrowserOwner *owner, bool guarded,
                         std::unique_ptr<QCefCookieManager> &cookies, std::unique_ptr<QCef> &cef)
{
  auto *run = new FramelessRun;
  auto *gate = new ScriptGate;
  gate->loading();
  QCefWidget *browser = owner->browser;
  auto *relay = new Relay(&app);
  relay->onUrl = [gate] { gate->loading(); };
  relay->onTitle = [run, gate] {
    ++run->titles[run->phase];
    run->streak = 0;
    gate->titleSeen();
  };
  QObject::connect(browser, SIGNAL(urlChanged(QString)), relay, SLOT(url(QString)));
  QObject::connect(browser, SIGNAL(titleChanged(QString)), relay, SLOT(title(QString)));
  auto *hammer = new QTimer(&app);
  hammer->setInterval(2);
  QObject::connect(hammer, &QTimer::timeout, &app, [run, gate, browser, guarded] {
    if (!gate->open()) {
      ++run->shut[run->phase];
      return;
    }
    const std::string script = "void window.roadieProbe;";
    if (!guarded) {
      if (run->noFrame)
        callMissingFrame(nullptr);
      else
        browser->executeJavaScript(script);
      ++run->sent[run->phase];
      return;
    }
    const bool reached = run->noFrame ? ScriptGuard::run(callMissingFrame, nullptr)
                                      : ScriptGuard::executeJavaScript(browser, script);
    if (reached) {
      run->streak = 0;
      ++run->sent[run->phase];
      return;
    }
    ++run->frameless[run->phase];
    gate->frameLost();
    if (++run->streak >= 2) {
      run->streak = 0;
      ++run->reloads[run->phase];
      std::puts("PROBE frameless reload");
      browser->reloadPage();
    }
  });
  hammer->start();
  QTimer::singleShot(3000, &app, [run] {
    run->phase = 1;
    std::puts("PROBE phase kill"); // run.py ends the page's renderer process now
    std::fflush(stdout);
  });
  QTimer::singleShot(12000, &app, [run, browser] {
    run->phase = 2;
    std::puts("PROBE phase rebuild");
    std::fflush(stdout);
    browser->closeBrowser();
    HiddenStart::start(browser); // the show event: obs-browser builds a new browser on CEF's thread
  });
  QTimer::singleShot(18000, &app, [run] {
    run->phase = 3;
    std::puts("PROBE phase null-frame");
    std::fflush(stdout);
    run->noFrame = true;
  });
  QTimer::singleShot(22000, &app, [run] {
    run->noFrame = false;
    run->phase = 4;
    std::puts("PROBE phase after");
    std::fflush(stdout);
  });
  QTimer::singleShot(25000, &app, [&app, run, gate, hammer, browser, dock, &cookies, &cef] {
    hammer->stop();
    run->report();
    gate->close();
    browser->closeBrowser();
    delete dock;
    std::puts("PROBE dock destroyed");
    cookies->FlushStore();
    cookies.reset();
    cef.reset();
    QTimer::singleShot(500, &app, &QApplication::quit);
  });
}

// A Roadie Signal dock closed when OBS starts. obs-browser creates a page's browser only on its
// first show, so "hidden-control" (the old plugin) must never load the page; "hidden" sends the
// plugin's own HiddenStart (src/hidden-start.hpp) and must load it and run scripts in it while the
// dock stays closed. Then the dock opens, as the streamer would, and the page must not load again.
static void runHidden(QApplication &app, QDockWidget *dock, BrowserOwner *owner, bool start,
                      std::unique_ptr<QCefCookieManager> &cookies, std::unique_ptr<QCef> &cef)
{
  QCefWidget *browser = owner->browser;
  auto *relay = new Relay(&app);
  auto *titles = new int(0);
  relay->onUrl = [] {};
  relay->onTitle = [titles] { ++*titles; };
  QObject::connect(browser, SIGNAL(urlChanged(QString)), relay, SLOT(url(QString)));
  QObject::connect(browser, SIGNAL(titleChanged(QString)), relay, SLOT(title(QString)));
  if (start)
    QTimer::singleShot(500, &app, [browser] {
      std::puts("PROBE hidden start");
      HiddenStart::start(browser);
    });
  QTimer::singleShot(4000, &app, [browser, dock, titles] {
    std::printf("PROBE hidden closed visible=%d titles=%d\n", dock->isVisible() ? 1 : 0, *titles);
    std::fflush(stdout);
    // The plugin's frames arrive this way; the request proves the hidden page ran the script.
    browser->executeJavaScript("fetch('/hidden-script');");
  });
  QTimer::singleShot(6000, &app, [dock] {
    std::puts("PROBE hidden open dock");
    dock->show();
  });
  QTimer::singleShot(9000, &app, [&app, browser, dock, titles, &cookies, &cef] {
    std::printf("PROBE hidden opened visible=%d titles=%d\n", dock->isVisible() ? 1 : 0, *titles);
    std::fflush(stdout);
    browser->closeBrowser();
    delete dock;
    std::puts("PROBE dock destroyed");
    cookies->FlushStore();
    cookies.reset();
    cef.reset();
    QTimer::singleShot(500, &app, &QApplication::quit);
  });
}

int main(int argc, char **argv)
{
  if (argc != 5) return 2;
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  std::printf("PROBE OBS %s Qt %s\n", obs_get_version_string(), qVersion());
  const QString host = QString::fromLocal8Bit(argv[1]);
  const QByteArray profile = QDir(QString::fromLocal8Bit(argv[2])).absolutePath().toUtf8();
  QDir().mkpath(QString::fromUtf8(profile));
  const std::string url = argv[3];
  const std::string mode = argv[4];
  const bool preclose = mode == "preclose";
  if (!obs_startup("en-US", profile.constData(), nullptr)) return 3;
  obs_module_t *module = nullptr;
  const QByteArray dll = (host + "/obs-plugins/64bit/obs-browser.dll").toUtf8();
  const QByteArray data = (host + "/data/obs-plugins/obs-browser").toUtf8();
  if (obs_open_module(&module, dll.constData(), data.constData()) != MODULE_SUCCESS || !obs_init_module(module)) return 4;
  std::unique_ptr<QCef> cef(obs_browser_init_panel());
  if (!cef) return 5;
  cef->init_browser();
  if (!cef->wait_for_browser_init()) return 6;
  std::unique_ptr<QCefCookieManager> cookies(cef->create_cookie_manager("roadie-signal/browser-cookies", true));
  if (!cookies) return 7;
  QMainWindow main;
  main.setAttribute(Qt::WA_DontShowOnScreen);
  auto *dock = new QDockWidget("Probe", &main);
  auto *owner = new BrowserOwner;
  auto *layout = new QVBoxLayout(owner);
  owner->browser = cef->create_widget(owner, url, cookies.get());
  layout->addWidget(owner->browser);
  dock->setWidget(owner);
  main.addDockWidget(Qt::RightDockWidgetArea, dock);
  main.resize(400, 300);
  const bool hidden = mode == "hidden" || mode == "hidden-control";
  if (hidden)
    dock->hide(); // a dock unticked under Docks: OBS keeps the widget, hidden
  main.show();
  if (hidden) {
    runHidden(app, dock, owner, mode == "hidden", cookies, cef);
  } else if (mode == "gate" || mode == "ungated") {
    runGate(app, main, dock, owner, mode == "gate", cookies, cef);
  } else if (mode == "frameless" || mode == "frameless-control") {
    runFrameless(app, dock, owner, mode == "frameless", cookies, cef);
  } else {
    QTimer::singleShot(4000, &app, [&] { std::printf("PROBE flush %d\n", cookies->FlushStore()); });
    QTimer::singleShot(5000, &app, [&] {
      std::printf("PROBE closing mode=%s\n", preclose ? "preclose" : "parent-delete");
      std::fflush(stdout);
      QTimer::singleShot(0, &main, [&main] {
        std::puts("PROBE pending main-window paint");
        std::fflush(stdout);
        main.resize(420, 320);
        main.grab();
        std::puts("PROBE paint finished");
      });
      if (preclose) owner->browser->closeBrowser();
      delete dock;
      std::puts("PROBE dock destroyed");
      cookies->FlushStore();
      cookies.reset();
      cef.reset();
      QTimer::singleShot(500, &app, &QApplication::quit);
    });
  }
  app.exec();
  obs_shutdown();
  std::puts("PROBE clean shutdown");
  return 0;
}

#include "probe.moc"
