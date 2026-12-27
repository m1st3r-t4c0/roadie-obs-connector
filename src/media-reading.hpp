#pragma once
// 1.3.1 (roadie to-do #494): what Windows' media controls say about one app, with no OBS in it, so
// tests/media-muffle can hand it a session that answers nothing.
//
// Windows may answer null for any of these while an app closes or changes track. A call on a null
// C++/WinRT object is an access violation, not an exception: `catch (...)` never sees it. Every object
// Windows hands back is checked here before it is used.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// C++/WinRT ships with the Windows SDK: no library of ours. Its headers are not ours to warn about.
#pragma warning(push, 0)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#pragma warning(pop)
#include <QString>
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace MediaReading {
namespace wmc = winrt::Windows::Media::Control;
using Session = wmc::GlobalSystemMediaTransportControlsSession;
using Status = wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

template <typename Duration> int64_t toMs(Duration value)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(value).count();
}

// playing, paused or stopped. Changing (between tracks) and no answer keep the last status, so a skip
// is not reported as a stop.
inline QString statusOf(const Session &session, const QString &last)
{
  const auto info = session.GetPlaybackInfo();
  const Status status = info ? info.PlaybackStatus() : Status::Changing;
  if (status == Status::Playing)
    return QStringLiteral("playing");
  if (status == Status::Paused)
    return QStringLiteral("paused");
  if (status == Status::Changing && !last.isEmpty())
    return last;
  return QStringLiteral("stopped");
}

struct Timeline {
  bool hasPosition = false;
  int64_t positionMs = 0;
  bool hasDuration = false;
  int64_t durationMs = 0;
};

// Where the track is now. No answer: neither the position nor the length is known.
inline Timeline timelineOf(const Session &session, bool playing)
{
  Timeline out;
  const auto timeline = session.GetTimelineProperties();
  if (!timeline)
    return out;
  const int64_t duration = toMs(timeline.EndTime() - timeline.StartTime());
  int64_t position = toMs(timeline.Position() - timeline.StartTime());
  // Apps report the position now and then; while playing it has moved on since.
  const auto updated = timeline.LastUpdatedTime();
  if (playing && updated.time_since_epoch().count() != 0) {
    const int64_t since = toMs(winrt::clock::now() - updated);
    if (since > 0 && since < 24 * 3600 * 1000)
      position += since;
  }
  out.hasDuration = duration > 0;
  out.durationMs = out.hasDuration ? duration : 0;
  if (out.hasDuration)
    position = std::min(position, duration);
  out.hasPosition = out.hasDuration || position > 0;
  out.positionMs = std::max<int64_t>(0, position);
  return out;
}

} // namespace MediaReading
#endif
