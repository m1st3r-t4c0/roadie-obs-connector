// 1.3.0 (music-trivia.md §5.2, §10.2): the muffle math, the media-open allowlist and the state JSON,
// without OBS or a music app.
#include "../../src/media-logic.hpp"
#include "../../src/media-reading.hpp"
#include "../../src/muffle-logic.hpp"
#include <QBuffer>
#include <QCoreApplication>
#include <QImage>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;
static void check(bool ok, const char *what)
{
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok)
    ++failures;
}

static bool isNear(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

static double db(double gain) { return 20.0 * std::log10(gain); }

static void muffleMath()
{
  using namespace MuffleLogic;
  const double rate = 48000.0;
  const Coefficients lp = lowPass(1000.0, rate);
  check(isNear(gainAt(lp, 1.0, rate), 1.0, 1e-3), "low-pass passes DC at unity");
  check(isNear(db(gainAt(lp, 1000.0, rate)), -3.01, 0.05), "low-pass is -3 dB at its cutoff (Q 0.707)");
  check(db(gainAt(lp, 8000.0, rate)) < -30.0, "low-pass at 1 kHz cuts 8 kHz by more than 30 dB");
  const Coefficients hp = highPass(1000.0, rate);
  check(gainAt(hp, 1.0, rate) < 1e-5, "high-pass blocks DC");
  check(isNear(db(gainAt(hp, 1000.0, rate)), -3.01, 0.05), "high-pass is -3 dB at its cutoff");
  check(isNear(gainAt(hp, 20000.0, rate), 1.0, 0.01), "high-pass passes the top at unity");
  check(usableHz(20000.0, 32000.0) < 16000.0, "a cutoff is held below Nyquist");

  check(isNear(sweep(200.0, 20000.0, 50.0, 100.0), 2000.0, 1e-6), "halfway in time is halfway in pitch");
  check(isNear(sweep(200.0, 20000.0, 0.0, 100.0), 200.0, 1e-9), "a sweep starts at from");
  check(isNear(sweep(200.0, 20000.0, 100.0, 100.0), 20000.0, 1e-9), "a sweep ends at to");
  check(isNear(sweep(200.0, 20000.0, 500.0, 100.0), 20000.0, 1e-9), "a sweep holds at to afterwards");
  check(isNear(sweep(200.0, 500.0, 10.0, 0.0), 500.0, 1e-9), "durationMs 0 is a jump to to");
  check(isNear(clampHz(5.0), 20.0, 0) && isNear(clampHz(99999.0), 20000.0, 0) && isNear(clampHz(NAN), 20000.0, 0),
        "cutoffs are clamped to 20..20000 Hz");

  Ramp ramp;
  ramp.lowFrom = 400.0;
  ramp.lowTo = 20000.0;
  ramp.highFrom = 300.0;
  ramp.highTo = 20.0;
  ramp.durationMs = 1000.0;
  ramp.startNs = 1000000000ull;
  check(isNear(ramp.lowAt(ramp.startNs), 400.0, 1e-9) && isNear(ramp.highAt(ramp.startNs), 300.0, 1e-9),
        "a ramp starts at its from values");
  check(isNear(ramp.lowAt(ramp.startNs + 500000000ull), std::sqrt(400.0 * 20000.0), 1e-6),
        "a ramp is on its own clock, in log frequency");
  check(isNear(ramp.lowAt(ramp.startNs - 1), 400.0, 1e-9), "a clock before the start reads the start");
  const Ramp rest;
  check(isOpen(rest.lowAt(0), rest.highAt(0)), "a filter at rest is open");

  // An open filter leaves the audio untouched, bit for bit.
  const size_t frames = 1024;
  std::vector<float> left(frames), right(frames);
  for (size_t i = 0; i < frames; ++i) {
    left[i] = static_cast<float>(0.5 * std::sin(2 * 3.14159265358979 * 440.0 * i / rate));
    right[i] = static_cast<float>(0.25 * std::sin(2 * 3.14159265358979 * 3000.0 * i / rate));
  }
  const std::vector<float> leftIn = left, rightIn = right;
  float *planes[2] = {left.data(), right.data()};
  Chain chain;
  chain.process(planes, 2, frames, rate, openLow, openHigh);
  check(left == leftIn && right == rightIn, "open and staying open passes audio through unchanged");

  // Muffled: a 4 kHz tone through a 400 Hz low-pass mostly disappears.
  Chain muffled;
  muffled.process(planes, 2, frames, rate, 400.0, 20.0); // moves from open to 400 Hz over this block
  std::vector<float> tone(frames * 8);
  for (size_t i = 0; i < tone.size(); ++i)
    tone[i] = static_cast<float>(0.5 * std::sin(2 * 3.14159265358979 * 4000.0 * i / rate));
  double peak = 0;
  for (size_t block = 0; block < 8; ++block) {
    float *one[1] = {tone.data() + block * frames};
    muffled.process(one, 1, frames, rate, 400.0, 20.0);
    if (block >= 2)
      for (size_t i = 0; i < frames; ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(one[0][i])));
  }
  check(peak < 0.5 * 0.05, "a 4 kHz tone through a 400 Hz low-pass drops below -26 dB");
  check(isNear(muffled.currentLow(), 400.0, 1e-9), "the chain remembers where its cutoff is");

  // A cutoff swept across a block makes no click: sample to sample, the output never jumps by more
  // than the input's own largest step plus a small margin.
  Chain moving;
  std::vector<float> slow(frames * 4);
  for (size_t i = 0; i < slow.size(); ++i)
    slow[i] = static_cast<float>(0.8 * std::sin(2 * 3.14159265358979 * 220.0 * i / rate));
  double inputStep = 0;
  for (size_t i = 1; i < slow.size(); ++i)
    inputStep = std::max(inputStep, std::fabs(static_cast<double>(slow[i]) - slow[i - 1]));
  const double targets[4] = {20000.0, 300.0, 20000.0, 150.0};
  double outputStep = 0;
  float last = 0;
  for (size_t block = 0; block < 4; ++block) {
    float *one[1] = {slow.data() + block * frames};
    moving.process(one, 1, frames, rate, targets[block], 20.0);
    for (size_t i = 0; i < frames; ++i) {
      if (block || i)
        outputStep = std::max(outputStep, std::fabs(static_cast<double>(one[0][i]) - last));
      last = one[0][i];
    }
  }
  std::printf("  largest step: music %.4f, filtered %.4f\n", inputStep, outputStep);
  check(outputStep <= inputStep * 1.5, "a moving cutoff makes no step bigger than the music's own");

  // Back to open: one block fades the filter out, and from the next the audio is untouched again.
  std::vector<float> after(frames * 2);
  for (size_t i = 0; i < after.size(); ++i)
    after[i] = static_cast<float>(0.8 * std::sin(2 * 3.14159265358979 * 220.0 * (i + slow.size()) / rate));
  const std::vector<float> afterIn = after;
  float *first[1] = {after.data()};
  moving.process(first, 1, frames, rate, 20000.0, 20.0); // sweeps 150 Hz up to open
  float *second[1] = {after.data() + frames};
  moving.process(second, 1, frames, rate, 20000.0, 20.0); // fades out
  std::vector<float> again(afterIn.begin(), afterIn.begin() + frames);
  float *fourth[1] = {again.data()};
  moving.process(fourth, 1, frames, rate, 20000.0, 20.0);
  check(std::equal(again.begin(), again.end(), afterIn.begin()), "after a muffle ends, the filter is transparent again");

  // Silence stays silence; a filter never invents noise or runs away.
  Chain quiet;
  std::vector<float> zero(frames, 0.0f);
  float *z[1] = {zero.data()};
  quiet.process(z, 1, frames, rate, 300.0, 200.0);
  bool silent = true;
  for (float v : zero)
    silent = silent && v == 0.0f;
  check(silent, "silence in, silence out");
}

