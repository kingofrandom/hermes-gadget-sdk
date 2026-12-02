# TensorFlow's audio micro frontend for the wake word, vendored in
# firmware/drivers/third_party/microfrontend (README there). A component of its own so its
# private KISS FFT never meets the copy esp-tflite-micro puts on the include path: both
# define the same macros and structs. Compiled only when CONFIG_HG_WAKE_WORD is on; the
# requirements stay unconditional, as ESP-IDF resolves them before the sdkconfig exists.
set(_hg_root "${CMAKE_CURRENT_LIST_DIR}/../../../drivers/third_party/microfrontend")
set(_hg_lib "${_hg_root}/tensorflow/lite/experimental/microfrontend/lib")
set(SRCS)
if(CONFIG_HG_WAKE_WORD)
    foreach(_hg_f fft fft_util filterbank filterbank_util frontend frontend_util kiss_fft_int16 log_lut log_scale
                  log_scale_util noise_reduction noise_reduction_util pcan_gain_control pcan_gain_control_util
                  window window_util)
        list(APPEND SRCS "${_hg_lib}/${_hg_f}.cc")
    endforeach()
endif()
idf_component_register(
    SRCS ${SRCS}
    INCLUDE_DIRS "${_hg_root}"
    PRIV_INCLUDE_DIRS "${_hg_root}/kissfft")
