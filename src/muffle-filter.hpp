#pragma once
// 1.3.0 (roadie docs/specs/music-trivia.md §10.2): the Roadie Muffle audio filter. The streamer adds
// it to the source that carries the music; Roadie's `muffle` command moves every instance's cutoffs
// together, and `muffle-reset` opens them all.
#include <QJsonObject>

namespace Muffle {

// Registers the filter with OBS (`roadie_muffle_filter`). In obs_module_load, before OBS loads the
// scene collection.
void registerFilter();

// The `muffle` command: {"ok":true,"filters":n}, or no-filter / bad-command.
QJsonObject run(const QJsonObject &command);

// The `muffle-reset` command, and a connector that goes limited: every instance open at once.
QJsonObject reset();

// The `muffle` object for roadie:obs-state: { filters: [{ source, filter }] }.
QJsonObject stateJson();

} // namespace Muffle
