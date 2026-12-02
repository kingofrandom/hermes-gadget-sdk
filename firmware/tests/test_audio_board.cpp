#include <cstring>

#include "board.hpp"
#include "check.hpp"

// Pins and expander bits as Waveshare's demo code and the board's schematic give them
// (docs/hardware.md#waveshare-esp32-s3-audio-board).
TEST("AUDIO-Board: codecs on the shared I2S and I2C buses, two microphones, no display") {
  const auto& b = hgp::board_config();
  CHECK(std::strcmp(b.name, "waveshare-esp32-s3-audio-board") == 0);
  CHECK(std::strcmp(hgp::board_tag(), "HGBOARD=waveshare-esp32-s3-audio-board") == 0);
  CHECK(!b.lcd.enabled && !b.amoled.enabled && !b.touch.enabled);
  CHECK_EQ(b.i2c.sda, 11);
  CHECK_EQ(b.i2c.scl, 10);
  CHECK(b.codec.enabled);
  CHECK_EQ(b.codec.mclk, 12);
  CHECK_EQ(b.codec.bclk, 13);
  CHECK_EQ(b.codec.ws, 14);
  CHECK_EQ(b.codec.din, 15);
  CHECK_EQ(b.codec.dout, 16);
  CHECK(b.codec.speaker == hgp::SpeakerCodec::Es8311);
  CHECK(b.codec.mic == hgp::MicCodec::Es7210);
  CHECK_EQ(b.codec.es7210_mics, 0x03);  // MIC3 is the speaker loopback
  // Loud enough for tap mode's voice detector after the wake word.
  CHECK(b.codec.mic_gain_db == 30.0f);
  CHECK(b.codec.vad_min_rms == 200.0f);
}

TEST("AUDIO-Board: the TCA9555 enables the amplifier and carries the three keys") {
  const auto& b = hgp::board_config();
  CHECK(b.expander_levels.enabled && b.expander_levels.pca9535);
  CHECK_EQ(b.expander_levels.addr, 0x20);
  CHECK_EQ(b.expander_levels.startup_high, uint16_t(1u << 8));
  CHECK_EQ(b.codec.pa, -1);
  CHECK_EQ(b.expander_buttons.talk, 10);
  CHECK_EQ(b.expander_buttons.down, 9);
  CHECK_EQ(b.expander_buttons.up, 11);
  CHECK_EQ(b.expander_buttons.cancel, -1);
  CHECK_EQ(b.buttons.cancel, 0);  // BOOT
  CHECK_EQ(b.buttons.talk, -1);
  // The key bits are inputs: never among the driven outputs.
  const uint16_t keys = (1u << 9) | (1u << 10) | (1u << 11);
  CHECK_EQ(keys & (b.expander_levels.low | b.expander_levels.reset | b.expander_levels.backlight |
                   b.expander_levels.startup_high | b.expander_levels.power_hold), 0);
}

TEST("AUDIO-Board: screenless, so tones and volume keys are on and the tailnet is off by default") {
  const auto& b = hgp::board_config();
  CHECK(b.audio_cues);
  CHECK(b.volume_keys);
  CHECK(!b.tailnet);
}
