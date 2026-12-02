// Active-low push buttons, polled from the app task with a short debounce. A button
// is a GPIO or an input bit of the board's 16-bit levels expander (a PCA9535 or
// TCA9555, read once per poll for all of its buttons).
#include "port.hpp"  // first: pulls in FreeRTOS.h ahead of task.h/queue.h

#include "driver/gpio.h"

namespace hgp {
namespace {
constexpr uint8_t kDebounceTicks = 3;  // 3 polls at ~10 ms
}

void Buttons::begin(const ButtonConfig& cfg, const ExpanderButtonConfig& expander) {
  const int gpios[4] = {cfg.talk, cfg.cancel, cfg.up, cfg.down};
  const int8_t bits[4] = {expander.talk, expander.cancel, expander.up, expander.down};
  const hg::Button ids[4] = {hg::Button::Talk, hg::Button::Cancel, hg::Button::Up, hg::Button::Down};
  for (int i = 0; i < 4; ++i) {
    buttons_[i].gpio = gpios[i];
    buttons_[i].id = ids[i];
    expander_[i].id = ids[i];
    expander_[i].expander_bit = bits[i] >= 0 && bits[i] < 16 ? bits[i] : -1;
    if (expander_[i].expander_bit >= 0) any_expander_ = true;
    if (gpios[i] < 0) continue;
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << gpios[i];
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&io);
  }
}

void Buttons::debounce(Button& b, bool down, hg::App& app) {
  if (down == b.pressed) {
    b.stable = 0;
    return;
  }
  if (++b.stable >= kDebounceTicks) {
    b.pressed = down;
    b.stable = 0;
    app.on_button(b.id, down);
  }
}

void Buttons::poll(hg::App& app) {
  for (auto& b : buttons_) {
    if (b.gpio < 0) continue;
    debounce(b, gpio_get_level(static_cast<gpio_num_t>(b.gpio)) == 0, app);
  }
  if (!any_expander_) return;
  uint16_t inputs = 0;
  // A failed read changes nothing: a held key stays held rather than releasing mid-recording.
  if (!expander_read_inputs(inputs)) return;
  for (auto& b : expander_) {
    if (b.expander_bit < 0) continue;
    debounce(b, (inputs & (1u << b.expander_bit)) == 0, app);
  }
}

}  // namespace hgp
