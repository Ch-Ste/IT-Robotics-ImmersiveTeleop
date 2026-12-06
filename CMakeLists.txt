cmake_minimum_required(VERSION 3.14)
project(ImmersiveTeleop LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(BUILD_SERVER "Build robot_server (needs OpenCV and the Dynamixel SDK)" ON)
option(BUILD_TOOLS  "Build tools/find_cameras (needs OpenCV)" ON)
option(BUILD_TESTS  "Build the unit tests (no OpenCV / SDK needed)" ON)

# The Dynamixel SDK is not part of this repo. Clone it next to the code:
#   git clone https://github.com/ROBOTIS-GIT/DynamixelSDK.git external/DynamixelSDK
set(DXL_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/DynamixelSDK" CACHE PATH "Path to the DynamixelSDK clone")

find_package(Threads REQUIRED)

# --- code without OpenCV / SDK dependency (this is what the tests link against) ---
add_library(teleop_core STATIC
  src/http_request.cpp
  src/http_server.cpp
  src/config.cpp
  src/pose_logger.cpp)
target_include_directories(teleop_core PUBLIC src)
target_link_libraries(teleop_core PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(teleop_core PUBLIC ws2_32)
endif()

# --- tests ---
if(BUILD_TESTS)
  enable_testing()
  foreach(name http_request pid http_server config)
    add_executable(test_${name} tests/test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE teleop_core)
    add_test(NAME ${name} COMMAND test_${name})
  endforeach()
endif()

# --- OpenCV tools ---
if(BUILD_SERVER OR BUILD_TOOLS)
  find_package(OpenCV REQUIRED)
endif()

if(BUILD_TOOLS)
  add_executable(find_cameras tools/find_cameras.cpp)
  target_link_libraries(find_cameras PRIVATE ${OpenCV_LIBS})
  target_include_directories(find_cameras PRIVATE ${OpenCV_INCLUDE_DIRS})
endif()

# --- the server ---
if(BUILD_SERVER)
  set(DXL_INCLUDE "${DXL_SDK_DIR}/c++/include/dynamixel_sdk")
  file(GLOB DXL_SOURCES "${DXL_SDK_DIR}/c++/src/dynamixel_sdk/*.cpp")
  if(NOT DXL_SOURCES)
    message(FATAL_ERROR "Dynamixel SDK not found in ${DXL_SDK_DIR}. See README (Build).")
  endif()

  # one serial port handler per OS
  list(FILTER DXL_SOURCES EXCLUDE REGEX "port_handler_arduino\\.cpp$")
  if(WIN32)
    list(FILTER DXL_SOURCES EXCLUDE REGEX "port_handler_(linux|mac)\\.cpp$")
  elseif(APPLE)
    list(FILTER DXL_SOURCES EXCLUDE REGEX "port_handler_(linux|windows)\\.cpp$")
  else()
    list(FILTER DXL_SOURCES EXCLUDE REGEX "port_handler_(mac|windows)\\.cpp$")
  endif()

  add_library(dxl_sdk STATIC ${DXL_SOURCES})
  target_include_directories(dxl_sdk PUBLIC ${DXL_INCLUDE})
  if(WIN32)
    target_compile_definitions(dxl_sdk PUBLIC WINDLLEXPORT)   # we link the sources statically
  endif()

  add_executable(robot_server
    src/main.cpp
    src/routes.cpp
    src/motor_controller.cpp
    src/camera_capture.cpp
    src/frame_slot.cpp
    src/stereo_depth.cpp
    src/plot_window.cpp)
  target_include_directories(robot_server PRIVATE ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(robot_server PRIVATE teleop_core dxl_sdk ${OpenCV_LIBS})
  if(WIN32)
    target_link_libraries(robot_server PRIVATE setupapi)
  endif()

  # so ./robot_server finds ./web when started from the build folder
  add_custom_command(TARGET robot_server POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/web $<TARGET_FILE_DIR:robot_server>/web)
endif()
