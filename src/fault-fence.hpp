#pragma once
// Roadie spec obs-plugin.md §25.3: a fault in the connector turns the connector off, not OBS.
//
// Every place OBS or Qt calls into the connector (its timers, the dock page's events, OBS's frontend
// events, scene events, the audio callback) runs inside Fence::guard. On Windows that call runs under
// a structured exception handler that catches an access violation (or an integer divide by zero)
// whose faulting instruction is in this DLL or in obs-browser's (the call into a dock page), and
// nothing else. A fault inside OBS itself or Qt still reaches OBS's crash handler: OBS may hold its
// own locks there, and going on could freeze OBS mid-stream, which is worse than a crash.
//
// A caught fault turns the connector Off for the session (safety.hpp), and is written as a crash
// report in OBS's format, marked as caught, which goes to Roadie on the next start. Nothing is hidden.
//
// The fence holds no C++ object in the frame that has __try (the compiler requires it). Code between
// the fence and the fault does not run its destructors when the fault is caught, so the connector
// never runs again this session: Off is final until OBS restarts.
//
// ScriptGuard (script-guard.hpp) still handles its one known fault, a page with no main frame, inside
// this fence: that one only drops the call.
#include "safety.hpp"
#include <memory>
#include <type_traits>

namespace Fence {
// Runs call(context) unless the connector is Off. False when it is Off, or when a fault was caught.
// `where` names the entry point in the report ("SignalDock::publish").
bool run(const char *where, void (*call)(void *context), void *context);

template <typename Fn> bool guard(const char *where, Fn &&fn)
{
  using Body = std::remove_reference_t<Fn>;
  void *context = const_cast<void *>(static_cast<const void *>(std::addressof(fn)));
  return run(where, [](void *each) { (*static_cast<Body *>(each))(); }, context);
}

// Tests only: raise the fault the fence catches, from inside this DLL.
void faultForTest();
} // namespace Fence
