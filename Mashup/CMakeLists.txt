cmake_minimum_required(VERSION 3.15)
project(VRTelepresence)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find OpenCV
find_package(OpenCV REQUIRED COMPONENTS core videoio imgproc)

# FFmpeg Detection (macOS Homebrew pathing)
if(APPLE)
    if(EXISTS /opt/homebrew)
        set(BREW_PREFIX /opt/homebrew)
    else()
        set(BREW_PREFIX /usr/local)
    endif()
    
    set(FFMPEG_INCLUDE_DIRS ${BREW_PREFIX}/include)
    set(FFMPEG_LIBRARIES 
        ${BREW_PREFIX}/lib/libavformat.dylib
        ${BREW_PREFIX}/lib/libavcodec.dylib
        ${BREW_PREFIX}/lib/libavutil.dylib
        ${BREW_PREFIX}/lib/libswscale.dylib
    )
    set(X264_LIBRARIES ${BREW_PREFIX}/lib/libx264.dylib)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFMPEG REQUIRED libavformat libavcodec libavutil libswscale)
    pkg_check_modules(X264 x264)
endif()

add_executable(vr_server_h264 main_h264.cpp)

target_include_directories(vr_server_h264 PRIVATE 
    ${OpenCV_INCLUDE_DIRS} 
    ${FFMPEG_INCLUDE_DIRS}
)

target_link_libraries(vr_server_h264 
    ${OpenCV_LIBS} 
    ${FFMPEG_LIBRARIES}
    ${X264_LIBRARIES}
)

if(UNIX AND NOT APPLE)
    target_link_libraries(vr_server_h264 pthread)
endif()