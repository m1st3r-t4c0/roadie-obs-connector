#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
// C++/WinRT ships with the Windows SDK: no library of ours. Its headers are not ours to warn about.
#pragma warning(push, 0)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma warning(pop)
#endif

#include "media-session.hpp"
#include "fault-fence.hpp"
#include <obs-module.h>
#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace {
// Guards the snapshot and the watched app: written on the media and UI threads, read on the UI thread.
std::mutex stateLock;
MediaLogic::Snapshot current;
QString watched;
std::function<void()> changedCallback;
// Lives on the UI thread. Answers are posted to it; deleting it in stop() drops the ones not yet run.
QObject *uiContext = nullptr;

int64_t nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QJsonObject failed(const char *code) { return QJsonObject{{"ok", false}, {"error", QString::fromLatin1(code)}}; }

QString loadWatched()
{
  char *path = obs_module_config_path("settings.json");
  obs_data_t *settings = path ? obs_data_create_from_json_file(path) : nullptr;
  bfree(path);
  if (!settings)
    return QString();
  const QString app = QString::fromUtf8(obs_data_get_string(settings, "mediaApp")).left(MediaLogic::maxAppId);
  obs_data_release(settings);
  return app;
}

void saveWatched(const QString &app)
{
  char *path = obs_module_config_path("settings.json");
  if (!path)
    return;
  // Read, change, write: settings.json also holds the servers and the microphone.
  obs_data_t *settings = obs_data_create_from_json_file(path);
  if (!settings)
    settings = obs_data_create();
  obs_data_set_string(settings, "mediaApp", app.toUtf8().constData());
  if (!obs_data_save_json_safe(settings, path, "tmp", "bak"))
    blog(LOG_WARNING, "[roadie-signal] the music app choice could not be saved");
  obs_data_release(settings);
  bfree(path);
}

// Runs `fn` on the UI thread, inside the fault fence, unless stop() comes first.
[[maybe_unused]] void toUi(std::function<void()> fn)
{
  if (!uiContext || !fn)
    return;
  QMetaObject::invokeMethod(
      uiContext, [fn] { Fence::guard("MediaSession::answer", [&fn] { fn(); }); }, Qt::QueuedConnection);
}

#ifdef _WIN32
namespace wmc = winrt::Windows::Media::Control;
using Session = wmc::GlobalSystemMediaTransportControlsSession;
using Manager = wmc::GlobalSystemMediaTransportControlsSessionManager;
using Status = wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

QString fromH(const winrt::hstring &value) { return QString::fromWCharArray(value.c_str(), static_cast<int>(value.size())); }

template <typename Duration> int64_t toMs(Duration value)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(value).count();
}

struct Request {
  enum Kind { Control, Open } kind;
  QString value;
  MediaSession::Done done;
};

class Worker {
public:
  void start() { thread_ = std::thread([this] { run(); }); }

  void stop()
  {
    {
      std::lock_guard<std::mutex> hold(lock_);
      stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable())
      thread_.join();
  }

  void wake()
  {
    {
      std::lock_guard<std::mutex> hold(lock_);
      woken_ = true;
    }
    wake_.notify_all();
  }

  void post(Request request)
  {
    {
      std::lock_guard<std::mutex> hold(lock_);
      queue_.push_back(std::move(request));
    }
    wake_.notify_all();
  }

private:
  void run()
  {
    try {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }
    try {
      manager_ = Manager::RequestAsync().get();
      sessionsRevoker_ = manager_.SessionsChanged(winrt::auto_revoke, [this](auto &&, auto &&) { wake(); });
    } catch (...) {
      manager_ = nullptr;
      blog(LOG_WARNING, "[roadie-signal] Windows' media controls could not be read; Music Trivia sees no music app");
    }
    for (;;) {
      std::deque<Request> work;
      {
        std::lock_guard<std::mutex> hold(lock_);
        if (stopping_)
          break;
        work.swap(queue_);
      }
      for (Request &request : work) {
        QJsonObject outcome;
        try {
          outcome = request.kind == Request::Control ? control(request.value) : open(request.value);
        } catch (...) {
          outcome = failed("not-running");
        }
        if (stopping())
          break;
        toUi([done = request.done, outcome] { done(outcome); });
      }
      safeRefresh();
      std::unique_lock<std::mutex> hold(lock_);
      // Events wake it at once; the poll catches apps that report without one.
      const auto interval = std::chrono::milliseconds(session_ ? 500 : 2000);
      wake_.wait_for(hold, interval, [this] { return stopping_ || woken_ || !queue_.empty(); });
      woken_ = false;
      if (stopping_)
        break;
    }
    propsRevoker_.revoke();
    playRevoker_.revoke();
    sessionsRevoker_.revoke();
    session_ = nullptr;
    manager_ = nullptr;
    winrt::uninit_apartment();
  }

