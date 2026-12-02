#include <cmath>
#include <cstdlib>
#include <vector>

#include "check.hpp"
#include "resample_24k_16k.hpp"
#include "wake_detector.hpp"
#include "wake_golden.hpp"

namespace {

// The signal wake_golden.hpp was generated from (tests/golden.py in the PR notes): one second of
// LCG noise, with a 400 Hz square wave added after the first quarter second.
std::vector<int16_t> golden_signal() {
  std::vector<int16_t> x(16000);
  uint32_t seed = 12345;
  for (size_t n = 0; n < x.size(); ++n) {
    seed = seed * 1103515245u + 12345u;
    const int noise = static_cast<int>((seed >> 16) & 0x0FFF) - 2048;
    const int tone = (n / 20) % 2 == 0 ? 6000 : -6000;
    x[n] = static_cast<int16_t>(noise + (n >= 4000 ? tone : 0));
  }
  return x;
}

std::vector<int16_t> sine(double hz, double rate, size_t count, double amp) {
  std::vector<int16_t> v(count);
  for (size_t i = 0; i < count; ++i) v[i] = static_cast<int16_t>(std::lround(amp * std::sin(2 * M_PI * hz * i / rate)));
  return v;
}

double rms(const std::vector<int16_t>& v, size_t skip) {
  double s = 0;
  for (size_t i = skip; i < v.size(); ++i) s += double(v[i]) * v[i];
  return std::sqrt(s / double(v.size() - skip));
}

}  // namespace

TEST("wake detector: features match microWakeWord's training frontend, row for row") {
  std::vector<std::vector<int8_t>> rows;
  hg::WakeDetector d;
  hg::WakeDetector::Config c;
  c.stride = 1;  // one row per call, so every row is seen
  CHECK(d.begin(c, [&](const int8_t* f, size_t n, uint8_t& score) {
    rows.emplace_back(f, f + n);
    score = 0;
    return true;
  }));
  const auto x = golden_signal();
  // Fed in uneven pieces, as the microphone delivers them.
  for (size_t off = 0; off < x.size();) {
    const size_t n = std::min<size_t>(x.size() - off, 97 + off % 211);
    d.feed(x.data() + off, n);
    off += n;
  }
  CHECK(rows.size() >= size_t(wake_golden::kRows));
  int mismatches = 0;
  for (size_t p = 0; p < sizeof(wake_golden::kPick) / sizeof(int); ++p) {
    const auto& row = rows[static_cast<size_t>(wake_golden::kPick[p])];
    for (size_t i = 0; i < 40; ++i)
      if (std::abs(row[i] - wake_golden::kExpected[p][i]) > 0) ++mismatches;
  }
  CHECK_EQ(mismatches, 0);
}

TEST("wake detector: the window mean must reach the cutoff, then it rests and starts afresh") {
  std::vector<uint8_t> script;
  size_t at = 0;
  hg::WakeDetector d;
  hg::WakeDetector::Config c;
  c.window = 5;
  c.cutoff_percent = 97;  // 247.35 of 255
  c.refractory_ms = 300;  // 10 inferences at 30 ms
  CHECK(d.begin(c, [&](const int8_t*, size_t, uint8_t& score) {
    score = at < script.size() ? script[at] : 0;
    ++at;
    return true;
  }));
  // One inference per 480 samples (3 rows of 10 ms at 16 kHz) once the 30 ms window is full.
  std::vector<int16_t> quiet(480, 0);
  auto step = [&] { return d.feed(quiet.data(), quiet.size()); };
  script = {255, 255, 255, 255, 200, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
  bool heard_at_10 = false;
  int heard = 0;
  for (int i = 0; i < 12; ++i) {
    const bool h = step();
    heard += h;
    if (i == 10 && h) heard_at_10 = true;
  }
  // 255 x4 + 200 averages 244: not yet. Five 255s in a row do it.
  CHECK_EQ(heard, 1);
  CHECK(!heard_at_10 || heard == 1);
  // The refractory period swallows the rest of the 255s.
  for (int i = 0; i < 9; ++i) CHECK(!step());

  // A lower cutoff wakes on less; 0 goes back to the manifest's.
  d.reset();
  at = 0;
  script.assign(30, 200);
  d.set_cutoff_percent(75);  // 191.25
  bool any = false;
  for (int i = 0; i < 10; ++i) any = step() || any;
  CHECK(any);
  d.set_cutoff_percent(0);
  CHECK_EQ(d.cutoff_percent(), 97);
}

TEST("wake detector: reset() clears half-built windows, so old scores can't add to new ones") {
  uint8_t next = 255;
  hg::WakeDetector d;
  hg::WakeDetector::Config c;
  c.window = 5;
  CHECK(d.begin(c, [&](const int8_t*, size_t, uint8_t& score) {
    score = next;
    return true;
  }));
  std::vector<int16_t> quiet(480, 0);
  for (int i = 0; i < 4; ++i) CHECK(!d.feed(quiet.data(), quiet.size()));  // four 255s
  d.reset();
  next = 255;
  int heard_after = -1;
  for (int i = 0; i < 8 && heard_after < 0; ++i)
    if (d.feed(quiet.data(), quiet.size())) heard_after = i;
  CHECK(heard_after >= 4);  // a whole new window of five
}

TEST("resampler: 24 kHz to 16 kHz keeps speech-band tones and their level, in any chunk sizes") {
  hg::Resample24kTo16k r;
  const auto in = sine(1000, 24000, 24000, 10000);
  std::vector<int16_t> out;
  for (size_t off = 0; off < in.size();) {
    const size_t n = std::min<size_t>(in.size() - off, 480 + off % 37);
    r.process(in.data() + off, n, out);
    off += n;
  }
  CHECK(out.size() >= 15990 && out.size() <= 16000);
  // Same level (a sine's RMS is amplitude / sqrt 2), past the filter's start-up.
  CHECK(std::fabs(rms(out, 100) - 10000 / std::sqrt(2.0)) < 150);
  // Same pitch: 1 kHz crosses zero 2000 times a second of output.
  int crossings = 0;
  for (size_t i = 101; i < out.size(); ++i) crossings += (out[i - 1] < 0) != (out[i] < 0);
  const double expected = 2000.0 * double(out.size() - 101) / 16000.0;
  CHECK(std::fabs(crossings - expected) < 3);

  hg::Resample24kTo16k whole;
  std::vector<int16_t> once;
  whole.process(in.data(), in.size(), once);
  CHECK(once == out);  // chunking changes nothing
}

TEST("resampler: tones above the new Nyquist limit are filtered, not folded into speech") {
  hg::Resample24kTo16k r;
  const auto in = sine(11000, 24000, 24000, 10000);  // would alias to 5 kHz
  std::vector<int16_t> out;
  r.process(in.data(), in.size(), out);
  CHECK(rms(out, 100) < 0.05 * 10000 / std::sqrt(2.0));  // at least 26 dB down
}
