#pragma once
// 1.3.0 (roadie docs/specs/music-trivia.md §10.2): the Roadie Muffle filter's math, with no OBS in it,
// so tests/media-muffle can check it. A low-pass then a high-pass, each a 2nd-order biquad (Q 0.707,
// the RBJ cookbook's), whose cutoffs Roadie moves on the filter's own clock.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace MuffleLogic {

// Open: the low-pass at the top of hearing and the high-pass at the bottom. At rest the filter is
// open and passes the audio through untouched.
constexpr double openLow = 20000.0;
constexpr double openHigh = 20.0;
constexpr double minHz = 20.0;
constexpr double maxHz = 20000.0;
constexpr double q = 0.70710678118654752;
constexpr int64_t maxDurationMs = 120000;
// The cutoffs are re-aimed this often inside a block, so a moving cutoff never steps audibly.
constexpr int stepFrames = 32;

inline double clampHz(double hz)
{
  if (!std::isfinite(hz))
    return maxHz;
  return std::min(maxHz, std::max(minHz, hz));
}

// Where a cutoff is `elapsedMs` into a move from `from` to `to` over `durationMs`: even steps in
// pitch (log frequency), not in Hz, so the sweep sounds even.
inline double sweep(double from, double to, double elapsedMs, double durationMs)
{
  from = clampHz(from);
  to = clampHz(to);
  if (durationMs <= 0.0 || elapsedMs >= durationMs)
    return to;
  if (elapsedMs <= 0.0)
    return from;
  return from * std::pow(to / from, elapsedMs / durationMs);
}

// A cutoff `fraction` (0..1) of the way from `from` to `to`, in log frequency.
inline double towards(double from, double to, double fraction)
{
  return sweep(from, to, fraction, 1.0);
}

// One move, as the `muffle` command gives it. The filter reads it against its own clock.
struct Ramp {
  double lowFrom = openLow;
  double lowTo = openLow;
  double highFrom = openHigh;
  double highTo = openHigh;
  double durationMs = 0.0;
  uint64_t startNs = 0;

  double lowAt(uint64_t nowNs) const { return sweep(lowFrom, lowTo, elapsedMs(nowNs), durationMs); }
  double highAt(uint64_t nowNs) const { return sweep(highFrom, highTo, elapsedMs(nowNs), durationMs); }
  double elapsedMs(uint64_t nowNs) const
  {
    return nowNs <= startNs ? 0.0 : static_cast<double>(nowNs - startNs) / 1000000.0;
  }
};

inline bool isOpen(double low, double high) { return low >= openLow && high <= openHigh; }

struct Coefficients {
  double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

// The cutoff a biquad can hold at this sample rate: below Nyquist, with room.
inline double usableHz(double hz, double sampleRate)
{
  return std::min(clampHz(hz), sampleRate * 0.45);
}

inline Coefficients lowPass(double hz, double sampleRate)
{
  const double w0 = 2.0 * 3.14159265358979323846 * usableHz(hz, sampleRate) / sampleRate;
  const double cosw = std::cos(w0);
  const double alpha = std::sin(w0) / (2.0 * q);
  const double a0 = 1.0 + alpha;
  Coefficients c;
  c.b0 = (1.0 - cosw) / 2.0 / a0;
  c.b1 = (1.0 - cosw) / a0;
  c.b2 = c.b0;
  c.a1 = -2.0 * cosw / a0;
  c.a2 = (1.0 - alpha) / a0;
  return c;
}

inline Coefficients highPass(double hz, double sampleRate)
{
  const double w0 = 2.0 * 3.14159265358979323846 * usableHz(hz, sampleRate) / sampleRate;
  const double cosw = std::cos(w0);
  const double alpha = std::sin(w0) / (2.0 * q);
  const double a0 = 1.0 + alpha;
  Coefficients c;
  c.b0 = (1.0 + cosw) / 2.0 / a0;
  c.b1 = -(1.0 + cosw) / a0;
  c.b2 = c.b0;
  c.a1 = -2.0 * cosw / a0;
  c.a2 = (1.0 - alpha) / a0;
  return c;
}

// The biquad's gain at `hz`, for the tests: |H(e^jw)|.
inline double gainAt(const Coefficients &c, double hz, double sampleRate)
{
  const double w = 2.0 * 3.14159265358979323846 * hz / sampleRate;
  const double cr1 = std::cos(w), ci1 = -std::sin(w), cr2 = std::cos(2 * w), ci2 = -std::sin(2 * w);
  const double nr = c.b0 + c.b1 * cr1 + c.b2 * cr2, ni = c.b1 * ci1 + c.b2 * ci2;
  const double dr = 1.0 + c.a1 * cr1 + c.a2 * cr2, di = c.a1 * ci1 + c.a2 * ci2;
  return std::sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
}

// Direct form I: its state is the signal itself, so changing coefficients between samples moves the
// filter without a jump in its memory.
struct Biquad {
  double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  double run(const Coefficients &c, double x)
  {
    double y = c.b0 * x + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2;
    // Denormals and a filter that ran away both become silence rather than noise.
    if (!std::isfinite(y) || std::fabs(y) < 1e-25)
      y = 0.0;
    x2 = x1;
    x1 = x;
    y2 = y1;
    y1 = y;
    return y;
  }
  void reset() { x1 = x2 = y1 = y2 = 0; }
};

constexpr int maxChannels = 8;

// One filter instance's audio-thread state: every channel's two biquads and where the cutoffs are.
struct Chain {
  Biquad low[maxChannels];
  Biquad high[maxChannels];
  // The last two input samples per channel while passing through, so the filters start from the
  // music's own recent past instead of silence.
  float last1[maxChannels] = {};
  float last2[maxChannels] = {};
  double low_ = openLow;
  double high_ = openHigh;
  bool active = false;

