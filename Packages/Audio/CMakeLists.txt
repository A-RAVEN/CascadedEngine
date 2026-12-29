cmake_minimum_required(VERSION 3.22)
project(CascadedAudio LANGUAGES C CXX)
include(FetchContent)

FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG 0.11.21
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(miniaudio)

set(CA_AUDIO_MINIAUDIO_DEFINES
    MA_NO_ENGINE
    MA_NO_NODE_GRAPH
    MA_NO_GENERATION
    MA_NO_ENCODING
    NOMINMAX
)

add_library(CascadedAudioNative SHARED
    native/MiniaudioImpl.cpp
    native/AudioMixer.cpp
)
target_compile_features(CascadedAudioNative PRIVATE cxx_std_20)
target_include_directories(CascadedAudioNative PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/native
    ${miniaudio_SOURCE_DIR}
    ${miniaudio_SOURCE_DIR}/extras
)
target_compile_definitions(CascadedAudioNative PRIVATE
    ${CA_AUDIO_MINIAUDIO_DEFINES}
    CA_AUDIO_EXPORTS
)
if(WIN32)
    target_link_libraries(CascadedAudioNative PRIVATE ole32)
endif()

option(CA_AUDIO_TESTS "Build standalone offline AudioMixerTests" OFF)
if(CA_AUDIO_TESTS)
    add_executable(AudioMixerTests
        ../../Test/Audio/AudioMixerTests.cpp
        native/MiniaudioImpl.cpp
        native/AudioMixer.cpp
    )
    target_compile_features(AudioMixerTests PRIVATE cxx_std_20)
    target_include_directories(AudioMixerTests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/native
        ${miniaudio_SOURCE_DIR}
        ${miniaudio_SOURCE_DIR}/extras
    )
    target_compile_definitions(AudioMixerTests PRIVATE
        ${CA_AUDIO_MINIAUDIO_DEFINES}
        CA_AUDIO_STATIC
    )
    if(WIN32)
        target_link_libraries(AudioMixerTests PRIVATE ole32)
    endif()
endif()