static void allowlist()
{
  using MediaLogic::allowedOpenUrl;
  check(allowedOpenUrl("spotify:playlist:37i9dQZF1DXcBWIGoYBM5M") == "spotify:playlist:37i9dQZF1DXcBWIGoYBM5M",
        "a Spotify playlist URI is allowed");
  check(!allowedOpenUrl("https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M?si=abc").isEmpty(),
        "an open.spotify.com link is allowed");
  check(!allowedOpenUrl("https://music.apple.com/us/playlist/x/pl.123").isEmpty(), "a music.apple.com link is allowed");
  check(!allowedOpenUrl("https://music.youtube.com/playlist?list=PL123").isEmpty(), "a music.youtube.com link is allowed");
  check(!allowedOpenUrl("https://www.youtube.com/playlist?list=PL123").isEmpty(), "a www.youtube.com link is allowed");
  const char *refused[] = {
      "",
      "spotify:",
      "spotify:playlist:abc&calc",
      "spotify:playlist:abc def",
      "http://open.spotify.com/playlist/x",
      "https://open.spotify.com.evil.example/playlist/x",
      "https://evil.example/https://open.spotify.com/",
      "https://youtube.com/watch?v=x",
      "https://m.youtube.com/watch?v=x",
      "https://user@open.spotify.com/playlist/x",
      "https://open.spotify.com:8443/playlist/x",
      "file:///C:/Windows/System32/calc.exe",
      "C:\\Windows\\System32\\calc.exe",
      "ms-settings:privacy",
      "javascript:alert(1)",
      "https://open.spotify.com/playlist/x\n",
      "https://open.spotify.com/play list",
      "https://www.youtube.com/\xc3\xa9",
      "SPOTIFY:playlist:x",
  };
  bool all = true;
  for (const char *each : refused)
    if (!allowedOpenUrl(QString::fromUtf8(each)).isEmpty()) {
      std::printf("  allowed by mistake: %s\n", each);
      all = false;
    }
  check(all, "anything else is refused (other schemes, hosts, ports, user info, spaces, look-alikes)");
  check(allowedOpenUrl(QString(2100, QLatin1Char('a')).prepend("https://www.youtube.com/")).isEmpty(),
        "a link longer than 2048 characters is refused");
}

