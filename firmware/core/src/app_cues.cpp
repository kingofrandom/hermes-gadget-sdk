// Audio cues for a board with no display (DeviceProfile::audio_cues) and volume keys
// (DeviceProfile::volume_keys). Someone who can't see the gadget hears what the
// screen would show: the microphone opening, the recording going, a press too short
// to send, and Hermes out of reach.
#include "hg/app.hpp"

#include <algorithm>
#include <string>

namespace hg {
namespace {

// Rising blip: the microphone is open, speak now.
constexpr Tone kListenTones[] = {{880, 60, 10, 7000}, {1320, 80, 0, 7000}};
// One lower blip: the recording went to Hermes.
constexpr Tone kSentTones[] = {{660, 70, 0, 6000}};
// A low note: the press was too short to send, nothing went.
constexpr Tone kTooShortTones[] = {{330, 160, 0, 7000}};
// Falling "uh-oh", C5 then G4: Hermes can't be reached. Lower than the low battery
// beeps (880/660 Hz) so the two can't be mistaken for each other.
constexpr Tone kOfflineTones[] = {{523, 280, 60, 8000}, {392, 450, 0, 8000}};
// The offline cue played at an outage's start: twice, so it reads as a message.
constexpr Tone kOfflineLongTones[] = {{523, 280, 60, 8000}, {392, 450, 500, 8000},
                                      {523, 280, 60, 8000}, {392, 450, 0, 8000}};
// Rising chime, G4 C5 E5: Hermes is back.
constexpr Tone kOnlineTones[] = {{392, 120, 30, 7000}, {523, 120, 30, 7000}, {659, 200, 0, 7000}};
// A tick at the new volume.
constexpr Tone kVolumeTones[] = {{1000, 50, 0, 7000}};

// Offline that long before the first cue: a Wi-Fi hiccup or a gateway restart says nothing.
constexpr uint32_t kOfflineFirstCueMs = 3u * 60u * 1000u;
constexpr uint32_t kOfflineRepeatMs = 60u * 60u * 1000u;
// Local hours with no offline cue: from 21:00 until 08:00.
constexpr uint8_t kQuietFromHour = 21, kQuietUntilHour = 8;
constexpr int kVolumeStep = 10;
constexpr int kVolumeFloor = 10;  // the keys never silence the speaker entirely

template <size_t N>
constexpr size_t count(const Tone (&)[N]) { return N; }

}  // namespace

void App::cue(Cue c) {
  if (!hal_.speaker) return;
  if (c != Cue::Volume && !profile_.audio_cues) return;
  // Never over Hermes speaking, a stream arriving, or the timer alarm.
  if (in_stream_ >= 0 || speaking() || alarm_ || hal_.speaker->busy()) return;
  const Tone* tones = nullptr;
  size_t n = 0;
  switch (c) {
    case Cue::Listen: tones = kListenTones; n = count(kListenTones); break;
    case Cue::Sent: tones = kSentTones; n = count(kSentTones); break;
    case Cue::TooShort: tones = kTooShortTones; n = count(kTooShortTones); break;
    case Cue::NotConnected: tones = kOfflineTones; n = count(kOfflineTones); break;
    case Cue::Offline: tones = kOfflineLongTones; n = count(kOfflineLongTones); break;
    case Cue::Online: tones = kOnlineTones; n = count(kOnlineTones); break;
    case Cue::Volume: tones = kVolumeTones; n = count(kVolumeTones); break;
  }
  const auto pcm = synth_tones(tones, n, profile_.speaker_rate, kToneLeadMs);
  if (pcm.empty() || !hal_.speaker->begin(profile_.speaker_rate)) return;
  hal_.speaker->write(pcm.data(), pcm.size());
  hal_.speaker->end();
}

bool App::quiet_hours() const {
  WallTime w;
  if (!hal_.system || !hal_.system->wall_time(w)) return false;
  return w.hour >= kQuietFromHour || w.hour < kQuietUntilHour;
}

// Called from tick(). An outage is any time the gadget can't talk to Hermes: no Wi-Fi,
// Hermes unreachable, or not yet approved.
void App::cues_tick() {
  if (!profile_.audio_cues) return;
  const uint32_t t = now();
  if (can_talk()) {
    if (offline_cued_ && !quiet_hours()) cue(Cue::Online);
    offline_tracking_ = offline_cued_ = false;
    return;
  }
  if (!offline_tracking_) {
    offline_tracking_ = true;
    offline_next_cue_ = t + kOfflineFirstCueMs;
    return;
  }
  if (static_cast<int32_t>(t - offline_next_cue_) < 0) return;
  // Without a wall clock the hour is unknown: say it once, never on a repeat that might
  // land in the night.
  WallTime w;
  const bool clock = hal_.system && hal_.system->wall_time(w);
  offline_next_cue_ = t + kOfflineRepeatMs;
  if (quiet_hours() || (!clock && offline_cued_)) return;
  log(LogLevel::Info, "audio cue: Hermes unreachable");
  cue(Cue::Offline);
  offline_cued_ = true;
}

void App::step_volume(int dir) {
  const int next = std::max(kVolumeFloor, std::min(100, static_cast<int>(volume_) + dir * kVolumeStep));
  volume_ = static_cast<uint8_t>(next);
  if (hal_.speaker) hal_.speaker->set_volume(volume_);
  if (hal_.storage && !hal_.storage->set("volume", std::to_string(next))) log(LogLevel::Warn, "could not save volume");
  cue(Cue::Volume);
}

}  // namespace hg
