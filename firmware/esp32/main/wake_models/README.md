# Wake word models

microWakeWord streaming models for the on-device wake word (`CONFIG_HG_WAKE_WORD`). Each model is a
pair: `<name>.tflite` and its manifest `<name>.json`. `CONFIG_HG_WAKE_WORD_MODEL` picks one by name;
the build reads the phrase, `probability_cutoff`, `sliding_window_size` and `tensor_arena_size` from
the manifest (`feature_step_size` must be 10).

- `okay_nabu`: "Okay Nabu", from the ESPHome micro_wake_word model collection
  ([esphome/micro-wake-word-models](https://github.com/esphome/micro-wake-word-models/tree/40ff33f57f8fc6ad71a75ef085abbf742495b225/models/v2),
  v2), Apache License 2.0, © 2024-2026 Open Home Foundation. Unmodified. See `NOTICE` here.

To add your own phrase, train it with microWakeWord's notebook
(https://github.com/kahrendt/microWakeWord), copy the `.tflite` and `.json` it produces here under
one name, and set `CONFIG_HG_WAKE_WORD_MODEL` to that name in the board's `sdkconfig.defaults`.
