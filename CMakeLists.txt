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
    set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Build for Apple Silicon")

    if(EXISTS /opt/homebrew)
        list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew")
        list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/opencv")
    endif()

    message(STATUS "macOS detected — camera backend: AVFoundation")
endif()

# 5. Find packages
find_package(OpenCV REQUIRED COMPONENTS core imgcodecs imgproc videoio)
find_package(Threads REQUIRED)

# 6. Dynamixel SDK
# Install: git clone https://github.com/ROBOTIS-GIT/DynamixelSDK.git
#          cd DynamixelSDK/c++/build && cmake .. && make && sudo make install
# Or via Homebrew: brew install dynamixel-sdk (if available)
#
# If installed to a custom location, pass -DDYNAMIXEL_SDK_DIR=/path/to/sdk
if(DEFINED DYNAMIXEL_SDK_DIR)
    # Custom install path
    set(DYNAMIXEL_INCLUDE_DIR "${DYNAMIXEL_SDK_DIR}/include")
    set(DYNAMIXEL_LIB_DIR "${DYNAMIXEL_SDK_DIR}/lib")
    find_library(DYNAMIXEL_LIBRARY
        NAMES dxl_mac_cpp dynamixel_sdk
        PATHS "${DYNAMIXEL_LIB_DIR}"
        NO_DEFAULT_PATH
    )
else()
    # System install (e.g., /usr/local or /opt/homebrew)
    find_path(DYNAMIXEL_INCLUDE_DIR
        NAMES dynamixel_sdk/dynamixel_sdk.h
        PATHS
            /usr/local/include
            /opt/homebrew/include
            /usr/include
    )
    find_library(DYNAMIXEL_LIBRARY
        NAMES dxl_mac_cpp dynamixel_sdk
        PATHS
            /usr/local/lib
            /opt/homebrew/lib
            /usr/lib
    )
endif()

if(DYNAMIXEL_INCLUDE_DIR AND DYNAMIXEL_LIBRARY)
    message(STATUS "Dynamixel SDK found:")
    message(STATUS "    include: ${DYNAMIXEL_INCLUDE_DIR}")
    message(STATUS "    library: ${DYNAMIXEL_LIBRARY}")
    set(DYNAMIXEL_FOUND TRUE)
else()
    message(WARNING "Dynamixel SDK NOT found — servo_controller will not be built")
    message(WARNING "Install from: https://github.com/ROBOTIS-GIT/DynamixelSDK")
    message(WARNING "Or pass -DDYNAMIXEL_SDK_DIR=/path/to/sdk")
    set(DYNAMIXEL_FOUND FALSE)
endif()

# ──────────────────────────────────
# 7. Executables
# ──────────────────────────────────

# Camera MJPEG streaming server (port 2600)
add_executable(camera_server camera_server.cpp)
target_link_libraries(camera_server
    PRIVATE
        ${OpenCV_LIBS}
        Threads::Threads
)

# Servo controller — WebSocket + Dynamixel SDK (port 2601)
if(DYNAMIXEL_FOUND)
    add_executable(servo_controller servo_controller.cpp)
    target_include_directories(servo_controller
        PRIVATE
            ${DYNAMIXEL_INCLUDE_DIR}
    )
    target_link_libraries(servo_controller
        PRIVATE
            ${DYNAMIXEL_LIBRARY}
            Threads::Threads
    )
else()
    message(STATUS "Skipping servo_controller (Dynamixel SDK not found)")
endif()

# Camera discovery utility
add_executable(find_cameras find_cameras.cpp)
target_link_libraries(find_cameras
    PRIVATE
        ${OpenCV_LIBS}
)

# ──────────────────────────────────
# 8. Copy webpage to build directory
# ──────────────────────────────────
configure_file(
    ${CMAKE_SOURCE_DIR}/webpage.html
    ${CMAKE_BINARY_DIR}/webpage.html
    COPYONLY
)

# ──────────────────────────────────
# 9. Status output
# ──────────────────────────────────
message(STATUS "──────────────────────────────────")
message(STATUS "System:           ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "Architecture:     ${CMAKE_OSX_ARCHITECTURES}")
message(STATUS "OpenCV config:    ${OpenCV_DIR}")
message(STATUS "OpenCV version:   ${OpenCV_VERSION}")
message(STATUS "OpenCV libraries: ${OpenCV_LIBS}")
message(STATUS "Dynamixel SDK:    ${DYNAMIXEL_FOUND}")
message(STATUS "Build type:       ${CMAKE_BUILD_TYPE}")
message(STATUS "")
message(STATUS "Targets:")
message(STATUS "  camera_server     — MJPEG dual-camera streamer (port 2600)")
if(DYNAMIXEL_FOUND)
message(STATUS "  servo_controller  — WebSocket → Dynamixel servo bridge (port 2601)")
endif()
message(STATUS "  find_cameras      — Camera index discovery utility")
message(STATUS "──────────────────────────────────")