cmake_minimum_required(VERSION 3.14)
project(DualCameraServer)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)

# --- Executable 1: Find Cameras ---
add_executable(find_cameras find_cameras.cpp)
target_link_libraries(find_cameras PRIVATE ${OpenCV_LIBS})

# --- Executable 2: Camera Server ---
add_executable(camera_server camera_server.cpp)
target_link_libraries(camera_server PRIVATE 
    ${OpenCV_LIBS} 
    Threads::Threads 
    ws2_32
)