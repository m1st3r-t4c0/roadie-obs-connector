#pragma once
// Roadie spec obs-plugin.md §25: the connector stops instead of OBS.
//
// One mode for the whole connector, shared by every dock page:
//  - Full: everything, as before 1.2.0.
//  - Limited: the dock page loads and gets the 5-second state frame, crash reports and the answers
//    to Update and Back to the previous version. No mic level, layout frame, stream health or audio
//    tap, and Roadie's other OBS commands answer `limited`. Stage's scene and layout events keep
//    going (they never enter the dock page). Set at start after a crash in Roadie (§25.2), after a
//    fault the fence caught (§25.3), or by the dock when Roadie turned this version off (§25.4).
//    Saved in safety.json for this connector version, so it lasts until a different connector runs
//    or the streamer turns it back on in Tools → Roadie Signal….
//  - Off: a fault the fence caught (fault-fence.hpp). Nothing into the page and no OBS work for the
//    rest of this OBS session; the next start is Limited.
#include "safety-logic.hpp"
#include <QJsonObject>
#include <QString>
#include <functional>

namespace Safety {

using SafetyLogic::Mode;

Mode mode();
inline bool limited() { return mode() != Mode::Full; }
inline bool off() { return mode() == Mode::Off; }

// At OBS start, before any dock page: reads safety.json and OBS's newest crash report (§25.2).
void startup();

// Limited from now on, and on later starts of this connector. `reason` is crash, fault or blocked.
// Does nothing while Off.
void limit(const QString &reason, const QString &detail);

// A fault the fence caught: Off for this session, Limited (reason fault) on the next start, and the
// fault written as a crash report for Roadie (`report`, OBS's crash-report format).
void turnOff(const QString &where, const QString &report);

// Tools → Roadie Signal…: clears the saved limit. True when the connector is Full again now; false
// when it is Off this session (it is Full from the next start).
bool restore();

// For roadie:obs-state: { mode, reason?, since?, detail? }.
QJsonObject describe();

// One line for the Tools dialog.
QString statusLine();

// Called on the UI thread after every mode change.
void onChange(std::function<void()> listener);

// plugin_config/<module>/faults: the fence's reports, read with OBS's own (crash-reports.cpp).
QString faultDirectory();

} // namespace Safety
