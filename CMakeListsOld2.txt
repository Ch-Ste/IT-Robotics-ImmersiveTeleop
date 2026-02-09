cmake_minimum_required(VERSION 3.14)
project(DualCameraServer LANGUAGES CXX)

# 1. C++17 for structured bindings, std::atomic, etc.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 2. Compiler warnings — catch problems early
add_compile_options(-Wall -Wextra -Wpedantic)

# 3. Build type defaults to Release (optimised) if not specified
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# 4. macOS / Apple Silicon specifics
if(APPLE)
    # Target native ARM64 architecture
    set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Build for Apple Silicon")

    # Homebrew on Apple Silicon installs to /opt/homebrew
    # Help CMake find OpenCV if installed via `brew install opencv`
    if(EXISTS /opt/homebrew)
        list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew")
        list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/opencv")
    endif()

    # AVFoundation is the native camera backend on macOS (replaces V4L2)
    # OpenCV picks it up automatically, but we note it here for clarity
    message(STATUS "macOS detected — camera backend: AVFoundation")
endif()

# 5. Find packages
find_package(OpenCV REQUIRED COMPONENTS core imgcodecs imgproc videoio)
find_package(Threads REQUIRED)

# 6. Main server executable
add_executable(camera_server camera_server.cpp)
target_link_libraries(camera_server
    PRIVATE
        ${OpenCV_LIBS}
        Threads::Threads
)

# 7. Camera discovery utility
add_executable(find_cameras find_cameras.cpp)
target_link_libraries(find_cameras
    PRIVATE
        ${OpenCV_LIBS}
)

# 8. Status output for build debugging
message(STATUS "──────────────────────────────────")
message(STATUS "System:           ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "Architecture:     ${CMAKE_OSX_ARCHITECTURES}")
message(STATUS "OpenCV config:    ${OpenCV_DIR}")
message(STATUS "OpenCV version:   ${OpenCV_VERSION}")
message(STATUS "OpenCV libraries: ${OpenCV_LIBS}")
message(STATUS "Build type:       ${CMAKE_BUILD_TYPE}")
message(STATUS "──────────────────────────────────")