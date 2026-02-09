cmake_minimum_required(VERSION 3.14)
project(DynamixelControl)

set(CMAKE_CXX_STANDARD 17)

# 1. Header Path
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include/dynamixel_sdk)

# 2. Source Path
file(GLOB_RECURSE SDK_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/dynamixel_sdk/*.cpp")

# 3. Filter out Linux/Mac files
list(FILTER SDK_SOURCES EXCLUDE REGEX "port_handler_linux.cpp")
list(FILTER SDK_SOURCES EXCLUDE REGEX "port_handler_mac.cpp")
list(FILTER SDK_SOURCES EXCLUDE REGEX "port_handler_arduino.cpp")

# 4. Create Executable
add_executable(motor_test main.cpp ${SDK_SOURCES})

# 5. THE FIX: Define WINDLLEXPORT for ALL files (including main.cpp).
#    This makes WINDECLSPEC resolve to __declspec(dllexport) everywhere,
#    so the SDK functions and main.cpp agree on the same symbol decoration.
#    Without this, main.cpp sees __declspec(dllimport) and expects __imp_ symbols.
target_compile_definitions(motor_test PRIVATE WINDLLEXPORT)

# 6. Link Windows Libraries
if(WIN32)
    target_link_libraries(motor_test setupapi)
endif()