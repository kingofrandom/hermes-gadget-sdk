#include "wake_detector.hpp"

#include <algorithm>
#include <cmath>

#include "tensorflow/lite/experimental/microfrontend/lib/frontend.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend_util.h"

namespace hg {
namespace {

// The frontend settings microWakeWord trains with (pymicro-features 2.0, which wraps the same
// TensorFlow frontend): a 30 ms window every 10 ms, 40 channels from 125 Hz to 7.5 kHz, noise
// reduction, per-channel gain control and log scaling.
void fill_config(FrontendConfig& c) {
  c.window.size_ms = 30;
  c.window.step_size_ms = WakeDetector::kStepMs;
  c.filterbank.num_channels = WakeDetector::kFeatures;
  c.filterbank.lower_band_limit = 125.0f;
  c.filterbank.upper_band_limit = 7500.0f;
  c.noise_reduction.smoothing_bits = 10;
  c.noise_reduction.even_smoothing = 0.025f;
  c.noise_reduction.odd_smoothing = 0.06f;
  c.noise_reduction.min_signal_remaining = 0.05f;
  c.pcan_gain_control.enable_pcan = 1;
  c.pcan_gain_control.strength = 0.95f;
  c.pcan_gain_control.offset = 80.0f;
  c.pcan_gain_control.gain_bits = 21;
  c.log_scale.enable_log = 1;
  c.log_scale.scale_shift = 6;
}

// Training feeds the model the frontend's output times this before quantizing it with the
// input tensor's scale and zero point.
constexpr float kFeatureScale = 0.0390625f;

}  // namespace

WakeDetector::WakeDetector() = default;

WakeDetector::~WakeDetector() {
  if (frontend_) {
    FrontendFreeStateContents(frontend_);
    delete frontend_;
  }
}

int8_t WakeDetector::quantize(uint16_t value, float scale, int zero_point) {
  const long q = std::lrintf(static_cast<float>(value) * kFeatureScale / scale) + zero_point;
  return static_cast<int8_t>(std::max(-128L, std::min(127L, q)));
}

bool WakeDetector::begin(const Config& config, Infer infer) {
  if (!infer || config.stride == 0 || config.window == 0 || config.input_scale <= 0) return false;
  config_ = config;
  infer_ = std::move(infer);
  if (!frontend_) {
    FrontendConfig fc{};
    fill_config(fc);
    frontend_ = new FrontendState{};
    if (!FrontendPopulateState(&fc, frontend_, kSampleRate)) {
      delete frontend_;
      frontend_ = nullptr;
      return false;
    }
  }
  rows_.assign(static_cast<size_t>(config_.stride) * kFeatures, 0);
  scores_.assign(config_.window, 0);
  set_cutoff_percent(0);
  reset();
  return true;
}

void WakeDetector::set_cutoff_percent(uint8_t percent) {
  cutoff_ = percent >= 1 && percent <= 99 ? percent : config_.cutoff_percent;
}

void WakeDetector::reset() {
  if (frontend_) FrontendReset(frontend_);
  row_count_ = 0;
  std::fill(scores_.begin(), scores_.end(), 0);
  score_next_ = score_count_ = 0;
  quiet_inferences_ = 0;
  last_score_ = peak_mean_ = 0;
}

bool WakeDetector::feed(const int16_t* samples, size_t count) {
  if (!frontend_ || !infer_) return false;
  bool heard = false;
  while (count > 0) {
    size_t read = 0;
    const FrontendOutput out = FrontendProcessSamples(frontend_, samples, count, &read);
    if (read == 0 && out.size == 0) break;  // never expected; don't spin
    samples += read;
    count -= read;
    if (out.size != kFeatures) continue;  // the window isn't full yet
    int8_t* row = rows_.data() + row_count_ * kFeatures;
    for (size_t i = 0; i < kFeatures; ++i)
      row[i] = quantize(out.values[i], config_.input_scale, config_.input_zero_point);
    if (++row_count_ < config_.stride) continue;
    row_count_ = 0;
    heard = infer_rows() || heard;
  }
  return heard;
}

bool WakeDetector::infer_rows() {
  uint8_t score = 0;
  if (!infer_(rows_.data(), rows_.size(), score)) return false;
  last_score_ = score;
  if (quiet_inferences_ > 0) {
    --quiet_inferences_;
    return false;
  }
  scores_[score_next_] = score;
  score_next_ = (score_next_ + 1) % scores_.size();
  score_count_ = std::min(score_count_ + 1, scores_.size());
  if (score_count_ < scores_.size()) return false;  // a full window first
  uint32_t sum = 0;
  for (uint8_t s : scores_) sum += s;
  const uint32_t mean = sum / scores_.size();
  peak_mean_ = static_cast<uint8_t>(std::max<uint32_t>(peak_mean_, mean));
  // The manifest's cutoff is a fraction of 1.0 and the score is out of 255.
  if (sum * 100 < static_cast<uint32_t>(cutoff_) * 255u * scores_.size()) return false;
  // Heard. Start the window afresh and let the rest of the phrase pass.
  std::fill(scores_.begin(), scores_.end(), 0);
  score_next_ = score_count_ = 0;
  const uint32_t per_inference_ms = kStepMs * config_.stride;
  quiet_inferences_ = (config_.refractory_ms + per_inference_ms - 1) / per_inference_ms;
  return true;
}

}  // namespace hg
