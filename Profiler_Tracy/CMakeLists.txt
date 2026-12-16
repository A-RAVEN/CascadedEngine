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

# Tracy 0.12.2 sends source queries even when code transfer is disabled.
# Without call stacks there is no symbol worker to consume them. Reply from
# the connection thread so the collector can finish its shutdown handshake.
function(ca_tracy_source_reply)
    set(public_dir "${tracy_SOURCE_DIR}/public")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/tracy-client")
    set(profiler "${public_dir}/client/TracyProfiler.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${profiler}")
    file(READ "${profiler}" source)
    set(enqueue "    m_symbolQueue.emplace( SymbolQueueItem { SymbolQueueItemType::SourceCode, uint64_t( m_queryData ), uint64_t( m_queryImage ), id } );")
    string(FIND "${source}" "${enqueue}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "Review Tracy's QueueSourceCodeQuery before upgrading the client")
    endif()
    set(reply [=[
    QueueItem reply{};
    MemWrite( &reply.hdr.type, QueueType::AckSourceCodeNotAvailable );
    MemWrite( &reply.sourceCodeNotAvailable.id, id );
    AppendData( &reply, QueueDataSize[(int)QueueType::AckSourceCodeNotAvailable] );
    tracy_free( m_queryData );
    tracy_free( m_queryImage );
    m_queryDataPtr = nullptr;]=])
    string(REPLACE "${enqueue}" "#ifdef TRACY_HAS_CALLSTACK\n${enqueue}\n#else\n${reply}\n#endif" source "${source}")

    # Only shadow the affected translation unit. Keep FetchContent's source tree intact.
    configure_file("${public_dir}/TracyClient.cpp" "${output}/TracyClient.cpp" COPYONLY)
    file(GENERATE OUTPUT "${output}/client/TracyProfiler.cpp" CONTENT "${source}")
    target_include_directories(TracyClient PRIVATE "${public_dir}/client")
    set_property(TARGET TracyClient PROPERTY SOURCES "${output}/TracyClient.cpp")
endfunction()
ca_tracy_source_reply()

add_library(Profiler_Tracy STATIC Tracy.cpp)
target_include_directories(Profiler_Tracy PUBLIC header)
target_link_libraries(Profiler_Tracy PRIVATE Profiler CACore Tracy::TracyClient)
CA_SETUP_MODULE(Profiler_Tracy)
