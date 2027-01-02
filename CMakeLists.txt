cmake_minimum_required(VERSION 3.22)
project(ChopStation VERSION 0.3.4 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/JUCE/CMakeLists.txt")
    add_subdirectory(dependencies/JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.12 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

set(plugin_formats VST3 Standalone)
if(APPLE)
    list(APPEND plugin_formats AU)
endif()

juce_add_plugin(ChopStation
    COMPANY_NAME "Chop Station"
    BUNDLE_ID com.chopstation.instrument
    PLUGIN_MANUFACTURER_CODE ChSt
    PLUGIN_CODE Ch01
    FORMATS ${plugin_formats}
    PRODUCT_NAME "Chop Station"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/chop-station-icon.png"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    VST3_CATEGORIES Instrument Sampler
    COPY_PLUGIN_AFTER_BUILD FALSE)

juce_generate_juce_header(ChopStation)
juce_add_binary_data(ChopStationFonts HEADER_NAME StudioFonts.h NAMESPACE StudioFonts SOURCES
    assets/fonts/inter_regular.ttf
    assets/fonts/inter_semibold.ttf
    assets/fonts/jetbrains_mono.ttf)
target_sources(ChopStation PRIVATE Source/Processor.cpp Source/Editor.cpp Source/StudioTheme.cpp Source/SliceAnalysis.cpp Source/StemSeparation.cpp Source/Mp3Import.cpp)
target_compile_definitions(ChopStation PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_MP3AUDIOFORMAT=1 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(ChopStation PRIVATE juce::juce_audio_utils juce::juce_dsp ChopStationFonts PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

foreach(format ${plugin_formats})
    add_custom_command(TARGET ChopStation_${format} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Inter-LICENSE.txt" "$<TARGET_FILE_DIR:ChopStation_${format}>/Inter-LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/JetBrainsMono-OFL.txt" "$<TARGET_FILE_DIR:ChopStation_${format}>/JetBrainsMono-OFL.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minimp3/LICENSE" "$<TARGET_FILE_DIR:ChopStation_${format}>/MINIMP3-LICENSE.txt")
endforeach()

set(CHOP_ONNX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/onnxruntime-win-x64-1.23.2" CACHE PATH "Native ONNX Runtime distribution")
set(CHOP_STEM_MODEL "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/models/htdemucs.onnx" CACHE FILEPATH "Local HTDemucs ONNX model")
if(EXISTS "${CHOP_ONNX_ROOT}/include/onnxruntime_cxx_api.h")
    target_include_directories(ChopStation PRIVATE "${CHOP_ONNX_ROOT}/include")
    target_compile_definitions(ChopStation PRIVATE CHOP_HAS_ONNX=1)
    if(WIN32 AND EXISTS "${CHOP_ONNX_ROOT}/lib/onnxruntime.dll")
        set(chop_runtime "${CHOP_ONNX_ROOT}/lib/onnxruntime.dll")
    elseif(APPLE AND EXISTS "${CHOP_ONNX_ROOT}/lib/libonnxruntime.dylib")
        set(chop_runtime "${CHOP_ONNX_ROOT}/lib/libonnxruntime.dylib")
    endif()
    if(chop_runtime AND EXISTS "${CHOP_STEM_MODEL}")
        foreach(format ${plugin_formats})
            add_custom_command(TARGET ChopStation_${format} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${chop_runtime}" "$<TARGET_FILE_DIR:ChopStation_${format}>"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CHOP_STEM_MODEL}" "$<TARGET_FILE_DIR:ChopStation_${format}>/htdemucs.onnx"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CHOP_ONNX_ROOT}/LICENSE" "$<TARGET_FILE_DIR:ChopStation_${format}>/ONNXRuntime-LICENSE.txt"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CHOP_ONNX_ROOT}/ThirdPartyNotices.txt" "$<TARGET_FILE_DIR:ChopStation_${format}>/ONNXRuntime-ThirdPartyNotices.txt"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/DEMUCS-LICENSE.txt" "$<TARGET_FILE_DIR:ChopStation_${format}>/DEMUCS-LICENSE.txt"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/MODEL-NOTICE.md" "$<TARGET_FILE_DIR:ChopStation_${format}>/MODEL-NOTICE.md")
        endforeach()
    endif()
else()
    target_compile_definitions(ChopStation PRIVATE CHOP_HAS_ONNX=0)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(ChopStationSmoke Tests/Smoke.cpp)
    target_include_directories(ChopStationSmoke PRIVATE Source $<TARGET_PROPERTY:ChopStation,INCLUDE_DIRECTORIES>)
    target_compile_definitions(ChopStationSmoke PRIVATE $<TARGET_PROPERTY:ChopStation,COMPILE_DEFINITIONS>)
    target_link_libraries(ChopStationSmoke PRIVATE ChopStation)
    add_test(NAME ChopStationSmoke COMMAND ChopStationSmoke)
    add_test(NAME ChopStationRegressionMatrix COMMAND ChopStationSmoke --matrix)
    set_tests_properties(ChopStationSmoke ChopStationRegressionMatrix PROPERTIES LABELS "fast")
endif()