  bool stopping()
  {
    std::lock_guard<std::mutex> hold(lock_);
    return stopping_;
  }

  // Waits `ms`; false when OBS is closing.
  bool pause(int ms)
  {
    std::unique_lock<std::mutex> hold(lock_);
    wake_.wait_for(hold, std::chrono::milliseconds(ms), [this] { return stopping_; });
    return !stopping_;
  }

  void safeRefresh()
  {
    try {
      refresh();
    } catch (...) {
      // A session that closed while it was read: the next reading sees it gone.
      session_ = nullptr;
      propsRevoker_.revoke();
      playRevoker_.revoke();
    }
  }

  QString nameOf(const QString &id)
  {
    auto known = names_.constFind(id);
    if (known != names_.constEnd())
      return known.value();
    QString name;
    try {
      // Packaged apps (the Store's Spotify, Apple Music) have a display name; a desktop app's id is
      // usually its exe, which is name enough.
      name = fromH(winrt::Windows::ApplicationModel::AppInfo::GetFromAppUserModelId(winrt::hstring(id.toStdWString()))
                       .DisplayInfo()
                       .DisplayName());
    } catch (...) {
    }
    if (name.isEmpty())
      name = id;
    if (names_.size() > 200)
      names_.clear();
    names_.insert(id, name);
    return name;
  }

  void follow(const Session &session)
  {
    if (session == session_)
      return;
    propsRevoker_.revoke();
    playRevoker_.revoke();
    session_ = session;
    if (!session_)
      return;
    propsRevoker_ = session_.MediaPropertiesChanged(winrt::auto_revoke, [this](auto &&, auto &&) { wake(); });
    playRevoker_ = session_.PlaybackInfoChanged(winrt::auto_revoke, [this](auto &&, auto &&) { wake(); });
  }

  QString readArt(const winrt::Windows::Storage::Streams::IRandomAccessStreamReference &reference)
  {
    using namespace winrt::Windows::Storage::Streams;
    if (!reference)
      return QString();
    const IRandomAccessStreamWithContentType stream = reference.OpenReadAsync().get();
    const uint64_t size = stream.Size();
    if (size == 0 || size > 16u * 1024u * 1024u)
      return QString();
    Buffer buffer(static_cast<uint32_t>(size));
    const IBuffer read = stream.ReadAsync(buffer, static_cast<uint32_t>(size), InputStreamOptions::None).get();
    const QByteArray bytes(reinterpret_cast<const char *>(read.data()), static_cast<int>(read.Length()));
    return MediaLogic::encodeArt(bytes);
  }

  void refresh()
  {
    MediaLogic::Snapshot next;
    {
      std::lock_guard<std::mutex> hold(stateLock);
      next.app = watched;
    }
    next.at = nowMs();
    Session found{nullptr};
    if (manager_) {
      for (const Session &session : manager_.GetSessions()) {
        const QString id = fromH(session.SourceAppUserModelId());
        if (id.isEmpty() || id.size() > MediaLogic::maxAppId)
          continue;
        if (!found && !next.app.isEmpty() && id == next.app)
          found = session;
        bool listed = false;
        for (const MediaLogic::App &app : next.apps)
          listed = listed || app.id == id;
        if (!listed && next.apps.size() < MediaLogic::maxApps)
          next.apps.append({id, nameOf(id)});
      }
    }
    follow(found);
    if (found)
      read(found, next);
    else
      status_.clear();
    publish(next);
  }