static QString jpegDataUrl(int width, int height)
{
  QImage image(width, height, QImage::Format_RGB888);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      image.setPixel(x, y, qRgb((x * 7 + y * 3) % 256, (x * y) % 256, (x ^ y) % 256));
  QByteArray png;
  QBuffer buffer(&png);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return MediaLogic::encodeArt(png);
}

static void stateJson()
{
  using namespace MediaLogic;
  const QString key = trackKey("Spotify.exe", "Song", "Band", "Album");
  check(QRegularExpression("^[0-9a-f]{16}$").match(key).hasMatch(), "trackKey is 16 hex characters");
  check(key == trackKey("Spotify.exe", "Song", "Band", "Album"), "trackKey is stable");
  check(key != trackKey("Spotify.exe", "Song", "Band", "Album (Live)"), "trackKey changes with the album");
  check(key != trackKey("Other.exe", "Song", "Band", "Album"), "trackKey changes with the app");
  check(trackKey("Spotify.exe", "", "Band", "Album").isEmpty(), "no title, no trackKey");

  Snapshot none;
  none.at = 1700000000000;
  for (int i = 0; i < 25; ++i)
    none.apps.append(App{QStringLiteral("App%1.exe").arg(i), QString()});
  QJsonObject media = mediaJson(none, true);
  const QStringList names{"apps", "app", "status", "title", "artist", "album", "positionMs", "durationMs", "at", "trackKey", "art"};
  bool keys = media.keys().size() == names.size();
  for (const QString &name : names)
    keys = keys && media.contains(name);
  check(keys, "media has exactly the contract's fields");
  check(media.value("apps").toArray().size() == 20, "at most 20 apps");
  check(media.value("apps").toArray().at(0).toObject().value("name").toString() == "App0.exe",
        "an app with no display name is named by its id");
  check(media.value("app").isNull() && media.value("status").toString() == "none" && media.value("title").isNull() &&
            media.value("trackKey").isNull() && media.value("art").isNull(),
        "nothing watched: app null, status none, the rest null, apps still listed");
  check(media.value("at").toDouble() == 1700000000000.0, "at is epoch milliseconds");

  Snapshot gone;
  gone.app = "Spotify.exe";
  gone.status = "none";
  gone.title = "Old";
  gone.trackKey = key;
  media = mediaJson(gone, true);
  check(media.value("app").toString() == "Spotify.exe" && media.value("status").toString() == "none" &&
            media.value("title").isNull() && media.value("trackKey").isNull(),
        "the watched app with no session: status none and no track");

  Snapshot playing;
  playing.app = "Spotify.exe";
  playing.apps.append(App{"Spotify.exe", "Spotify"});
  playing.status = "playing";
  playing.title = field(QString(400, QLatin1Char('t')));
  playing.artist = "Band";
  playing.album = "";
  playing.hasPosition = true;
  playing.positionMs = 61000;
  playing.hasDuration = true;
  playing.durationMs = 200000;
  playing.at = 1700000000123;
  playing.trackKey = key;
  playing.art = jpegDataUrl(640, 640);
  check(!playing.art.isEmpty() && playing.art.startsWith("data:image/jpeg;base64,") && playing.art.size() <= maxArtChars,
        "a 640 px cover becomes a JPEG data URL within 40,000 characters");
  QImage decoded;
  decoded.loadFromData(QByteArray::fromBase64(playing.art.mid(23).toLatin1()));
  check(!decoded.isNull() && decoded.width() <= 256 && decoded.height() <= 256, "the cover is scaled to 256 px or less");
  check(encodeArt(QByteArray("not a picture")).isEmpty(), "bytes that are no picture give no cover");

  media = mediaJson(playing, true);
  check(media.value("status").toString() == "playing", "status playing");
  check(media.value("title").toString().size() == 300, "title is cut to 300 characters");
  check(media.value("artist").toString() == "Band" && media.value("album").isNull(), "an empty album is null");
  check(media.value("positionMs").toDouble() == 61000 && media.value("durationMs").toDouble() == 200000,
        "position and duration in milliseconds");
  check(media.value("trackKey").toString() == key, "trackKey is carried");
  check(media.value("art").toString() == playing.art, "art in the first state after the track changed");
  check(mediaJson(playing, false).value("art").isNull(), "art null in every later state");
  playing.art = QStringLiteral("data:image/jpeg;base64,") + QString(maxArtChars, QLatin1Char('A'));
  check(mediaJson(playing, true).value("art").isNull(), "art longer than 40,000 characters is left out");
  playing.art = QStringLiteral("data:image/png;base64,AAAA");
  check(mediaJson(playing, true).value("art").isNull(), "only a JPEG data URL is sent as art");
  playing.hasPosition = playing.hasDuration = false;
  media = mediaJson(playing, false);
  check(media.value("positionMs").isNull() && media.value("durationMs").isNull(), "unknown position and length are null");

  QVector<MuffleFilter> filters{{"Spotify capture", "Roadie Muffle"}, {"", "x"}, {"Music", "Roadie Muffle 2"}};
  const QJsonObject muffle = muffleJson(filters);
  const QByteArray json = QJsonDocument(muffle).toJson(QJsonDocument::Compact);
  check(json == R"({"filters":[{"filter":"Roadie Muffle","source":"Spotify capture"},{"filter":"Roadie Muffle 2","source":"Music"}]})",
        "muffle lists every filter by source and filter name");
}

