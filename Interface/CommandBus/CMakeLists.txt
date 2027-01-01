set(PROJECT_NAME CommandBus_Interface)
project(${PROJECT_NAME})

file(GLOB_RECURSE Header_List "header/*.h")

add_library(${PROJECT_NAME} INTERFACE ${Header_List})
target_include_directories(${PROJECT_NAME} INTERFACE header)
