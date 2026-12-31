add_library(Profiler_Builtin SHARED
    src/BuiltinProfiler.cpp
)

target_compile_definitions(Profiler_Builtin PRIVATE
    CA_PROFILER_BUILTIN_EXPORTS=1
    NOMINMAX=1
)

target_include_directories(Profiler_Builtin PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/header
)

# Strictly isolated: links ONLY header-only Profiler interface (zero Tracy/ImGui/CEF/Editor/RenderBackend).
target_link_libraries(Profiler_Builtin PRIVATE
    Profiler
)

set_property(TARGET Profiler_Builtin PROPERTY CXX_STANDARD 20)