  void read(const Session &session, MediaLogic::Snapshot &next)
  {
    const Status status = session.GetPlaybackInfo().PlaybackStatus();
    if (status == Status::Playing)
      status_ = QStringLiteral("playing");
    else if (status == Status::Paused)
      status_ = QStringLiteral("paused");
    else if (status != Status::Changing || status_.isEmpty())
      status_ = QStringLiteral("stopped");
    // Changing (between tracks) keeps the last status, so a skip is not reported as a stop.
    next.status = status_;

    const auto properties = session.TryGetMediaPropertiesAsync().get();
    if (properties) {
      next.title = MediaLogic::field(fromH(properties.Title()));
      next.artist = MediaLogic::field(fromH(properties.Artist()));
      next.album = MediaLogic::field(fromH(properties.AlbumTitle()));
    }
    next.trackKey = MediaLogic::trackKey(next.app, next.title, next.artist, next.album);

    const auto timeline = session.GetTimelineProperties();
    const int64_t duration = toMs(timeline.EndTime() - timeline.StartTime());
    int64_t position = toMs(timeline.Position() - timeline.StartTime());
    // Apps report the position now and then; while playing it has moved on since.
    const auto updated = timeline.LastUpdatedTime();
    if (status_ == QLatin1String("playing") && updated.time_since_epoch().count() != 0) {
      const int64_t since = toMs(winrt::clock::now() - updated);
      if (since > 0 && since < 24 * 3600 * 1000)
        position += since;
    }
    next.hasDuration = duration > 0;
    next.durationMs = next.hasDuration ? duration : 0;
    if (next.hasDuration)
      position = std::min(position, duration);
    next.hasPosition = next.hasDuration || position > 0;
    next.positionMs = std::max<int64_t>(0, position);
    next.at = nowMs();

    // The cover is read once per track. Apps often send it a moment after the title, so it is
    // tried again for about five seconds.
    if (next.trackKey != artKey_) {
      artKey_ = next.trackKey;
      art_.clear();
      artTries_ = 0;
    }
    if (!artKey_.isEmpty() && art_.isEmpty() && artTries_ < 10 && properties) {
      ++artTries_;
      try {
        art_ = readArt(properties.Thumbnail());
      } catch (...) {
      }
    }
    next.art = art_;
  }

  void publish(const MediaLogic::Snapshot &next)
  {
    {
      std::lock_guard<std::mutex> hold(stateLock);
      current = next;
    }
    const bool artArrived = !next.art.isEmpty() && !lastHadArt_;
    const bool changed = next.app != lastApp_ || next.trackKey != lastKey_ || next.status != lastStatus_ || artArrived;
    lastApp_ = next.app;
    lastKey_ = next.trackKey;
    lastStatus_ = next.status;
    lastHadArt_ = !next.art.isEmpty();
    if (changed && changedCallback)
      toUi(changedCallback);
  }

  MediaLogic::Snapshot reading()
  {
    std::lock_guard<std::mutex> hold(stateLock);
    return current;
  }

  QJsonObject control(const QString &which)
  {
    safeRefresh();
    const MediaLogic::Snapshot before = reading();
    if (before.app.isEmpty())
      return failed("no-app");
    if (!session_)
      return failed("not-running");
    const bool play = which == QLatin1String("play");
    const bool pauseIt = which == QLatin1String("pause");
    if (play && before.status == QLatin1String("playing"))
      return QJsonObject{{"ok", true}};
    if (pauseIt && before.status == QLatin1String("paused"))
      return QJsonObject{{"ok", true}};
    bool sent = false;
    if (play)
      sent = session_.TryPlayAsync().get();
    else if (pauseIt)
      sent = session_.TryPauseAsync().get();
    else if (which == QLatin1String("next"))
      sent = session_.TrySkipNextAsync().get();
    else
      sent = session_.TrySkipPreviousAsync().get();
    if (!sent)
      return failed("unsupported");
    // Read back: play and pause within 3 seconds, a skip within 5.
    const int limitMs = play || pauseIt ? 3000 : 5000;
    for (int waited = 0; waited < limitMs; waited += 100) {
      if (!pause(100))
        return failed("no-change");
      safeRefresh();
      const MediaLogic::Snapshot after = reading();
      if (after.app != before.app)
        return failed("no-change");
      if (play && after.status == QLatin1String("playing"))
        return QJsonObject{{"ok", true}};
      if (pauseIt && (after.status == QLatin1String("paused") || after.status == QLatin1String("stopped")))
        return QJsonObject{{"ok", true}};
      if (!play && !pauseIt && !after.trackKey.isEmpty() && after.trackKey != before.trackKey)
        return QJsonObject{{"ok", true}};
    }
    return failed("no-change");
  }

