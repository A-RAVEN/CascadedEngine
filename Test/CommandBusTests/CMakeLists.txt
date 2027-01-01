add_executable(CommandBusTests Main.cpp)
target_link_libraries(CommandBusTests PRIVATE CommandBus)
set_property(TARGET CommandBusTests PROPERTY CXX_STANDARD 20)
