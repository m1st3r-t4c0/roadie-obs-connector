# Media and muffle probe

Qt only, no OBS and no Windows media controls. Checks the 1.3.0 Music Trivia pieces that can be
checked without a music app (roadie `docs/specs/music-trivia.md` §5.2, §10.2):

- **Muffle math:** the biquads' gain (unity at rest, -3 dB at the cutoff), the log-frequency sweep,
  clamping, that an open filter leaves the audio untouched, and that a moving cutoff makes no step
  larger than the signal itself allows.
- **The media-open allowlist:** Spotify URIs and the four https music sites only.
- **The `media` and `muffle` state objects:** field names, nulls, 300-character fields, the 16-hex
  track key, the cover only when asked for and only within 40,000 characters, at most 20 apps.
- **A closing music app (1.3.1, #494):** a session that answers null for its timeline and playback
  info reads as unknown, and does not crash. Windows only.

Configure with the same `CMAKE_PREFIX_PATH` as the plugin (Qt 6.5.3 from the pinned SDK), build
Release, and run `media-muffle-probe.exe` with Qt's `bin` first in PATH. It opens no window.
Exit 0 is a pass.

It does not read a real media session, drive a real music app or run inside OBS's audio thread.
