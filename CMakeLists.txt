cmake_minimum_required(VERSION 3.22)

if(APPLE)
    # must come before project(); native arch only by default (set to "arm64;x86_64" for universal)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Minimum macOS")
endif()

project(sqrt_speak VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)   # M_PI on Windows
    add_compile_options(/utf-8 /bigobj)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # no VC++ redistributable needed
endif()
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(SQSP_BUILD_PLUGIN "Build the JUCE plugin (AU, VST3, Standalone)" ON)
option(SQSP_COPY_PLUGIN "Copy the built plugins into the system plug-in folders" ON)
option(SQSP_BUILD_TESTS "Build the offline engine test and demo renderer" ON)

# ---- DSP: plain C++17, no JUCE --------------------------------------------------
add_library(speak_dsp STATIC
    src/resampler.cpp
    src/lpc_analysis.cpp
    src/lpc_engine.cpp
    src/tms_chip.cpp)
target_include_directories(speak_dsp PUBLIC src)
set_target_properties(speak_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    target_compile_options(speak_dsp PRIVATE $<$<CONFIG:Release>:-O3>)
endif()

if(SQSP_BUILD_TESTS)
    add_executable(engine_test test/engine_test.cpp)
    target_link_libraries(engine_test PRIVATE speak_dsp)
    add_executable(render_demo test/render_demo.cpp)
    target_link_libraries(render_demo PRIVATE speak_dsp)
endif()

# ---- JUCE plugin -------------------------------------------------------------------
if(SQSP_BUILD_PLUGIN)
    # -DJUCE_DIR=/path/to/JUCE reuses a local checkout, otherwise JUCE 8.0.4 is downloaded once.
    if(JUCE_DIR)
        add_subdirectory(${JUCE_DIR} JUCE)
    else()
        include(FetchContent)
        FetchContent_Declare(JUCE
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.4
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(JUCE)
    endif()

    # An audio effect that also takes MIDI (notes set the pitch): AU type aumf, VST3 Fx.
    juce_add_plugin(SqrtSpeak
        PRODUCT_NAME "SQRT speak"
        COMPANY_NAME "stepoli"
        BUNDLE_ID com.stepoli.sqrtspeak
        PLUGIN_MANUFACTURER_CODE Stpl
        PLUGIN_CODE Sqsp
        FORMATS AU VST3 Standalone
        IS_SYNTH FALSE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        VST3_CATEGORIES Fx Vocals
        AU_MAIN_TYPE kAudioUnitType_MusicEffect
        COPY_PLUGIN_AFTER_BUILD ${SQSP_COPY_PLUGIN})

    juce_add_binary_data(SqrtSpeakData SOURCES resources/ChicagoFLF.ttf)

    set(SQSP_PLUGIN_SOURCES
        plugin/PluginProcessor.cpp
        plugin/PluginEditor.cpp
        plugin/RetroWidgets.cpp)
    target_sources(SqrtSpeak PRIVATE ${SQSP_PLUGIN_SOURCES})

    target_compile_definitions(SqrtSpeak PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_DISPLAY_SPLASH_SCREEN=0)

    target_link_libraries(SqrtSpeak
        PRIVATE
            speak_dsp
            SqrtSpeakData
            juce::juce_audio_utils
            juce::juce_audio_processors
            juce::juce_gui_basics
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags)

    # developer check: instantiates the processor headless, renders every program, state, editor PNG
    option(SQSP_BUILD_PLUGIN_CHECK "Build the headless plugin check" OFF)
    if(SQSP_BUILD_PLUGIN_CHECK)
        juce_add_console_app(PluginCheck PRODUCT_NAME "plugin_check")
        target_sources(PluginCheck PRIVATE test/plugin_check.cpp ${SQSP_PLUGIN_SOURCES})
        target_compile_definitions(PluginCheck PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1
            JucePlugin_Name="SQRT speak" JucePlugin_IsSynth=0 JucePlugin_WantsMidiInput=1
            JucePlugin_ProducesMidiOutput=0 JucePlugin_IsMidiEffect=0)
        target_link_libraries(PluginCheck PRIVATE speak_dsp SqrtSpeakData juce::juce_audio_utils
            juce::juce_audio_processors juce::juce_gui_basics juce::juce_recommended_config_flags)
    endif()
endif()
