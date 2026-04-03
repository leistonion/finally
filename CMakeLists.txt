cmake_minimum_required(VERSION 3.22)

project(CleanVoice VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(CLEANVOICE_ENABLE_ONNX_RUNTIME "Enable ONNX Runtime dereverb inference" OFF)

include(FetchContent)

# Pinning to the latest JUCE release at time of writing.
FetchContent_Declare(
  JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 8.0.12
)

FetchContent_MakeAvailable(JUCE)

add_library(rnnoise STATIC
  third_party/rnnoise/src/denoise.c
  third_party/rnnoise/src/rnn.c
  third_party/rnnoise/src/pitch.c
  third_party/rnnoise/src/kiss_fft.c
  third_party/rnnoise/src/celt_lpc.c
  third_party/rnnoise/src/nnet.c
  third_party/rnnoise/src/nnet_default.c
  third_party/rnnoise/src/parse_lpcnet_weights.c
  third_party/rnnoise/src/rnnoise_tables.c
)

target_include_directories(rnnoise
  PUBLIC
    third_party/rnnoise/include
  PRIVATE
    third_party/rnnoise/src
)

if(UNIX AND NOT APPLE)
  target_link_libraries(rnnoise PRIVATE m)
endif()

juce_add_plugin(CleanVoice
  COMPANY_NAME "CleanVoice"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  COPY_PLUGIN_AFTER_BUILD TRUE
  PLUGIN_MANUFACTURER_CODE ClVc
  PLUGIN_CODE ClV3
  FORMATS VST3
  PRODUCT_NAME "CleanVoice"
)

target_sources(CleanVoice
  PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginProcessor.h
    Source/PluginEditor.cpp
    Source/PluginEditor.h
)

target_compile_definitions(CleanVoice
  PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    CLEANVOICE_USE_ONNX_RUNTIME=$<BOOL:${CLEANVOICE_ENABLE_ONNX_RUNTIME}>
)

if(CLEANVOICE_ENABLE_ONNX_RUNTIME)
  set(ONNX_RUNTIME_DIR "" CACHE PATH "Path to ONNX Runtime installation")

  if(NOT ONNX_RUNTIME_DIR)
    message(FATAL_ERROR "CLEANVOICE_ENABLE_ONNX_RUNTIME is ON but ONNX_RUNTIME_DIR is not set.")
  endif()

  target_include_directories(CleanVoice PRIVATE ${ONNX_RUNTIME_DIR}/include)

  if(WIN32)
    set(ONNX_RUNTIME_LIB "${ONNX_RUNTIME_DIR}/lib/onnxruntime.lib")
    set(ONNX_RUNTIME_DLL "${ONNX_RUNTIME_DIR}/bin/onnxruntime.dll")
    if(NOT EXISTS ${ONNX_RUNTIME_LIB})
      message(FATAL_ERROR "ONNX Runtime import library missing: ${ONNX_RUNTIME_LIB}")
    endif()
    if(NOT EXISTS ${ONNX_RUNTIME_DLL})
      message(FATAL_ERROR "ONNX Runtime DLL missing: ${ONNX_RUNTIME_DLL}")
    endif()

    target_link_libraries(CleanVoice PRIVATE ${ONNX_RUNTIME_LIB})
    add_custom_command(TARGET CleanVoice POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${ONNX_RUNTIME_DLL}
      $<TARGET_FILE_DIR:CleanVoice>
    )
  else()
    set(ONNX_RUNTIME_SO "${ONNX_RUNTIME_DIR}/lib/libonnxruntime.so")
    if(NOT EXISTS ${ONNX_RUNTIME_SO})
      message(FATAL_ERROR "ONNX Runtime shared object missing: ${ONNX_RUNTIME_SO}")
    endif()
    target_link_libraries(CleanVoice PRIVATE ${ONNX_RUNTIME_SO})
  endif()
endif()

target_link_libraries(CleanVoice
  PRIVATE
    juce::juce_audio_utils
    rnnoise
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)
