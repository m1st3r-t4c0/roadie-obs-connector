#include "signal-dock.hpp"
#include "script-gate.hpp"
#include "script-guard.hpp"
#include "fault-fence.hpp"
#include "safety.hpp"
#include "hidden-start.hpp"
#include "core-update.hpp"
#include "crash-reports.hpp"
#include "obs-commands.hpp"
#include "obs-layout.hpp"
#include "obs-request.hpp"
#include "media-session.hpp"
#include "muffle-filter.hpp"
#include "versions.hpp"
#include "stream-health.hpp"
#include <browser-panel.hpp>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <QJsonDocument>
#include <QApplication>
#include <QEvent>
#include <QThread>
#include <QJsonArray>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
// A native NSAlert (QMessageBox on macOS) runs its own AppKit modal loop that Qt's
// modal bookkeeping and loop level do not always reflect; ask AppKit directly.
static bool nativeModalActive()
{
  using Send = void *(*)(void *, SEL);
  auto send = reinterpret_cast<Send>(objc_msgSend);
  void *appClass = reinterpret_cast<void *>(objc_getClass("NSApplication"));
  if (!appClass)
    return false;
  void *app = send(appClass, sel_registerName("sharedApplication"));
  return app && send(app, sel_registerName("modalWindow")) != nullptr;
}
#endif

static bool scriptsPaused = false;

void roadieSetScriptsPaused(bool paused) { scriptsPaused = paused; }

// CEF can be without a page's main frame (QCefWidget::executeJavaScript then dereferences null):
// while OBS closes, under a modal dialog, and from a nested event loop. In normal running the main
// thread sits at loop level 1. 0.3.3 checked this on macOS only; #304, #338 and #353 are the same
// crash on Windows, so every platform checks it now (script-gate.hpp). Each page also checks its
// own load state (SignalDock::scriptsSafe).
bool roadieScriptsSafe()
{
#ifdef __APPLE__
  return !scriptsPaused && !ScriptGate::nestedOrModal() && !nativeModalActive();
#else
  return !scriptsPaused && !ScriptGate::nestedOrModal();
#endif
}

static QString savedMicrophone()
{
  char *config = obs_module_config_path("settings.json");
  obs_data_t *settings = config ? obs_data_create_from_json_file(config) : nullptr;
  bfree(config);
  if (!settings)
    return QString();
  const QString uuid = QString::fromUtf8(obs_data_get_string(settings, "microphoneUuid"));
  obs_data_release(settings);
  return uuid;
}

