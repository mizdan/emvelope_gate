cmake_minimum_required(VERSION 3.22)

# Link the MSVC runtime statically, so Windows users need no extra install.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(EnvelopeGate VERSION 0.1.0)

# Point at an existing JUCE checkout, or vendor one inside this directory.
# Example: cmake -B build -DJUCE_DIR=/home/you/JUCE
if (DEFINED JUCE_DIR)
    add_subdirectory(${JUCE_DIR} JUCE)
elseif (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    message(FATAL_ERROR "JUCE not found. Either place JUCE in ./JUCE or pass -DJUCE_DIR=/path/to/JUCE")
endif()

juce_add_plugin(EnvelopeGate
    COMPANY_NAME "Mizdan"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Mzdn
    PLUGIN_CODE Egat
    FORMATS VST3
    PRODUCT_NAME "EnvelopeGate"
    VST3_CATEGORIES Fx|Dynamics|Modulation
)

juce_generate_juce_header(EnvelopeGate)

target_sources(EnvelopeGate PRIVATE
    source/PluginProcessor.cpp
    source/PluginProcessor.h
    source/PluginEditor.cpp
    source/PluginEditor.h
    source/Presets.h
    source/GateEngine.h
    source/AttackDetector.h
)

target_compile_features(EnvelopeGate PRIVATE cxx_std_17)

target_link_libraries(EnvelopeGate PRIVATE
    juce::juce_audio_utils
)

target_compile_definitions(EnvelopeGate PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

# Headless functional test: runs the real processor and checks the gate
# against the Python reference.
#   cmake -B build -DGATE_BUILD_TESTS=ON && ./build/EnvelopeGateTest_artefacts/Release/EnvelopeGateTest
option(GATE_BUILD_TESTS "Build the headless processor test" OFF)

if (GATE_BUILD_TESTS)
    juce_add_console_app(EnvelopeGateTest PRODUCT_NAME "EnvelopeGateTest")

    juce_generate_juce_header(EnvelopeGateTest)

    target_sources(EnvelopeGateTest PRIVATE tests/process_test.cpp)

    target_compile_features(EnvelopeGateTest PRIVATE cxx_std_17)

    target_link_libraries(EnvelopeGateTest PRIVATE
        EnvelopeGate
        juce::juce_audio_utils
    )

    target_compile_definitions(EnvelopeGateTest PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        GATE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests"
    )

    # Renders the editor to a PNG so the interface can be reviewed without a DAW.
    juce_add_console_app(EnvelopeGateRender PRODUCT_NAME "EnvelopeGateRender")
    juce_generate_juce_header(EnvelopeGateRender)
    target_sources(EnvelopeGateRender PRIVATE tests/render_ui.cpp)
    target_compile_features(EnvelopeGateRender PRIVATE cxx_std_17)
    target_link_libraries(EnvelopeGateRender PRIVATE
        EnvelopeGate
        juce::juce_audio_utils
    )
    target_compile_definitions(EnvelopeGateRender PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        GATE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests"
    )
endif()
