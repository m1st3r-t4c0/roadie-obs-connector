#pragma once
// #428: the one call into a dock page, guarded.
//
// obs-browser's QCefWidget::executeJavaScript asks CEF for the page's main frame and calls it without
// checking for null. ScriptGate (script-gate.hpp) keeps calls away from every moment the plugin can
// see coming: a load, a page about to leave, a dialog, a close. CEF also runs on its own thread
// (obs-browser's BrowserManagerThread), so the frame can go between the gate's check and the call,
// and a page whose renderer exits sends no URL or title change at all. Crash reports from 1.1.3 and
// 1.1.4 name that call: SignalDock::runScript from SignalDock::publish, the mic-level timer, with the
// gate open.
//
// On Windows the call runs under a structured exception handler that catches exactly that fault (a
// read of an address in the first 64 KB, which is a null frame's) and nothing else. The call is
// then dropped and the caller is told, instead of OBS closing. Any other fault still reaches OBS's
// crash handler, so a real bug is never hidden. Elsewhere this is a plain call.
//
// Qt and obs-browser only, so tests/browser-probe drives the same guard against the real obs-browser.
#include <string>

class QCefWidget;

namespace ScriptGuard {
// Calls browser->executeJavaScript(script). False when obs-browser found the page with no main
// frame and the call was dropped.
bool executeJavaScript(QCefWidget *browser, const std::string &script);
// The guard itself: runs call(context), and returns false when it faulted reading the null page
// (see above). tests/browser-probe drives it with the same fault obs-browser makes.
bool run(void (*call)(void *context), void *context);
} // namespace ScriptGuard
