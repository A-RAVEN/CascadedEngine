set(PROJECT_NAME CommandBus)
project(${PROJECT_NAME})

add_library(${PROJECT_NAME} STATIC
    header/CommandBus/ScriptCommandBusAdapter.h
    private/JsonLite.h
    private/CommandRegistry.cpp
    private/CommandPipeServer.cpp
)

target_include_directories(${PROJECT_NAME} PUBLIC header)
target_link_libraries(${PROJECT_NAME} PUBLIC CommandBus_Interface)
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE advapi32)
endif()

set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD 20)
