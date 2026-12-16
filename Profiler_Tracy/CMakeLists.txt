include(FetchContent)

# Tracy's own minimum CMake version predates CMP0077. Keep these options local
# to this subtree so the private client uses the same definitions as the adapter.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(TRACY_STATIC ON)
set(TRACY_ENABLE ON)
set(TRACY_ON_DEMAND ON)
set(TRACY_DELAYED_INIT ON)
set(TRACY_MANUAL_LIFETIME ON)
set(TRACY_ONLY_LOCALHOST ON)
set(TRACY_NO_BROADCAST ON)
set(TRACY_NO_CODE_TRANSFER ON)
set(TRACY_NO_CALLSTACK ON)
set(TRACY_NO_SAMPLING ON)
set(TRACY_NO_CONTEXT_SWITCH ON)
set(TRACY_NO_VSYNC_CAPTURE ON)
set(TRACY_NO_SYSTEM_TRACING ON)
set(TRACY_NO_FRAME_IMAGE ON)
set(TRACY_NO_CRASH_HANDLER ON)
set(TRACY_NO_EXIT OFF)
set(TRACY_NO_VERIFY OFF)

FetchContent_Declare(tracy
    URL https://codeload.github.com/wolfpld/tracy/zip/refs/tags/v0.12.2
    URL_HASH SHA256=226120487c293ef6911111fb2a78d60cb0dd6c3abddff5c14da053864c6b96c8
)
FetchContent_MakeAvailable(tracy)

add_library(Profiler_Tracy STATIC Tracy.cpp)
target_include_directories(Profiler_Tracy PUBLIC header)
target_link_libraries(Profiler_Tracy PRIVATE Profiler CACore Tracy::TracyClient)
CA_SETUP_MODULE(Profiler_Tracy)