#ifdef _WIN32
// 1.3.1 (roadie to-do #494): an app that is closing. Windows still lists it, and answers null for
// everything asked of it. 1.3.0 used the null timeline, and OBS crashed.
namespace wmc = winrt::Windows::Media::Control;
struct ClosingSession : winrt::implements<ClosingSession, wmc::IGlobalSystemMediaTransportControlsSession> {
  winrt::hstring SourceAppUserModelId() { return L"Spotify.exe"; }
  winrt::Windows::Foundation::IAsyncOperation<wmc::GlobalSystemMediaTransportControlsSessionMediaProperties>
  TryGetMediaPropertiesAsync() { return nullptr; }
  wmc::GlobalSystemMediaTransportControlsSessionTimelineProperties GetTimelineProperties() { return nullptr; }
  wmc::GlobalSystemMediaTransportControlsSessionPlaybackInfo GetPlaybackInfo() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryPlayAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryPauseAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryStopAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryRecordAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryFastForwardAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryRewindAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TrySkipNextAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TrySkipPreviousAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryChangeChannelUpAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryChangeChannelDownAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryTogglePlayPauseAsync() { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryChangeAutoRepeatModeAsync(winrt::Windows::Media::MediaPlaybackAutoRepeatMode) { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryChangePlaybackRateAsync(double) { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryChangeShuffleActiveAsync(bool) { return nullptr; }
  winrt::Windows::Foundation::IAsyncOperation<bool> TryChangePlaybackPositionAsync(int64_t) { return nullptr; }
  winrt::event_token TimelinePropertiesChanged(const winrt::Windows::Foundation::TypedEventHandler<MediaReading::Session, wmc::TimelinePropertiesChangedEventArgs> &) { return {}; }
  void TimelinePropertiesChanged(const winrt::event_token &) {}
  winrt::event_token PlaybackInfoChanged(const winrt::Windows::Foundation::TypedEventHandler<MediaReading::Session, wmc::PlaybackInfoChangedEventArgs> &) { return {}; }
  void PlaybackInfoChanged(const winrt::event_token &) {}
  winrt::event_token MediaPropertiesChanged(const winrt::Windows::Foundation::TypedEventHandler<MediaReading::Session, wmc::MediaPropertiesChangedEventArgs> &) { return {}; }
  void MediaPropertiesChanged(const winrt::event_token &) {}
};

static void closingApp()
{
  const auto session = winrt::make<ClosingSession>().as<MediaReading::Session>();
  const MediaReading::Timeline timeline = MediaReading::timelineOf(session, true);
  check(!timeline.hasPosition && !timeline.hasDuration, "a closing app with no timeline: position and length unknown");
  check(MediaReading::statusOf(session, "playing") == "playing", "a closing app with no status keeps the last one");
  check(MediaReading::statusOf(session, "") == "stopped", "a closing app with no status and no last one is stopped");
}
#endif

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  muffleMath();
  allowlist();
  stateJson();
#ifdef _WIN32
  closingApp();
#endif
  std::printf("%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures);
  return failures ? 1 : 0;
}
