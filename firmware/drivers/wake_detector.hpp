// A streaming wake word detector for microWakeWord models (https://github.com/kahrendt/microWakeWord).
//
// 16 kHz mono PCM goes in. TensorFlow's audio micro frontend turns each 10 ms step of it into
// 40 log-mel features with the settings the models were trained with, scaled and quantized to the
// model's int8 input. Every `stride` feature rows (30 ms with the stock models) the model runs once
// and scores the phrase 0-255; the phrase is heard when the mean of the last `window` scores reaches
// the cutoff. Running the model is a callback, so the logic runs the same on the host, with a fake
// model or TensorFlow Lite Micro, as on the device.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

struct FrontendState;

namespace hg {

class WakeDetector {
 public:
  static constexpr size_t kFeatures = 40;       // log-mel channels per row
  static constexpr uint32_t kSampleRate = 16000;
  static constexpr uint32_t kStepMs = 10;        // the models' feature_step_size

  // Runs the model on `stride` rows of int8 features and returns its score, 0-255.
  using Infer = std::function<bool(const int8_t* features, size_t count, uint8_t& score)>;

  struct Config {
    float input_scale = 0.10196078f;  // the model's input quantization
    int input_zero_point = -128;
    uint8_t stride = 3;               // feature rows per inference (the input tensor's second dimension)
    uint8_t window = 5;               // sliding_window_size from the model's manifest
    uint8_t cutoff_percent = 97;      // probability_cutoff from the manifest, in percent
    uint32_t refractory_ms = 2000;    // after a detection, the phrase can't be heard again this soon
  };

  WakeDetector();
  ~WakeDetector();
  WakeDetector(const WakeDetector&) = delete;
  WakeDetector& operator=(const WakeDetector&) = delete;

  bool begin(const Config& config, Infer infer);
  void set_cutoff_percent(uint8_t percent);  // 0 restores the manifest's
  uint8_t cutoff_percent() const { return cutoff_; }

  // Feeds samples; true when the phrase was heard in them. Call reset() first after a pause in the
  // audio, so stale features and scores from before it can't add up to a detection.
  bool feed(const int16_t* samples, size_t count);
  void reset();

  // Diagnostics: the last score, and the highest window mean since reset() (0-255).
  uint8_t last_score() const { return last_score_; }
  uint8_t peak_mean() const { return peak_mean_; }

  // One frontend output row as the model's int8 input (public for tests).
  static int8_t quantize(uint16_t value, float scale, int zero_point);

 private:
  bool infer_rows();

  Config config_{};
  Infer infer_;
  FrontendState* frontend_ = nullptr;
  uint8_t cutoff_ = 97;
  std::vector<int8_t> rows_;   // stride rows waiting for the model
  size_t row_count_ = 0;
  std::vector<uint8_t> scores_;  // the last `window` scores, a ring
  size_t score_next_ = 0, score_count_ = 0;
  uint32_t quiet_inferences_ = 0;  // inferences left in the refractory period
  uint8_t last_score_ = 0, peak_mean_ = 0;
};

}  // namespace hg
