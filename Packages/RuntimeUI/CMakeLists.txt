cmake_minimum_required(VERSION 3.22)
project(CascadedRuntimeUI LANGUAGES C CXX)
include(FetchContent)

# Keep all fetched dependencies static so CascadedRuntimeUiNative.dll is a single self-contained DLL.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# 1. FreeType (FTL/MIT-compatible) for high-quality glyph & CJK rasterization.
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(FT_ENABLE_ERROR_STRINGS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG VER-2-13-3
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(freetype)

if(NOT TARGET Freetype::Freetype)
    add_library(Freetype::Freetype ALIAS freetype)
endif()
# Provide FindFreetype variables so RmlUi's find_package(Freetype) resolves directly to our static target.
set(FREETYPE_FOUND TRUE CACHE BOOL "" FORCE)
set(FREETYPE_INCLUDE_DIRS "${freetype_SOURCE_DIR}/include" CACHE PATH "" FORCE)
set(FREETYPE_INCLUDE_DIR_ft2build "${freetype_SOURCE_DIR}/include" CACHE PATH "" FORCE)
set(FREETYPE_INCLUDE_DIR_freetype2 "${freetype_SOURCE_DIR}/include" CACHE PATH "" FORCE)
set(FREETYPE_LIBRARIES freetype CACHE STRING "" FORCE)
set(FREETYPE_LIBRARY freetype CACHE STRING "" FORCE)

# 2. RmlUi 6.0 (MIT) — pure C++ retained-mode UI engine, zero browser/JS runtime.
set(RMLUI_FONT_ENGINE "freetype" CACHE STRING "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)
set(RMLUI_LOTTIE_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_SVG_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
set(RMLUI_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(RMLUI_STATIC_LIB ON CACHE BOOL "" FORCE)

FetchContent_Declare(rmlui
    GIT_REPOSITORY https://github.com/mikke89/RmlUi.git
    GIT_TAG 6.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(rmlui)

# 3. stb_image for decoding PNG/JPG/TGA UI textures (offline-reusable from engine cache or FetchContent).
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG master
    GIT_SHALLOW TRUE)
FetchContent_GetProperties(stb)
if(NOT stb_POPULATED)
    FetchContent_Populate(stb)
endif()

add_library(CascadedRuntimeUiNative SHARED
    native/RuntimeUiBridge.cpp
)
target_compile_features(CascadedRuntimeUiNative PRIVATE cxx_std_20)
target_include_directories(CascadedRuntimeUiNative PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/native
    ${stb_SOURCE_DIR}
)
target_compile_definitions(CascadedRuntimeUiNative PRIVATE
    CA_UI_EXPORTS
    RMLUI_STATIC_LIB
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)
target_link_libraries(CascadedRuntimeUiNative PRIVATE
    RmlUi::Core
    freetype
)

option(CA_RUNTIME_UI_TESTS "Build standalone offline RuntimeUiNativeTests" OFF)
if(CA_RUNTIME_UI_TESTS)
    add_executable(RuntimeUiNativeTests
        ../../Test/RuntimeUI/RuntimeUiNativeTests.cpp
        native/RuntimeUiBridge.cpp
    )
    target_compile_features(RuntimeUiNativeTests PRIVATE cxx_std_20)
    target_include_directories(RuntimeUiNativeTests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/native
        ${stb_SOURCE_DIR}
    )
    target_compile_definitions(RuntimeUiNativeTests PRIVATE
        CA_UI_STATIC
        RMLUI_STATIC_LIB
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )
    target_link_libraries(RuntimeUiNativeTests PRIVATE
        RmlUi::Core
        freetype
    )
endif()
