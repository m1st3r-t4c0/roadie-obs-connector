#include "safety.hpp"
#include "crash-reports.hpp"
#include "versions.hpp"
#include <obs-module.h>
#include <util/platform.h>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMetaObject>
#include <atomic>
#include <mutex>
#include <vector>

namespace {

std::atomic<int> current{static_cast<int>(Safety::Mode::Full)};
std::mutex stateLock; // the saved state below and safety.json
SafetyLogic::Saved saved;
std::vector<std::function<void()>> listeners;

QString configFile(const char *name)
{
  char *path = obs_module_config_path(name);
  if (!path)
    return {};
  const QString result = QString::fromUtf8(path);
  bfree(path);
  return result;
}

QJsonObject readFile()
{
  QFile file(configFile("safety.json"));
  if (!file.open(QIODevice::ReadOnly))
    return {};
  const QJsonDocument doc = QJsonDocument::fromJson(file.read(64 * 1024));
  return doc.isObject() ? doc.object() : QJsonObject{};
}

// Under stateLock.
void writeFile()
{
  const QString path = configFile("safety.json");
  if (path.isEmpty())
    return;
  QDir().mkpath(QFileInfo(path).absolutePath());
  const QString temporary = path + QStringLiteral(".tmp");
  QFile file(temporary);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    blog(LOG_WARNING, "[roadie-signal] safety.json could not be written");
    return;
  }
  file.write(QJsonDocument(SafetyLogic::savedJson(saved, connectorVersion())).toJson(QJsonDocument::Compact));
  file.close();
  QFile::remove(path);
  QFile::rename(temporary, path);
}

void notify()
{
  // A fault may be caught on OBS's audio or video thread; listeners touch Qt widgets.
  QCoreApplication *app = QCoreApplication::instance();
  if (!app)
    return;
  QMetaObject::invokeMethod(app, [] {
    std::vector<std::function<void()>> each;
    {
      std::lock_guard<std::mutex> hold(stateLock);
      each = listeners;
    }
    for (const auto &listener : each)
      listener();
  }, Qt::QueuedConnection);
}

QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODate); }

} // namespace

namespace Safety {

Mode mode() { return static_cast<Mode>(current.load()); }

void startup()
{
  static bool done = false;
  if (done)
    return;
  done = true;
  const QString running = connectorVersion();
  {
    std::lock_guard<std::mutex> hold(stateLock);
    saved = SafetyLogic::readSaved(readFile(), running);
  }
  if (!saved.limited) {
    // §25.2: OBS's newest crash, against the start before this one.
    const PreviousRun previous = previousRoadieRun();
    const ObsCrash crash = newestObsCrash();
    if (crash.found &&
        SafetyLogic::limitAfterCrash(previous.startedAt, previous.connector, running, crash.at, crash.text)) {
      std::lock_guard<std::mutex> hold(stateLock);
      saved = SafetyLogic::Saved{true, QStringLiteral("crash"), now(), crash.fileName};
      writeFile();
    }
  }
  if (saved.limited) {
    current.store(static_cast<int>(Mode::Limited));
    blog(LOG_WARNING, "[roadie-signal] Roadie's OBS features are limited (%s since %s: %s); turn them back on in "
                      "Tools > Roadie Signal...",
         saved.reason.toUtf8().constData(), saved.since.toUtf8().constData(), saved.detail.toUtf8().constData());
  }
}

void limit(const QString &reason, const QString &detail)
{
  if (off())
    return;
  {
    std::lock_guard<std::mutex> hold(stateLock);
    // A crash or a fault already limiting says more than a later block; keep the first reason.
    if (!saved.limited) {
      saved = SafetyLogic::Saved{true, reason, now(), detail.left(300)};
      writeFile();
    }
  }
  const bool changed = current.exchange(static_cast<int>(Mode::Limited)) != static_cast<int>(Mode::Limited);
  if (changed) {
    blog(LOG_WARNING, "[roadie-signal] Roadie's OBS features are now limited (%s: %s)", reason.toUtf8().constData(),
         detail.left(300).toUtf8().constData());
    notify();
  }
}

void turnOff(const QString &where, const QString &report)
{
  if (current.exchange(static_cast<int>(Mode::Off)) == static_cast<int>(Mode::Off))
    return; // the first fault is the one that matters
  {
    std::lock_guard<std::mutex> hold(stateLock);
    saved = SafetyLogic::Saved{true, QStringLiteral("fault"), now(), where.left(300)};
    writeFile();
  }
  const QString folder = faultDirectory();
  if (!folder.isEmpty() && QDir().mkpath(folder)) {
    // Named like OBS's own, so the newest-first reading sorts it among them.
    const QString name = QDateTime::currentDateTime().toString(QStringLiteral("'Crash 'yyyy-MM-dd HH-mm-ss' (Roadie).txt'"));
    QFile file(QDir(folder).filePath(name));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      file.write(report.toUtf8());
  }
  blog(LOG_ERROR, "[roadie-signal] a fault in the Roadie connector was caught in %s; OBS keeps running and Roadie's "
                  "OBS features are off until OBS restarts",
       where.toUtf8().constData());
  notify();
}

bool restore()
{
  {
    std::lock_guard<std::mutex> hold(stateLock);
    saved = SafetyLogic::Saved{};
    writeFile();
  }
  if (off())
    return false;
  if (current.exchange(static_cast<int>(Mode::Full)) != static_cast<int>(Mode::Full)) {
    blog(LOG_INFO, "[roadie-signal] Roadie's OBS features are back on");
    notify();
  }
  return true;
}

QJsonObject describe()
{
  QJsonObject out{{"mode", QString::fromLatin1(SafetyLogic::modeName(mode()))}};
  std::lock_guard<std::mutex> hold(stateLock);
  if (saved.limited && mode() != Mode::Full) {
    out["reason"] = saved.reason;
    out["since"] = saved.since;
    if (!saved.detail.isEmpty())
      out["detail"] = saved.detail;
  }
  return out;
}

QString statusLine()
{
  const Mode m = mode();
  if (m == Mode::Full)
    return QStringLiteral("Roadie's OBS features: all on");
  std::lock_guard<std::mutex> hold(stateLock);
  const QString why = saved.reason == QLatin1String("crash")   ? QStringLiteral("OBS crashed in Roadie's connector")
                      : saved.reason == QLatin1String("fault") ? QStringLiteral("a fault in Roadie's connector was caught")
                      : saved.reason == QLatin1String("blocked")
                          ? QStringLiteral("Roadie turned this connector version off")
                          : QStringLiteral("unknown");
  if (m == Mode::Off)
    return QStringLiteral("Roadie's OBS features: off until OBS restarts (%1)").arg(why);
  return QStringLiteral("Roadie's OBS features: limited (%1). Mic level, stream health and Roadie's OBS actions are "
                        "off; Update still works.")
      .arg(why);
}

void onChange(std::function<void()> listener)
{
  std::lock_guard<std::mutex> hold(stateLock);
  listeners.push_back(std::move(listener));
}

QString faultDirectory() { return configFile("faults"); }

} // namespace Safety
