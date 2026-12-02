// Streaming 24 kHz -> 16 kHz resampler for mono PCM16 (the codec boards' microphone rate to
// the wake word model's). Each output sample sits either on an input sample or halfway
// between two, so two fixed windowed-sinc filters cover every output: a low-pass at about
// 7.4 kHz keeps what lies above the new 8 kHz Nyquist limit from folding back into speech.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hg {

class Resample24kTo16k {
 public:
  static constexpr int kHalf = 8;  // taps on each side of an output's position

  Resample24kTo16k() {
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kCutoff = 7400.0 / 12000.0;  // of the input's Nyquist frequency
    for (int phase = 0; phase < 2; ++phase) {
      double coef[kTaps];
      double sum = 0;
      for (int k = 0; k < kTaps; ++k) {
        // Distance in input samples from the output's position to the tap's sample.
        const double d = (k - kHalf) - (phase ? 0.5 : 0.0);
        const double x = kCutoff * d;
        const double sinc = x == 0 ? 1.0 : std::sin(kPi * x) / (kPi * x);
        const double w = 0.42 + 0.5 * std::cos(kPi * d / (kHalf + 1)) + 0.08 * std::cos(2 * kPi * d / (kHalf + 1));
        coef[k] = kCutoff * sinc * w;
        sum += coef[k];
      }
      for (int k = 0; k < kTaps; ++k) taps_[phase][k] = static_cast<float>(coef[k] / sum);  // unity gain at DC
    }
    reset();
  }

  void reset() {
    buf_.assign(kHalf, 0);  // silence before the first sample
    next_ = 2 * kHalf;       // the first output sits on the first real input sample
  }

  // Appends the 16 kHz samples for `count` new 24 kHz samples to `out`: two outputs for every
  // three inputs, give or take one at a chunk's edge.
  void process(const int16_t* in, size_t count, std::vector<int16_t>& out) {
    buf_.insert(buf_.end(), in, in + count);
    // next_ is the output's position in half input samples from the start of buf_.
    while (true) {
      const size_t i = next_ / 2;
      const int phase = static_cast<int>(next_ % 2);
      if (i + kHalf + 1 > buf_.size()) break;  // its last tap hasn't arrived yet
      // Single precision: the ESP32-S3 has a float unit but does doubles in software.
      float acc = 0;
      const int16_t* s = &buf_[i - kHalf];
      for (int k = 0; k < kTaps; ++k) acc += taps_[phase][k] * static_cast<float>(s[k]);
      const long v = std::lrintf(acc);
      out.push_back(static_cast<int16_t>(v > 32767 ? 32767 : v < -32768 ? -32768 : v));
      next_ += 3;  // 1.5 input samples per output sample
    }
    // Keep only what the next outputs still need.
    const size_t keep_from = next_ / 2 - kHalf;
    if (keep_from > 0) {
      buf_.erase(buf_.begin(), buf_.begin() + static_cast<long>(keep_from));
      next_ -= 2 * keep_from;
    }
  }

 private:
  static constexpr int kTaps = 2 * kHalf + 1;
  float taps_[2][kTaps] = {};
  std::vector<int16_t> buf_;
  size_t next_ = 0;
};

}  // namespace hg
