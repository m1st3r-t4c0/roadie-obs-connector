#pragma once
// 1.3.0 (roadie docs/specs/music-trivia.md §5.2): the song playing in the streamer's own music app,
// read from Windows' media controls (GlobalSystemMediaTransportControlsSessionManager), and play,
// pause, next and previous sent back to it. Roadie never calls a music service's API for this.
//
// Windows only. Every WinRT call runs on the media thread, never on OBS's UI or audio thread; the
// UI thread reads the last snapshot, and answers come back to the UI thread. On another OS this
// does nothing: supported() is false and the commands answer `unsupported`.
#include "media-logic.hpp"
#include <QJsonObject>
#include <functional>

namespace MediaSession {

using Done = std::function<void(const QJsonObject &outcome)>;

// True on Windows: the `media-session` capability.
bool supported();

// On the UI thread, once OBS has loaded: reads the watched app from settings.json and starts the
// media thread. `changed` runs on the UI thread when the watched app's track, play status or cover
// changes, so the state goes to Roadie at once.
void start(std::function<void()> changed);

// On the UI thread, before OBS closes: stops the media thread. Answers not yet given are dropped.
void stop();

// The last reading, for roadie:obs-state.
MediaLogic::Snapshot snapshot();

// media-watch: `app` (an AppUserModelId, or null for none). Saved, so it survives a restart.
QJsonObject watch(const QJsonObject &command);

// media-control and media-open answer later, on the UI thread, through `done`.
void control(const QJsonObject &command, Done done);
void open(const QJsonObject &command, Done done);

} // namespace MediaSession
