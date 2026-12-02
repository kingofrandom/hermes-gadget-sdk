// The on-device wake word: a microWakeWord model (main/wake_models/, chosen by
// CONFIG_HG_WAKE_WORD_MODEL) run with TensorFlow Lite Micro on the microphone's tap.
//
// The mic task hands each 24 kHz chunk to the tap, which resamples it to 16 kHz into a stream
// buffer. The hg-wake task turns that into features, runs the model every 30 ms and, when the
// phrase is heard, stops listening and posts EventType::WakeWord to the app task. The app turns
// listening on and off (hg::App::wake_tick), so the detector never hears the gadget's own voice.
#include "port.hpp"  // first: pulls in FreeRTOS.h ahead of task.h/queue.h

#if CONFIG_HG_WAKE_WORD

#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/stream_buffer.h"
#include "resample_24k_16k.hpp"
#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"
#include "tensorflow/lite/micro/schema/schema_generated.h"
#include "wake_detector.hpp"
#include "wake_model_config.h"  // generated: HG_WAKE_PHRASE, _CUTOFF, _WINDOW, _ARENA

// The model, embedded by CMakeLists.txt as wake_model.tflite whatever its source name.
extern const uint8_t kWakeModelStart[] asm("_binary_wake_model_tflite_start");
extern const uint8_t kWakeModelEnd[] asm("_binary_wake_model_tflite_end");

namespace hgp {
namespace {

const char* TAG = "hg.wake";

// 0.5 s of 16 kHz audio between the mic task and the detector: room for a slow inference.
constexpr size_t kStreamBytes = 16000;
constexpr size_t kReadSamples = 160;  // one 10 ms feature step
// The stock models need about 23-26 KB (tensor_arena_size in the manifest); the resource
// variables that hold the model's streaming state come from the same arena.
constexpr size_t kArenaMargin = 12 * 1024;
constexpr int kMaxVariables = 20;

}  // namespace

struct EspWakeWord::Impl {
  CodecMic* mic = nullptr;
  uint8_t* model_copy = nullptr;
  uint8_t* arena = nullptr;
  tflite::MicroMutableOpResolver<22> resolver;
  tflite::MicroAllocator* allocator = nullptr;
  tflite::MicroResourceVariables* variables = nullptr;
  tflite::MicroInterpreter* interpreter = nullptr;
  TfLiteTensor* input = nullptr;
  TfLiteTensor* output = nullptr;
  hg::WakeDetector detector;
  hg::Resample24kTo16k resampler;
  std::vector<int16_t> resampled;  // the mic task's scratch
  StreamBufferHandle_t stream = nullptr;
  TaskHandle_t task = nullptr;
  std::atomic<bool> listening{false};
  std::atomic<bool> restart{false};  // stale audio and state to clear before listening again
  std::atomic<uint32_t> dropped{0};  // bytes the detector fell behind on
  std::atomic<uint8_t> cutoff{0};
  std::atomic<bool> cutoff_changed{false};

  bool add_ops() {
    // Every operation the stock models use, and those microWakeWord's other model shapes add.
    return resolver.AddAssignVariable() == kTfLiteOk && resolver.AddCallOnce() == kTfLiteOk &&
           resolver.AddConcatenation() == kTfLiteOk && resolver.AddConv2D() == kTfLiteOk &&
           resolver.AddDepthwiseConv2D() == kTfLiteOk && resolver.AddFullyConnected() == kTfLiteOk &&
           resolver.AddLogistic() == kTfLiteOk && resolver.AddQuantize() == kTfLiteOk &&
           resolver.AddReadVariable() == kTfLiteOk && resolver.AddReshape() == kTfLiteOk &&
           resolver.AddSplitV() == kTfLiteOk && resolver.AddStridedSlice() == kTfLiteOk &&
           resolver.AddVarHandle() == kTfLiteOk && resolver.AddAveragePool2D() == kTfLiteOk &&
           resolver.AddMaxPool2D() == kTfLiteOk && resolver.AddPad() == kTfLiteOk &&
           resolver.AddPack() == kTfLiteOk && resolver.AddMul() == kTfLiteOk && resolver.AddAdd() == kTfLiteOk &&
           resolver.AddMean() == kTfLiteOk && resolver.AddDequantize() == kTfLiteOk &&
           resolver.AddSplit() == kTfLiteOk;
  }

  // On the mic task: 24 kHz in, 16 kHz into the stream. Never blocks.
  void tap(const int16_t* chunk, size_t count) {
    resampled.clear();
    resampler.process(chunk, count, resampled);
    const size_t bytes = resampled.size() * sizeof(int16_t);
    const size_t sent = xStreamBufferSend(stream, resampled.data(), bytes, 0);
    if (sent < bytes) dropped += static_cast<uint32_t>(bytes - sent);
  }

  static void run(void* arg) {
    auto* self = static_cast<Impl*>(arg);
    int16_t samples[kReadSamples];
    for (;;) {
      if (!self->listening.load()) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        continue;
      }
      if (self->cutoff_changed.exchange(false)) self->detector.set_cutoff_percent(self->cutoff.load());
      if (self->restart.exchange(false)) {
        xStreamBufferReset(self->stream);  // this task is its only reader and isn't blocked on it
        self->detector.reset();
        self->variables->ResetAll();
        const uint32_t dropped = self->dropped.exchange(0);
        if (dropped) ESP_LOGW(TAG, "fell behind the microphone by %u ms", static_cast<unsigned>(dropped / 32));
      }
      const size_t got = xStreamBufferReceive(self->stream, samples, sizeof(samples), pdMS_TO_TICKS(100));
      if (got == 0 || !self->listening.load()) continue;
      if (!self->detector.feed(samples, got / sizeof(int16_t))) continue;
      // Heard: let go of the microphone and tell the app. It decides whether to record.
      self->listening = false;
      self->mic->set_tap_on(false);
      ESP_LOGI(TAG, "wake word heard");
      events::post(EventType::WakeWord);
    }
  }
};