SignalDock::SignalDock(QCef *cef, const QString &origin, QCefCookieManager *cookies, QWidget *parent)
    : QWidget(parent), origin_(origin), sessionId_(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  // Settings belong to this plugin. Browser cookies use obs-browser's own
  // configuration root, so its API must receive a relative storage name.
  char *settingsDirectory = obs_module_config_path("");
  if (!settingsDirectory) {
    blog(LOG_WARNING, "[roadie-signal] settings directory is unavailable");
    return;
  }
  const int directoryResult = os_mkdirs(settingsDirectory);
  bfree(settingsDirectory);
  if (directoryResult == MKDIR_ERROR) {
    blog(LOG_WARNING, "[roadie-signal] settings directory could not be created");
    return;
  }
  cookieManager_ = cookies;
  if (!cookieManager_) {
    blog(LOG_WARNING, "[roadie-signal] browser cookie manager is unavailable");
    return;
  }
  browser_ = cef->create_widget(this, (origin_ + "/dock").toStdString(), cookieManager_);
  if (!browser_) {
    blog(LOG_WARNING, "[roadie-signal] browser widget could not be created");
    return;
  }
  layout->addWidget(browser_);
  // #304, hardened: obs-browser creates the CEF browser when the widget is first shown, and its main
  // frame can be missing until that first page commits. The gate starts shut, as for any load, and
  // shuts again on the first show if no page has committed by then (a dock hidden at start).
  gate_.loading();
  browser_->installEventFilter(this);
  // String-based Qt connection avoids linking to obs-browser's private metaobject
  // symbols. The SDK's actual QCefWidget type supplies the virtual browser methods.
  QObject::connect(browser_, SIGNAL(urlChanged(QString)), this, SLOT(navigationChanged(QString)));
  // 0.1.9: the page's only way back to the plugin. browser-panel.hpp exposes no
  // JS-to-native call, so a command rides the document title (see titleChanged).
  QObject::connect(browser_, SIGNAL(titleChanged(QString)), this, SLOT(titleChanged(QString)));
  signInTimer_.setInterval(5000);
  connect(&signInTimer_, &QTimer::timeout, this,
          [this] { Fence::guard("SignalDock::signInIfSignedOut", [this] { signInIfSignedOut(); }); });
  // #412: the mic level four times a second, not ten. Every call into the page is a chance to meet
  // CEF without a main frame, and this timer made most of them. AudioTap keeps the loudest reading
  // between two sends, so no peak is lost; the dock page counts a reading fresh for a second.
  timer_.setInterval(250);
  connect(&timer_, &QTimer::timeout, this, [this] { Fence::guard("SignalDock::publish", [this] { publish(); }); });
  stateTimer_.setInterval(5000);
  connect(&stateTimer_, &QTimer::timeout, this,
          [this] { Fence::guard("SignalDock::publishState", [this] { publishState(); }); });
  // Flush persistent cookies while running. OBS ignores the session-cookie
  // persistence flag; Roadie must issue an expiring cookie to survive restart.
  // Stream health is sampled only while streaming; Roadie folds samples into minutes.
  healthTimer_.setInterval(5000);
  connect(&healthTimer_, &QTimer::timeout, this, [this] {
    Fence::guard("SignalDock::publishHealth", [this] {
      if (obs_frontend_streaming_active())
        publishHealth();
    });
  });
  // 1.1.0: four reads a second of the scene on air; only a change is sent (obs-layout.hpp).
  layoutTimer_.setInterval(250);
  connect(&layoutTimer_, &QTimer::timeout, this,
          [this] { Fence::guard("SignalDock::publishLayout", [this] { publishLayout(); }); });
  // #304: an answer that finds the page not ready waits here, and goes once it is.
  heldTimer_.setInterval(250);
  connect(&heldTimer_, &QTimer::timeout, this,
          [this] { Fence::guard("SignalDock::deliverHeld", [this] { deliverHeld(); }); });
  cookieFlushTimer_.setInterval(30000);
  connect(&cookieFlushTimer_, &QTimer::timeout, this, [this] {
    Fence::guard("SignalDock::flushCookies", [this] {
      if (cookieManager_)
        cookieManager_->FlushStore();
    });
  });
  selectedUuid_ = savedMicrophone();
  // §25.1: a limited connector reads no microphone level.
  if (!Safety::limited())
    audio_.select(selectedUuid_);
  // A freshly constructed browser starts on our exact URL. Every injected script
  // also checks the actual frame origin/path, covering redirects before urlChanged.
  trustedPage_ = true;
  stateTimer_.start();
  cookieFlushTimer_.start();
  if (!Safety::limited()) {
    timer_.start();
    healthTimer_.start();
    layoutTimer_.start();
  }
  // A page nobody can see signs itself in: one behind the page in front, or in a closed dock.
  signInTimer_.start();
  // A dock closed when OBS starts would never load its page, and Roadie would get no OBS data.
  QTimer::singleShot(HiddenStart::delayMs, this,
                     [this] { Fence::guard("SignalDock::startIfHidden", [this] { startIfHidden(); }); });
}

bool SignalDock::initialized() const { return !browser_.isNull(); }

bool SignalDock::scriptsSafe() const
{
  return browser_ && !shutdownPrepared_ && gate_.open() && roadieScriptsSafe();
}

bool SignalDock::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == browser_ && event->type() == QEvent::Show) {
    started_ = true;
    if (!pageSeen_ && !shutdownPrepared_)
      gate_.loading();
  }
  return QWidget::eventFilter(watched, event);
}

