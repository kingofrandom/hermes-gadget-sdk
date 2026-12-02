# TensorFlow audio micro frontend, vendored

The wake word detector (`firmware/drivers/wake_detector.cpp`) turns audio into features with
TensorFlow's audio micro frontend, as microWakeWord does when it trains its models.

- `tensorflow/lite/experimental/microfrontend/lib/`: the frontend library from TensorFlow,
  Apache License 2.0, © The TensorFlow Authors.
- `kissfft/`: KISS FFT, BSD 3-Clause, © 2003-2010 Mark Borgerding. Compiled only through
  `kiss_fft_int16.cc`, which wraps it in a 16-bit fixed-point namespace.

Both are copied unmodified from the [pymicro-features 2.0.2](https://pypi.org/project/pymicro-features/2.0.2/)
source distribution, the frontend microWakeWord uses for training, so the device computes the same
features the models learned from. Only the files the frontend needs are kept: the `*_io`, test,
`frontend_main` and memmap generator files are left out. License texts: `LICENSES/Apache-2.0.txt`
and `LICENSES/kissfft-BSD-3-Clause.txt`.