  // ShellExecute wants a single-threaded apartment; the media thread is multi-threaded, so the
  // link opens from a thread of its own, waited for here (it returns once the handler has it).
  QJsonObject open(const QString &url)
  {
    const std::wstring wide = url.toStdWString();
    INT_PTR code = 0;
    std::thread opener([&wide, &code] {
      const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
      code = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
      if (SUCCEEDED(com))
        CoUninitialize();
    });
    opener.join();
    return code > 32 ? QJsonObject{{"ok", true}} : failed("open-failed");
  }

  std::thread thread_;
  std::mutex lock_;
  std::condition_variable wake_;
  bool stopping_ = false;
  bool woken_ = false;
  std::deque<Request> queue_;
  // The media thread's own.
  Manager manager_{nullptr};
  Session session_{nullptr};
  Manager::SessionsChanged_revoker sessionsRevoker_;
  Session::MediaPropertiesChanged_revoker propsRevoker_;
  Session::PlaybackInfoChanged_revoker playRevoker_;
  QHash<QString, QString> names_;
  QString status_;
  QString artKey_;
  QString art_;
  int artTries_ = 0;
  QString lastApp_;
  QString lastKey_;
  QString lastStatus_;
  bool lastHadArt_ = false;
};

std::unique_ptr<Worker> worker;
#endif
} // namespace

namespace MediaSession {

bool supported()
{
#ifdef _WIN32
  return true;
#else
  return false;
#endif
}

void start(std::function<void()> changed)
{
  if (!supported() || uiContext)
    return;
  changedCallback = std::move(changed);
  uiContext = new QObject;
  const QString app = loadWatched();
  {
    std::lock_guard<std::mutex> hold(stateLock);
    watched = app;
    current = MediaLogic::Snapshot{};
    current.app = app;
    current.at = nowMs();
  }
#ifdef _WIN32
  worker = std::make_unique<Worker>();
  worker->start();
#endif
}

void stop()
{
#ifdef _WIN32
  if (worker) {
    worker->stop();
    worker.reset();
  }
#endif
  delete uiContext;
  uiContext = nullptr;
  changedCallback = nullptr;
}

MediaLogic::Snapshot snapshot()
{
  std::lock_guard<std::mutex> hold(stateLock);
  MediaLogic::Snapshot copy = current;
  if (copy.at == 0)
    copy.at = nowMs();
  return copy;
}

QJsonObject watch(const QJsonObject &command)
{
  if (!supported())
    return failed("unsupported");
  const QJsonValue value = command.value("app");
  if (!value.isNull() && (!value.isString() || value.toString().isEmpty() || value.toString().size() > MediaLogic::maxAppId))
    return failed("bad-command");
  const QString app = value.isString() ? value.toString() : QString();
  {
    std::lock_guard<std::mutex> hold(stateLock);
    watched = app;
  }
  saveWatched(app);
#ifdef _WIN32
  if (worker)
    worker->wake();
#endif
  return QJsonObject{{"ok", true}};
}

void control(const QJsonObject &command, Done done)
{
  const QString which = command.value("control").toString();
  if (!supported())
    return done(failed("unsupported"));
  if (which != QLatin1String("play") && which != QLatin1String("pause") && which != QLatin1String("next") &&
      which != QLatin1String("previous"))
    return done(failed("bad-command"));
  {
    std::lock_guard<std::mutex> hold(stateLock);
    if (watched.isEmpty())
      return done(failed("no-app"));
  }
#ifdef _WIN32
  if (!worker)
    return done(failed("not-running"));
  worker->post(Request{Request::Control, which, std::move(done)});
#endif
}

void open(const QJsonObject &command, Done done)
{
  if (!supported())
    return done(failed("unsupported"));
  const QString url = MediaLogic::allowedOpenUrl(command.value("url").toString());
  if (url.isEmpty())
    return done(failed("not-allowed"));
#ifdef _WIN32
  if (!worker)
    return done(failed("not-running"));
  worker->post(Request{Request::Open, url, std::move(done)});
#endif
}

} // namespace MediaSession