void SignalDock::startIfHidden()
{
  if (!browser_ || started_ || shutdownPrepared_)
    return;
  blog(LOG_INFO, "[roadie-signal] the Roadie Signal dock is closed; starting %s/dock out of sight",
       origin_.toUtf8().constData());
  HiddenStart::start(browser_);
}

bool SignalDock::runScript(const QByteArray &script, Delivery delivery)
{
  // §25.3: after a caught fault nothing goes into the page again this session.
  if (Safety::off()) {
    ++dropped_;
    return false;
  }
  if (scriptsSafe()) {
    // #428: the one call into the page, guarded: a page with no main frame drops this call instead
    // of taking OBS down (script-guard.hpp). The script is then held or dropped like any other.
    if (ScriptGuard::executeJavaScript(browser_.data(), script.toStdString())) {
      framelessStreak_ = 0;
      return true;
    }
    if (frameLost()) {
      ++dropped_; // the page reloads; it is not waiting for anything sent to the old one
      return false;
    }
  }
  // #304: a timer's frame is dropped; its next tick sends a fresh one. An answer the page waits
  // for is held until the page is ready, unless the page loads anew (it no longer waits) or closes.
  if (delivery == Delivery::Hold && !gate_.closed() && !shutdownPrepared_) {
    if (held_.size() >= maxHeld)
      held_.removeFirst();
    held_.append(script);
    heldTimer_.start();
    return false;
  }
  ++dropped_;
  return false;
}

bool SignalDock::frameLost()
{
  ++frameless_;
  ++framelessStreak_;
  // No call until the page shows itself again (a title), or the load fallback lets one call look.
  gate_.frameLost();
  // A page that is moving on announces it (leavingTitle, urlChanged), so a frame that is still gone
  // one fallback later, with no word from the page, is a page whose renderer has exited: nothing
  // will bring it back by itself, and Roadie would get no OBS data until OBS restarts. Reload it,
  // at most once a minute.
  const bool reload = framelessStreak_ >= 2 && (!lastFrameReload_.isValid() || lastFrameReload_.elapsed() >= 60000);
  blog(LOG_WARNING, "[roadie-signal] the dock page had no frame; call dropped (%llu so far)%s",
       static_cast<unsigned long long>(frameless_), reload ? "; reloading the page" : "");
  if (!reload)
    return false;
  lastFrameReload_.start();
  framelessStreak_ = 0;
  held_.clear(); // a reloaded page is not waiting for the old page's answers
  heldTimer_.stop();
  browser_->reloadPage();
  return true;
}

void SignalDock::deliverHeld()
{
  if (held_.isEmpty() || gate_.closed() || shutdownPrepared_) {
    held_.clear();
    heldTimer_.stop();
    return;
  }
  if (!scriptsSafe())
    return;
  const QList<QByteArray> scripts = held_;
  held_.clear();
  heldTimer_.stop();
  for (const QByteArray &script : scripts)
    runScript(script, Delivery::Hold);
}

void SignalDock::setRoles(bool sends, bool obeys)
{
  const bool changed = sends != sends_ || obeys != obeys_;
  sends_ = sends;
  obeys_ = obeys;
  // Tell the server at once: new capabilities, or the first state after sending starts.
  if (changed && sends_)
    publishState();
}

void SignalDock::setBackground(bool background)
{
  background_ = background;
}

void SignalDock::signInIfSignedOut()
{
  // Out of sight: behind the page in front, or in a dock that is closed. A page the streamer can
  // see keeps Roadie's sign-in screen for them.
  if (!browser_ || !trustedPage_ || shutdownPrepared_ || (!background_ && isVisible()))
    return;
  // At most one attempt a minute, so a sign-in that keeps failing never loops.
  if (lastSignIn_.isValid() && lastSignIn_.elapsed() < 60000)
    return;
  // Signed in, the dock page marks the document (roadieObsState); signed out it shows
  // Roadie's sign-in screen, whose Twitch link is followed here. Only on the trusted page.
  const QByteArray originJson = QJsonDocument(QJsonArray{origin_}).toJson(QJsonDocument::Compact);
  // #412: the title goes first, so the plugin stops calling into the page before it navigates.
  const QByteArray script =
      "(()=>{if(window.top!==window||location.origin!==" + originJson +
      "[0]||location.pathname!=='/dock'||document.documentElement.dataset.roadieObsState==='1')return;"
      "const a=document.querySelector('a[href^=\"/auth/twitch/login\"]');if(a){document.title='" +
      QByteArray(leavingTitle) + "';location.href=a.href;}})()";
  lastSignIn_.start();
  runScript(script, Delivery::Drop);
}

