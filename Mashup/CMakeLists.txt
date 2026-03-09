cmake_minimum_required(VERSION 3.14)
project(TelepresenceRobot)

set(CMAKE_CXX_STANDARD 17)

# OpenCV path
set(OpenCV_DIR "C:/OpenCV-MinGW/x64/mingw/lib")

# 1. Setup Include Paths
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include/dynamixel_sdk)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

# 2. Find Packages
find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)

# 3. Find Dynamixel Sources
file(GLOB_RECURSE SDK_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/dynamixel_sdk/*.cpp")

list(FILTER SDK_SOURCES EXCLUDE REGEX "port_handler_linux.cpp")
list(FILTER SDK_SOURCES EXCLUDE REGEX "port_handler_mac.cpp")
list(FILTER SDK_SOURCES EXCLUDE REGEX "port_handler_arduino.cpp")

# 4. Build the Executable
add_executable(robot_server main.cpp ${SDK_SOURCES})

# 5. Fix the DLL import/export issue
target_compile_definitions(robot_server PRIVATE WINDLLEXPORT)

# 6. Link Libraries
if(WIN32)
    target_link_libraries(robot_server PRIVATE 
        ${OpenCV_LIBS} 
        Threads::Threads
        ws2_32
        setupapi
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libportaudio.dll.a   # ← use DLL import lib
    )
endif()