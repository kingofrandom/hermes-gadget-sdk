// The on-device wake word (Hal::wake): when the detector may listen, what its phrase starts,
// and the `wake_word` / `wake_cutoff` settings and the `wake_word.set` action that change it.
#include "hg/app.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>

namespace hg {
namespace {

// After the gadget's own sound stops (a reply, a cue, the alarm), the room still echoes it for a
// moment, and the tail of a reply that names the phrase would wake it again.
constexpr uint32_t kWakeQuietMs = 800;
constexpr int kMinCutoff = 50, kMaxCutoff = 99;

bool valid_cutoff(const std::string& v) {
  if (v.empty() || v.size() > 2 || v.find_first_not_of("0123456789") != std::string::npos) return false;
  const int n = std::atoi(v.c_str());
  return n == 0 || (n >= kMinCutoff && n <= kMaxCutoff);
}

}  // namespace

bool App::wake_wanted() const {
  if (!hal_.wake || !wake_enabled_) return false;
  if (!can_talk() || mode_ != Mode::Idle) return false;
  if (in_stream_ >= 0 || speaking() || alarm_ || face_down_ || camera_open_) return false;
  if (settings_open() || prompt_showing()) return false;
  if (hal_.speaker && hal_.speaker->busy()) return false;
  return static_cast<int32_t>(now() - wake_quiet_until_) >= 0;
}

void App::wake_tick() {
  if (!hal_.wake) return;
  const bool quiet = !(hal_.speaker && hal_.speaker->busy()) && !speaking() && in_stream_ < 0;
  if (quiet && !wake_was_quiet_) wake_quiet_until_ = now() + kWakeQuietMs;
  wake_was_quiet_ = quiet;
  const bool want = wake_wanted();
  if (want == wake_listening_) return;
  wake_listening_ = want;
  hal_.wake->set_listening(want);
}

void App::on_wake_word() {
  if (!hal_.wake) return;
  if (!wake_listening_ || !wake_wanted()) {
    log(LogLevel::Info, "wake word heard while the gadget couldn't listen; ignored");
    // The detector stops itself after a detection: the next tick starts it again if it may listen.
    wake_listening_ = false;
    return;
  }
  log(LogLevel::Info, "wake word: listening");
  // The microphone goes to the recording: the detector stops first.
  wake_listening_ = false;
  hal_.wake->set_listening(false);
  wake_display();
  start_listening(true);  // hands-free: the recording ends when the speaker stops talking
  update_model();
}

void App::wake_actions() {
  if (!hal_.wake) return;
  Action a;
  a.name = "wake_word.set";
  a.description =
      "Turn the gadget's wake word on or off, or change how easily it wakes. cutoff is 50-99: lower "
      "wakes more easily but also wakes by mistake more often; 0 restores the model's default. With "
      "no arguments it reports the current settings.";
  json::Value props = json::Value::object();
  json::Value enabled = json::Value::object();
  enabled.set("type", "boolean").set("description", "Listen for the wake word");
  json::Value cutoff = json::Value::object();
  cutoff.set("type", "integer").set("minimum", 0).set("maximum", kMaxCutoff).set(
      "description", "Detection threshold in percent (50-99), or 0 for the default");
  props.set("enabled", enabled).set("cutoff", cutoff);
  a.params = json::Value::object();
  a.params.set("type", "object").set("properties", props);
  a.handler = [this](const json::Value& args, json::Value& result, std::string& error) {
    if (args.is_object()) {
      if (args["enabled"].is_bool() && hal_.storage &&
          !hal_.storage->set("wake_word", args["enabled"].as_bool() ? "on" : "off")) {
        error = "could not save wake_word";
        return false;
      }
      if (args["cutoff"].is_number()) {
        const std::string v = std::to_string(args["cutoff"].as_int());
        if (!valid_cutoff(v)) {
          error = "cutoff must be 0 or 50-99";
          return false;
        }
        if (hal_.storage && !hal_.storage->set("wake_cutoff", v)) {
          error = "could not save wake_cutoff";
          return false;
        }
      }
      load_settings();
    }
    result.set("phrase", hal_.wake->phrase())
        .set("enabled", wake_enabled_)
        .set("cutoff", static_cast<int>(hal_.wake->cutoff()))
        .set("listening", wake_listening_);
    return true;
  };
  add_action(std::move(a));
}

}  // namespace hg