void SignalDock::reloadMicrophone()
{
  selectedUuid_ = savedMicrophone();
  if (trustedPage_ && !Safety::limited())
    audio_.select(selectedUuid_);
}

SignalDock::~SignalDock()
{
  gate_.close();
  held_.clear();
  heldTimer_.stop();
  timer_.stop();
  stateTimer_.stop();
  healthTimer_.stop();
  layoutTimer_.stop();
  cookieFlushTimer_.stop();
  audio_.detach();
  if (cookieManager_)
    cookieManager_->FlushStore();
  if (browser_)
    delete browser_.data();
}

void SignalDock::prepareForShutdown()
{
  if (shutdownPrepared_)
    return;
  shutdownPrepared_ = true;
  // #304: nothing calls into the page from here on, an update's late progress report included.
  gate_.close();
  held_.clear();
  heldTimer_.stop();
  timer_.stop();
  stateTimer_.stop();
  healthTimer_.stop();
  layoutTimer_.stop();
  cookieFlushTimer_.stop();
  signInTimer_.stop();
  audio_.detach();
  if (cookieManager_)
    cookieManager_->FlushStore();
  if (!browser_)
    return;

  // closeBrowser pumps Qt events while waiting for CEF. Do this with the whole
  // dock tree alive, before obs_frontend_remove_dock starts destroying it.
  // A queued paint during parent-first deletion reproduces c0000005 in the
  // OBS 32.0.4 browser probe; pre-closing leaves the later destructor a no-op.
  trustedPage_ = false;
  QObject::disconnect(browser_, nullptr, this, nullptr);
  browser_->closeBrowser();
  blog(LOG_INFO, "[roadie-signal] browser closed before dock destruction");
}

void SignalDock::navigationChanged(const QString &url)
{
  Fence::guard("SignalDock::navigationChanged", [this, &url] { navigationChangedNow(url); });
}

void SignalDock::navigationChangedNow(const QString &url)
{
  if (shutdownPrepared_)
    return;
  // #304: a new load (reload, redirect, sign-in): no calls into the page until it reports a title.
  // Answers held for the old page are dropped; the new page is not waiting for them.
  gate_.loading();
  pageSeen_ = true;
  framelessStreak_ = 0;
  held_.clear();
  heldTimer_.stop();
  const QUrl actual(url);
  const QUrl expected(origin_);
  trustedPage_ = actual.scheme() == expected.scheme() && actual.host() == expected.host() &&
                 actual.port() == expected.port() && actual.path() == "/dock" &&
                 actual.userInfo().isEmpty();
  lastHost_ = actual.host();
  if (!trustedPage_) {
    audio_.detach();
  } else {
    if (!Safety::limited())
      audio_.select(selectedUuid_);
    crashDeliveries_ = 0; // a reloaded page has not seen the crash reports yet
    artSentFor_.clear(); // nor the current song's cover
  }
  emit pageChanged();
}

static const QString commandPrefix = QStringLiteral("roadie-obs-command:");

static bool validCommandId(const QString &id)
{
  if (id.isEmpty() || id.size() > 64)
    return false;
  for (const QChar c : id) {
    if (!(c.isLetterOrNumber() && c.unicode() < 128) && c != QLatin1Char('-'))
      return false;
  }
  return true;
}

// 0.3.0: a command too long for one title (Chromium cuts a title at 4096 characters, and set-text
// carries up to 4000) arrives in parts, each acknowledged before the page writes the next.
static const QString partPrefix = QStringLiteral("roadie-obs-command-part:");
static constexpr int maxParts = 16;
static constexpr int maxCommandBytes = 32768;

void SignalDock::titleChanged(const QString &title)
{
  Fence::guard("SignalDock::titleChanged", [this, &title] { titleChangedNow(title); });
}

