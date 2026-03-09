cmake_minimum_required(VERSION 3.15)
project(VRTelepresenceMJPEG)

set(CMAKE_CXX_STANDARD 17)

# We only need core for Mat, videoio for camera, and imgcodecs for JPEG encoding
find_package(OpenCV REQUIRED COMPONENTS core videoio imgproc imgcodecs)

add_executable(vr_server_mjpeg main_mjpeg.cpp)

target_include_directories(vr_server_mjpeg PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(vr_server_mjpeg ${OpenCV_LIBS})

if(UNIX AND NOT APPLE)
    target_link_libraries(vr_server_mjpeg pthread)
endif()