bool EspWakeWord::begin(CodecMic& mic) {
  if (impl_) return true;
  auto* m = new (std::nothrow) Impl;
  if (!m) return false;
  m->mic = &mic;
  // The flatbuffer wants an aligned copy; the embedded file's alignment isn't guaranteed.
  const size_t model_size = static_cast<size_t>(kWakeModelEnd - kWakeModelStart);
  m->model_copy = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, model_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  const size_t arena_size = static_cast<size_t>(HG_WAKE_ARENA) + kArenaMargin;
  // Internal RAM first: the model reads its arena on every inference.
  m->arena = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, arena_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!m->arena) m->arena = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, arena_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  m->stream = xStreamBufferCreate(kStreamBytes, kReadSamples * sizeof(int16_t));
  if (!m->model_copy || !m->arena || !m->stream) {
    ESP_LOGE(TAG, "no memory for the wake word");
    return false;  // leaks the parts: a boot-time failure, and the board runs on without it
  }
  std::memcpy(m->model_copy, kWakeModelStart, model_size);
  const tflite::Model* model = tflite::GetModel(m->model_copy);
  if (model->version() != TFLITE_SCHEMA_VERSION || !m->add_ops()) {
    ESP_LOGE(TAG, "the wake word model can't run here (schema %u)", static_cast<unsigned>(model->version()));
    return false;
  }
  m->allocator = tflite::MicroAllocator::Create(m->arena, arena_size);
  m->variables = m->allocator ? tflite::MicroResourceVariables::Create(m->allocator, kMaxVariables) : nullptr;
  if (!m->variables) return false;
  m->interpreter = new (std::nothrow) tflite::MicroInterpreter(model, m->resolver, m->allocator, m->variables);
  if (!m->interpreter || m->interpreter->AllocateTensors() != kTfLiteOk) {
    ESP_LOGE(TAG, "the wake word model doesn't fit its %u byte arena", static_cast<unsigned>(arena_size));
    return false;
  }
  m->input = m->interpreter->input(0);
  m->output = m->interpreter->output(0);
  if (m->input->type != kTfLiteInt8 || m->output->type != kTfLiteUInt8 || m->input->dims->size != 3 ||
      m->input->dims->data[2] != static_cast<int>(hg::WakeDetector::kFeatures)) {
    ESP_LOGE(TAG, "not a microWakeWord streaming model");
    return false;
  }
  hg::WakeDetector::Config c;
  c.input_scale = m->input->params.scale;
  c.input_zero_point = m->input->params.zero_point;
  c.stride = static_cast<uint8_t>(m->input->dims->data[1]);
  c.window = HG_WAKE_WINDOW;
  c.cutoff_percent = HG_WAKE_CUTOFF;
  Impl* self = m;
  const bool ok = m->detector.begin(c, [self](const int8_t* features, size_t count, uint8_t& score) {
    std::memcpy(self->input->data.int8, features, count);
    if (self->interpreter->Invoke() != kTfLiteOk) return false;
    score = self->output->data.uint8[0];
    return true;
  });
  if (!ok) return false;
  m->resampled.reserve(512);
  mic.set_tap([self](const int16_t* chunk, size_t count) { self->tap(chunk, count); });
  if (xTaskCreate(&Impl::run, "hg-wake", 6144, m, 5, &m->task) != pdPASS) {
    mic.set_tap(nullptr);
    return false;
  }
  impl_ = m;
  ESP_LOGI(TAG, "\"%s\" ready: model %u bytes, arena %u of %u bytes, %d feature rows per inference",
           HG_WAKE_PHRASE, static_cast<unsigned>(model_size), static_cast<unsigned>(m->interpreter->arena_used_bytes()),
           static_cast<unsigned>(arena_size), c.stride);
  return true;
}

void EspWakeWord::set_listening(bool on) {
  if (!impl_ || impl_->listening.load() == on) return;
  if (on) {
    impl_->restart = true;
    impl_->listening = true;
    impl_->mic->set_tap_on(true);
    xTaskNotifyGive(impl_->task);
  } else {
    impl_->listening = false;
    impl_->mic->set_tap_on(false);
  }
}

std::string EspWakeWord::phrase() const { return HG_WAKE_PHRASE; }

void EspWakeWord::set_cutoff(uint8_t percent) {
  if (!impl_) return;
  impl_->cutoff = percent;
  impl_->cutoff_changed = true;  // applied on the detector's own task
}

uint8_t EspWakeWord::cutoff() const {
  if (!impl_) return 0;
  const uint8_t c = impl_->cutoff.load();
  return c >= 50 && c <= 99 ? c : static_cast<uint8_t>(HG_WAKE_CUTOFF);
}

}  // namespace hgp

#else  // !CONFIG_HG_WAKE_WORD

namespace hgp {
struct EspWakeWord::Impl {};
bool EspWakeWord::begin(CodecMic&) { return false; }
void EspWakeWord::set_listening(bool) {}
std::string EspWakeWord::phrase() const { return {}; }
void EspWakeWord::set_cutoff(uint8_t) {}
uint8_t EspWakeWord::cutoff() const { return 0; }
}  // namespace hgp

#endif  // CONFIG_HG_WAKE_WORD
