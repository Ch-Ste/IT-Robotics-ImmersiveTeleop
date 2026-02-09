cmake_minimum_required(VERSION 3.14)
project(DualCameraServer)

# 1. Set C++ Standard (C++17 is good for modern threading)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 2. Find Packages
# Homebrew puts OpenCV in specific spots; CMake finds it automatically
find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)

# 3. Define the Executable
add_executable(camera_server camera_server.cpp)

add_executable(find_cameras find_cameras.cpp)
target_link_libraries(find_cameras PRIVATE ${OpenCV_LIBS})

# 4. Link Libraries
target_link_libraries(camera_server PRIVATE ${OpenCV_LIBS} Threads::Threads)

# 5. Output status for debugging (Optional)
message(STATUS "OpenCV library status:")
message(STATUS "    config: ${OpenCV_DIR}")
message(STATUS "    version: ${OpenCV_VERSION}")
message(STATUS "    libraries: ${OpenCV_LIBS}")