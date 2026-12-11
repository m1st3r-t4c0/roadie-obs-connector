#pragma once
// Roadie spec obs-plugin.md §25: the rules behind the connector's three modes, with no OBS and no
// files, so tests/dock-logic checks them.
//
// Full: everything. Limited: the dock page loads and gets the 5-second state frame, crash reports and
// the answers to Update / Back to the previous version, nothing else. Off: no call into the page and
// no OBS work at all, for the rest of the session (a fault the fence caught, fault-fence.hpp).
#include <QDateTime>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>

namespace SafetyLogic {

enum class Mode { Full, Limited, Off };

inline const char *modeName(Mode mode)
{
  return mode == Mode::Full ? "full" : mode == Mode::Limited ? "limited" : "off";
}

// Whether an OBS crash report's crashed thread names a Roadie file (the connector or the loader).
// The same reading as Roadie's server (crashInvolvesRoadie): from the `Thread … (Crashed)` line up
// to the next `Thread ` or `Loaded modules:` line.
inline bool crashedThreadNamesRoadie(const QString &text)
{
  static const QRegularExpression crashedLine(QStringLiteral("^Thread [^\\r\\n]*\\(Crashed\\)"),
                                              QRegularExpression::MultilineOption);
  const QRegularExpressionMatch found = crashedLine.match(text);
  if (!found.hasMatch())
    return false;
  const QString rest = text.mid(found.capturedEnd());
  static const QRegularExpression next(QStringLiteral("^(Thread |Loaded modules:)"),
                                       QRegularExpression::MultilineOption);
  const QRegularExpressionMatch end = next.match(rest);
  const QString block = end.hasMatch() ? rest.left(end.capturedStart()) : rest;
  return block.contains(QLatin1String("roadie-signal"), Qt::CaseInsensitive);
}

// §25.2: start limited when OBS's newest crash came after the previous start, its crashed thread
// names Roadie, and the connector that ran then is the one running now (an update since then means
// the crash was the old connector's).
inline bool limitAfterCrash(const QDateTime &previousStart, const QString &previousConnector,
                            const QString &runningConnector, const QDateTime &crashedAt, const QString &crashText)
{
  if (!previousStart.isValid() || !crashedAt.isValid() || crashedAt < previousStart)
    return false;
  if (previousConnector.isEmpty() || previousConnector != runningConnector)
    return false;
  return crashedThreadNamesRoadie(crashText);
}

// What safety.json says about the connector running now: the saved limit holds only for the
// connector it was set for, so an update or Back to the previous version clears it.
struct Saved {
  bool limited = false;
  QString reason; // crash, fault or blocked
  QString since;  // ISO time
  QString detail;
};

inline Saved readSaved(const QJsonObject &file, const QString &runningConnector)
{
  Saved saved;
  const QJsonObject limited = file.value(QStringLiteral("limited")).toObject();
  if (limited.isEmpty() || limited.value(QStringLiteral("connector")).toString() != runningConnector)
    return saved;
  const QString reason = limited.value(QStringLiteral("reason")).toString();
  if (reason != QLatin1String("crash") && reason != QLatin1String("fault") && reason != QLatin1String("blocked"))
    return saved;
  saved.limited = true;
  saved.reason = reason;
  saved.since = limited.value(QStringLiteral("since")).toString();
  saved.detail = limited.value(QStringLiteral("detail")).toString().left(300);
  return saved;
}

inline QJsonObject savedJson(const Saved &saved, const QString &runningConnector)
{
  if (!saved.limited)
    return QJsonObject{};
  return QJsonObject{{QStringLiteral("limited"), QJsonObject{{QStringLiteral("connector"), runningConnector},
                                                             {QStringLiteral("reason"), saved.reason},
                                                             {QStringLiteral("since"), saved.since},
                                                             {QStringLiteral("detail"), saved.detail}}}};
}

// The commands a limited connector still runs. Everything else answers `limited`.
inline bool allowedWhileLimited(const QString &action)
{
  return action == QLatin1String("update-plugin") || action == QLatin1String("revert-plugin") ||
         action == QLatin1String("limited-mode");
}

} // namespace SafetyLogic