void SignalDock::titleChangedNow(const QString &title)
{
  if (shutdownPrepared_)
    return;
  // #412: the page is about to navigate away. No calls into it until the next page is there.
  if (title == QLatin1String(leavingTitle)) {
    gate_.leaving();
    return;
  }
  // #304: any title means the page's document exists again after a load.
  if (dropped_) {
    blog(LOG_INFO, "[roadie-signal] dock page ready; %llu calls skipped while it was not",
         static_cast<unsigned long long>(dropped_));
    dropped_ = 0;
  }
  gate_.titleSeen(title.startsWith(commandPrefix) || title.startsWith(partPrefix));
  framelessStreak_ = 0; // the page is there again
  // Only the trusted /dock page may command OBS, and only with an exact prefix.
  // Any other title (the page's own name, a redirect's) is ignored.
  if (!browser_ || !trustedPage_)
    return;
  if (title.startsWith(partPrefix)) {
    commandPart(title.mid(partPrefix.size()));
    return;
  }
  if (!title.startsWith(commandPrefix))
    return;
  const QByteArray json = title.mid(commandPrefix.size()).toUtf8();
  if (json.size() > 4096)
    return;
  commandJson(json);
}

void SignalDock::commandPart(const QString &body)
{
  QJsonParseError error{};
  const QJsonDocument document = QJsonDocument::fromJson(body.toUtf8(), &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return;
  const QJsonObject part = document.object();
  const QString id = part.value("id").toString();
  const int index = part.value("index").toInt(-1);
  const int count = part.value("count").toInt(0);
  if (part.value("version").toInt() != 1 || !validCommandId(id) || id == lastCommandId_ || count < 2 ||
      count > maxParts || index < 0 || index >= count || !part.value("data").isString())
    return;
  if (index == 0 && partsId_ != id) {
    partsId_ = id;
    partsCount_ = count;
    parts_.clear();
  }
  // Parts arrive in order, one at a time; a repeat of the last one is acknowledged again.
  if (partsId_ != id || partsCount_ != count || index > parts_.size())
    return;
  if (index == parts_.size()) {
    parts_.append(part.value("data").toString());
    int total = 0;
    for (const QString &each : parts_)
      total += each.size();
    if (total > maxCommandBytes) {
      partsId_.clear();
      parts_.clear();
      return;
    }
  }
  dispatch("roadie:obs-command-part", "roadieObsCommand", QJsonObject{{"version", 1}, {"id", id}, {"index", index}},
           Delivery::Hold);
  if (parts_.size() != partsCount_)
    return;
  const QByteArray json = parts_.join(QString()).toUtf8();
  partsId_.clear();
  parts_.clear();
  commandJson(json, id);
}

void SignalDock::commandJson(const QByteArray &json, const QString &expectedId)
{
  QJsonParseError error{};
  const QJsonDocument document = QJsonDocument::fromJson(json, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return;
  const QJsonObject command = document.object();
  const QString id = command.value("id").toString();
  // The page holds a command's title until the result arrives, and CEF may report
  // one title more than once, so an id is run at most once.
  if (command.value("version").toInt() != 1 || !validCommandId(id) || id == lastCommandId_ ||
      (!expectedId.isEmpty() && id != expectedId))
    return;
  lastCommandId_ = id;
  runCommand(command);
}

void SignalDock::runCommand(const QJsonObject &command)
{
  const QString id = command.value("id").toString();
  const QString action = command.value("action").toString();
  QJsonObject result{{"version", 1}, {"id", id}, {"action", action}};
  if (action == QLatin1String("limited-mode")) {
    // §25.4: Roadie turned this connector version off. A page may limit the connector, never undo it
    // (Tools → Roadie Signal… does that), so this runs whatever "Accept OBS changes" says.
    Safety::limit(QStringLiteral("blocked"), command.value("reason").toString().left(300));
    result["ok"] = true;
  } else if (Safety::limited() && !SafetyLogic::allowedWhileLimited(action)) {
    result["ok"] = false;
    result["error"] = QStringLiteral("limited");
  } else if (!obeys_) {
    // The user chose not to take commands from this server. Answer at once so the
    // page does not wait out its timeout.
    result["ok"] = false;
    result["error"] = QStringLiteral("commands-off");
  } else if (action == QLatin1String("update-plugin")) {
    // 1.0.0 (obs-plugin.md §24.2): the streamer pressed Update. Answered now; the download goes on
    // and reports through roadie:obs-update to this dock, if it is still open.
    //
    // 1.1.1: the version to update to is `target`. Until now it was `version`, the same key as the
    // message format (always 1), so the page's target overwrote the format number and every
    // update-plugin was dropped as malformed: 1.0.0 and 1.1.0 can never be updated from the dock.
    // `update-core` in the capabilities says this build reads `target` (t4c0, 2026-11-08).
    QPointer<SignalDock> self(this);
    const QString error = startCoreUpdate(command.value("target").toString(), [self](const QJsonObject &detail) {
      if (self)
        self->dispatch("roadie:obs-update", "roadieObsUpdate", detail, Delivery::Hold);
    });
    result["ok"] = error.isEmpty();
    if (!error.isEmpty())
      result["error"] = error;
  } else if (action == QLatin1String("revert-plugin")) {
    const QString error = revertCore();
    result["ok"] = error.isEmpty();
    if (!error.isEmpty())
      result["error"] = error;
  } else if (action == QLatin1String("media-control") || action == QLatin1String("media-open")) {
    // 1.3.0: these wait on the music app (a skip is read back for up to 5 s), so the answer comes
    // later from the media thread, and OBS's UI thread never waits.
    QPointer<SignalDock> self(this);
    MediaSession::Done finish = [self, result, action](const QJsonObject &outcome) mutable {
      if (!self)
        return;
      result["ok"] = outcome.value("ok");
      if (outcome.contains("error"))
        result["error"] = outcome.value("error");
      if (outcome.value("ok").toBool())
        blog(LOG_INFO, "[roadie-signal] Roadie ran %s", action.toUtf8().constData());
      self->dispatch("roadie:obs-command-result", "roadieObsCommand", result, Delivery::Hold);
    };
    if (action == QLatin1String("media-control"))
      MediaSession::control(command, std::move(finish));
    else
      MediaSession::open(command, std::move(finish));
    return;
  } else {
    // Scenes are searched only in OBS's own scene list, so set-scene can never select a source
    // that is not a scene; every other command reads its change back (obs-commands.cpp).
    const QJsonObject outcome = runObsCommand(command);
    result["ok"] = outcome.value("ok");
    if (outcome.contains("error"))
      result["error"] = outcome.value("error");
    // 0.3.4: take-screenshot's picture, for the dock to send on to Roadie with the step's ticket.
    if (outcome.contains("image"))
      result["image"] = outcome.value("image");
    // 1.1.0: get-layout's answer.
    if (outcome.contains("layout"))
      result["layout"] = outcome.value("layout");
    // 1.1.0: obs-request's answer.
    // 1.3.0: muffle's count of filters moved.
    for (const char *key : {"response", "status", "comment", "filters"})
      if (outcome.contains(key))
        result[key] = outcome.value(key);
    if (outcome.value("ok").toBool())
      blog(LOG_INFO, "[roadie-signal] Roadie ran %s", action.toUtf8().constData());
  }
  dispatch("roadie:obs-command-result", "roadieObsCommand", result, Delivery::Hold);
}

void SignalDock::publish()
{
  if (!browser_ || !trustedPage_ || shutdownPrepared_ || !sends_ || Safety::limited())
    return;
  QJsonObject frame = audio_.reading();
  frame["version"] = 1;
  frame["sessionId"] = sessionId_;
  frame["sequence"] = static_cast<double>(++sequence_);
  const QByteArray originJson = QJsonDocument(QJsonArray{origin_}).toJson(QJsonDocument::Compact);
  const QByteArray payload = QJsonDocument(frame).toJson(QJsonDocument::Compact);
  const QByteArray script =
      "(()=>{if(window.top!==window||location.origin!==" + originJson +
      "[0]||location.pathname!=='/dock'||document.documentElement.dataset.roadieObsAudio!=='1')return;"
      "window.dispatchEvent(new CustomEvent('roadie:obs-audio',{detail:" + payload + "}));})()";
  runScript(script, Delivery::Drop);
}

void SignalDock::publishState()
{
  if (!browser_ || !trustedPage_ || shutdownPrepared_ || !sends_)
    return;
  obs_source_t *sceneSource = obs_frontend_get_current_scene();
  const QString scene = sceneSource ? QString::fromUtf8(obs_source_get_name(sceneSource)) : QString();
  if (sceneSource)
    obs_source_release(sceneSource);
  const QJsonObject state{{"streaming", obs_frontend_streaming_active()},
                          {"recording", obs_frontend_recording_active()},
                          {"scene", scene.isEmpty() ? QJsonValue::Null : QJsonValue(scene)}};
  // Frontend callbacks publish changes immediately; this timer only supplies presence.
  QJsonObject frame = state;
  frame["version"] = 1;
  frame["sessionId"] = sessionId_;
  frame["sequence"] = static_cast<double>(++stateSequence_);
  // Additive fields: receivers that predate them drop unknown keys.
  // pluginVersion stays the core's number, the one Roadie gates features and updates on: the Roadie
  // connector. The OBS plugin people install by hand is the loader (t4c0, 2026-11-08).
  frame["pluginVersion"] = connectorVersion();
  frame["loaderVersion"] = loaderVersion();
  frame["obsRequestBlocked"] = obsRequestBlocked();
  frame["obsVersion"] = QString::fromLatin1(obs_get_version_string());
  // 1.1.5 (#428): calls dropped since OBS started because the page had no frame (script-guard.hpp).
  frame["framelessCalls"] = static_cast<double>(frameless_);
  // 0.1.9: the scene names Roadie may switch to, and what this build can be asked.
  QJsonArray sceneNames;
  obs_frontend_source_list scenes = {};
  obs_frontend_get_scenes(&scenes);
  for (size_t i = 0; i < scenes.sources.num && sceneNames.size() < 200; ++i)
    sceneNames.append(QString::fromUtf8(obs_source_get_name(scenes.sources.array[i])));
  obs_frontend_source_list_free(&scenes);
  frame["scenes"] = sceneNames;
  // A server the user takes no commands from is not told it can command OBS.
  frame["capabilities"] = obeys_ ? obsCommandCapabilities() : QJsonArray{};
  // 1.0.0: which core runs, which waits for the next start, and any fall-back (§24.9).
  frame["core"] = coreUpdateState();
  // 1.2.0 (§25.1): full or limited, and why.
  frame["safety"] = Safety::describe();
  // 0.3.0: the sources and filters Roadie's OBS steps pick from.
  const QJsonObject inventory = obsInventory();
  frame["sources"] = inventory.value("sources");
  frame["filters"] = inventory.value("filters");
  // 1.3.0 (music-trivia.md §10.2): every Roadie Muffle filter.
  frame["muffle"] = Muffle::stateJson();
  // 1.3.0 (§5.2): the music app, Windows only. The cover goes once per song to each page: in the
  // first state after it was read for this track.
  QString artFor;
  if (MediaSession::supported()) {
    const MediaLogic::Snapshot media = MediaSession::snapshot();
    const bool withArt = !media.trackKey.isEmpty() && !media.art.isEmpty() && media.trackKey != artSentFor_;
    frame["media"] = MediaLogic::mediaJson(media, withArt);
    if (withArt)
      artFor = media.trackKey;
  }
  // State reaches a page only when the user chose its server under "Send OBS data to",
  // and that choice is the consent: Roadie turns sharing on without a second switch.
  frame["share"] = true;
  // The cover is the first thing left out when the frame would be too large.
  if (!artFor.isEmpty() && QJsonDocument(frame).toJson(QJsonDocument::Compact).size() > maxStateBytes) {
    QJsonObject media = frame.value("media").toObject();
    media["art"] = QJsonValue();
    frame["media"] = media;
    artFor.clear();
  }
  if (dispatch("roadie:obs-state", "roadieObsState", frame) && !artFor.isEmpty())
    artSentFor_ = artFor;
  publishCrashReports();
}

void SignalDock::publishHealth()
{
  if (!browser_ || !trustedPage_ || shutdownPrepared_ || !sends_ || Safety::limited())
    return;
  QJsonObject frame = sampleStreamHealth();
  frame["version"] = 1;
  frame["sessionId"] = sessionId_;
  frame["sequence"] = static_cast<double>(++healthSequence_);
  dispatch("roadie:obs-health", "roadieObsHealth", frame);
}

void SignalDock::publishLayout()
{
  if (!browser_ || !trustedPage_ || shutdownPrepared_ || !sends_ || Safety::limited())
    return;
  const QByteArray json = programLayoutJson(64);
  if (json.isEmpty())
    return;
  if (json == lastLayout_ && ++layoutQuiet_ < 20)
    return;
  lastLayout_ = json;
  layoutQuiet_ = 0;
  const QJsonObject frame{{"version", 1},
                          {"sessionId", sessionId_},
                          {"sequence", static_cast<double>(++layoutSequence_)},
                          {"layout", QJsonDocument::fromJson(json).object()}};
  dispatch("roadie:obs-layout", "roadieObsState", frame);
}

void SignalDock::publishCrashReports()
{
  // Sent with the first three state heartbeats after each trusted page load, so
  // a page that mounts late still receives them. Roadie dedupes by sha256.
  if (!browser_ || !trustedPage_ || shutdownPrepared_ || !sends_ || crashDeliveries_ >= 3)
    return;
  if (!crashReportsRead_) {
    crashReports_ = recentCrashReports();
    crashReportsRead_ = true;
  }
  if (crashReports_.isEmpty()) {
    ++crashDeliveries_;
    return;
  }
  const QJsonObject frame{{"version", 1},
                          {"sessionId", sessionId_},
                          {"pluginVersion", connectorVersion()},
                          {"loaderVersion", loaderVersion()},
                          {"obsVersion", QString::fromLatin1(obs_get_version_string())},
                          {"reports", crashReports_}};
  // #304: only a delivery that reached the page counts; one skipped while the page loads is retried.
  if (dispatch("roadie:obs-crash", "roadieObsCrash", frame))
    ++crashDeliveries_;
}

void SignalDock::applySafety()
{
  if (shutdownPrepared_)
    return;
  if (Safety::off()) {
    // §25.3: nothing more this session. The audio tap stays as it is: its callback is fenced and
    // returns at once, and taking it down could meet whatever the fault left behind.
    gate_.close();
    held_.clear();
    heldTimer_.stop();
    timer_.stop();
    stateTimer_.stop();
    healthTimer_.stop();
    layoutTimer_.stop();
    signInTimer_.stop();
    return;
  }
  if (Safety::limited()) {
    audio_.detach();
    timer_.stop();
    healthTimer_.stop();
    layoutTimer_.stop();
  } else {
    if (trustedPage_)
      audio_.select(selectedUuid_);
    timer_.start();
    healthTimer_.start();
    layoutTimer_.start();
  }
  // The page learns the new mode at once, not at the next heartbeat.
  publishState();
}

bool SignalDock::dispatch(const char *event, const char *marker, const QJsonObject &detail, Delivery delivery)
{
  if (!browser_)
    return false;
  // Every script re-checks the live frame's origin, exact /dock path and the
  // marker the signed-in provider sets; nothing reaches any other page.
  const QByteArray originJson = QJsonDocument(QJsonArray{origin_}).toJson(QJsonDocument::Compact);
  const QByteArray payload = QJsonDocument(detail).toJson(QJsonDocument::Compact);
  const QByteArray script = QByteArray("(()=>{if(window.top!==window||location.origin!==") + originJson +
                            "[0]||location.pathname!=='/dock'||document.documentElement.dataset." + marker +
                            "!=='1')return;window.dispatchEvent(new CustomEvent('" + event + "',{detail:" + payload +
                            "}));})()";
  return runScript(script, delivery);
}