  double currentLow() const { return low_; }
  double currentHigh() const { return high_; }

  // Filters one block in place (planar float, `channels` planes of `frames` samples), moving the
  // cutoffs from where they are to the targets across the block in log frequency, re-aimed every
  // stepFrames. Open and staying open passes the block through untouched. Going from passing
  // through to filtering, and back, crossfades over the block, so neither makes a click.
  void process(float *const *planes, int channels, size_t frames, double sampleRate, double targetLow,
               double targetHigh)
  {
    targetLow = clampHz(targetLow);
    targetHigh = clampHz(targetHigh);
    channels = std::min(channels, maxChannels);
    const bool openNow = isOpen(low_, high_) && isOpen(targetLow, targetHigh);
    if (openNow && !active) {
      remember(planes, channels, frames);
      low_ = openLow;
      high_ = openHigh;
      return;
    }
    // +1: fading the filter in this block; -1: fading it out; 0: filtered throughout.
    int fade = 0;
    if (!active) {
      for (int ch = 0; ch < maxChannels; ++ch) {
        low[ch].x1 = low[ch].y1 = high[ch].x1 = high[ch].y1 = last1[ch];
        low[ch].x2 = low[ch].y2 = high[ch].x2 = high[ch].y2 = last2[ch];
      }
      active = true;
      fade = 1;
    } else if (openNow) {
      fade = -1;
    }
    const double startLow = low_;
    const double startHigh = high_;
    for (size_t at = 0; at < frames; at += stepFrames) {
      const size_t end = std::min(frames, at + static_cast<size_t>(stepFrames));
      const double fraction = static_cast<double>(end) / static_cast<double>(frames);
      const Coefficients lp = lowPass(towards(startLow, targetLow, fraction), sampleRate);
      const Coefficients hp = highPass(towards(startHigh, targetHigh, fraction), sampleRate);
      for (int ch = 0; ch < channels; ++ch) {
        float *plane = planes[ch];
        if (!plane)
          continue;
        for (size_t i = at; i < end; ++i) {
          const double dry = plane[i];
          const double wet = high[ch].run(hp, low[ch].run(lp, dry));
          double mix = 1.0;
          if (fade) {
            const double t = static_cast<double>(i + 1) / static_cast<double>(frames);
            mix = fade > 0 ? t : 1.0 - t;
          }
          plane[i] = static_cast<float>(dry + (wet - dry) * mix);
        }
      }
    }
    low_ = targetLow;
    high_ = targetHigh;
    if (fade < 0) {
      for (int ch = 0; ch < maxChannels; ++ch) {
        low[ch].reset();
        high[ch].reset();
      }
      active = false;
      remember(planes, channels, frames);
    }
  }

private:
  void remember(float *const *planes, int channels, size_t frames)
  {
    for (int ch = 0; ch < channels; ++ch) {
      if (!planes[ch] || frames == 0)
        continue;
      last1[ch] = planes[ch][frames - 1];
      last2[ch] = frames > 1 ? planes[ch][frames - 2] : last1[ch];
    }
  }
};

} // namespace MuffleLogic
