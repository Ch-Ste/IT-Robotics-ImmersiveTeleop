cmake_minimum_required(VERSION 3.15)
project(VRTeleopresence)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ===== BUILD OPTIONS =====
option(BUILD_MJPEG "Build MJPEG version" ON)
option(BUILD_H264 "Build H.264 version" ON)
option(BUILD_H265 "Build H.265 (HEVC) version" ON)

message(STATUS "")
message(STATUS "╔═══════════════════════════════════╗")
message(STATUS "║  VR Telepresence Build System    ║")
message(STATUS "╚═══════════════════════════════════╝")
message(STATUS "")

# ===== PLATFORM DETECTION =====
if(APPLE)
    message(STATUS "Platform: macOS")
    set(MACOS TRUE)
elseif(UNIX AND NOT APPLE)
    message(STATUS "Platform: Linux")
    set(LINUX TRUE)
elseif(WIN32)
    message(STATUS "Platform: Windows")
    set(WINDOWS TRUE)
endif()

# ===== OpenCV (Required for all versions) =====
find_package(OpenCV REQUIRED COMPONENTS core videoio)
message(STATUS "✓ OpenCV: ${OpenCV_VERSION}")

# ===== FFmpeg (Required for H.264 and H.265) =====
if(BUILD_H264 OR BUILD_H265)
    if(APPLE)
        # macOS - Homebrew
        if(EXISTS /opt/homebrew)
            set(BREW_PREFIX /opt/homebrew)
        else()
            set(BREW_PREFIX /usr/local)
        endif()
        
        find_path(FFMPEG_INCLUDE_DIR 
            NAMES libavcodec/avcodec.h
            PATHS ${BREW_PREFIX}/include
        )
        
        find_library(AVCODEC_LIBRARY avcodec PATHS ${BREW_PREFIX}/lib)
        find_library(AVFORMAT_LIBRARY avformat PATHS ${BREW_PREFIX}/lib)
        find_library(AVUTIL_LIBRARY avutil PATHS ${BREW_PREFIX}/lib)
        find_library(SWSCALE_LIBRARY swscale PATHS ${BREW_PREFIX}/lib)
        
        if(FFMPEG_INCLUDE_DIR AND AVCODEC_LIBRARY AND AVFORMAT_LIBRARY AND AVUTIL_LIBRARY AND SWSCALE_LIBRARY)
            set(FFMPEG_FOUND TRUE)
            set(FFMPEG_INCLUDE_DIRS ${FFMPEG_INCLUDE_DIR})
            set(FFMPEG_LIBRARIES ${AVCODEC_LIBRARY} ${AVFORMAT_LIBRARY} ${AVUTIL_LIBRARY} ${SWSCALE_LIBRARY})
            message(STATUS "✓ FFmpeg: Found (${BREW_PREFIX})")
        else()
            set(FFMPEG_FOUND FALSE)
            message(STATUS "✗ FFmpeg: NOT FOUND")
            message(STATUS "  Install with: brew install ffmpeg")
        endif()
        
    elseif(LINUX)
        # Linux - pkg-config
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(FFMPEG libavcodec libavformat libavutil libswscale)
        
        if(FFMPEG_FOUND)
            message(STATUS "✓ FFmpeg: Found (pkg-config)")
        else()
            message(STATUS "✗ FFmpeg: NOT FOUND")
            message(STATUS "  Install with: sudo apt-get install libavcodec-dev libavformat-dev libavutil-dev libswscale-dev")
        endif()
    endif()
    
    # Disable H.264/H.265 if FFmpeg not found
    if(NOT FFMPEG_FOUND)
        set(BUILD_H264 OFF)
        set(BUILD_H265 OFF)
        message(STATUS "⚠ H.264 and H.265 builds DISABLED (FFmpeg not found)")
    endif()
endif()

# ===== libx265 for H.265 =====
if(BUILD_H265)
    if(APPLE)
        find_library(X265_LIBRARY x265 PATHS ${BREW_PREFIX}/lib)
        if(X265_LIBRARY)
            message(STATUS "✓ libx265: Found")
        else()
            message(STATUS "✗ libx265: NOT FOUND")
            message(STATUS "  Install with: brew install x265")
            set(BUILD_H265 OFF)
        endif()
    elseif(LINUX)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(X265 x265)
        if(X265_FOUND)
            message(STATUS "✓ libx265: Found")
        else()
            message(STATUS "✗ libx265: NOT FOUND")
            message(STATUS "  Install with: sudo apt-get install libx265-dev")
            set(BUILD_H265 OFF)
        endif()
    endif()
endif()

message(STATUS "")
message(STATUS "Build Configuration:")
message(STATUS "  MJPEG:  ${BUILD_MJPEG}")
message(STATUS "  H.264:  ${BUILD_H264}")
message(STATUS "  H.265:  ${BUILD_H265}")
message(STATUS "")

# ===== MJPEG BUILD =====
if(BUILD_MJPEG)
    add_executable(vr_server_mjpeg main_mjpeg.cpp)
    
    target_include_directories(vr_server_mjpeg PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(vr_server_mjpeg ${OpenCV_LIBS})
    
    if(UNIX AND NOT APPLE)
        target_link_libraries(vr_server_mjpeg pthread)
    endif()
    
    message(STATUS "✓ Target: vr_server_mjpeg")
endif()

# ===== H.264 BUILD =====
if(BUILD_H264)
    add_executable(vr_server_h264 main_h264.cpp)
    
    target_include_directories(vr_server_h264 PRIVATE
        ${OpenCV_INCLUDE_DIRS}
        ${FFMPEG_INCLUDE_DIRS}
    )
    
    target_link_libraries(vr_server_h264
        ${OpenCV_LIBS}
        ${FFMPEG_LIBRARIES}
    )
    
    if(UNIX AND NOT APPLE)
        target_link_libraries(vr_server_h264 pthread)
    endif()
    
    message(STATUS "✓ Target: vr_server_h264")
endif()

# ===== H.265 BUILD =====
if(BUILD_H265)
    add_executable(vr_server_hevc main_hevc.cpp)
    
    target_include_directories(vr_server_hevc PRIVATE
        ${OpenCV_INCLUDE_DIRS}
        ${FFMPEG_INCLUDE_DIRS}
    )
    
    target_link_libraries(vr_server_hevc
        ${OpenCV_LIBS}
        ${FFMPEG_LIBRARIES}
    )
    
    if(X265_LIBRARY)
        target_link_libraries(vr_server_hevc ${X265_LIBRARY})
    endif()
    
    if(UNIX AND NOT APPLE)
        target_link_libraries(vr_server_hevc pthread)
    endif()
    
    message(STATUS "✓ Target: vr_server_hevc")
endif()

# ===== COMPILER FLAGS =====
if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ===== BUILD SUMMARY =====
message(STATUS "")
message(STATUS "╔═══════════════════════════════════╗")
message(STATUS "║  Build Configuration Complete    ║")
message(STATUS "╚═══════════════════════════════════╝")
message(STATUS "")
message(STATUS "To build:")
message(STATUS "  mkdir build && cd build")
message(STATUS "  cmake ..")
message(STATUS "  make -j4")
message(STATUS "")
message(STATUS "To build specific targets:")
message(STATUS "  make vr_server_mjpeg  # MJPEG only")
message(STATUS "  make vr_server_h264   # H.264 only")
message(STATUS "  make vr_server_hevc   # H.265 only")
message(STATUS "")
message(STATUS "To run:")
message(STATUS "  ./vr_server_mjpeg")
message(STATUS "  ./vr_server_h264")
message(STATUS "  ./vr_server_hevc")
message(STATUS "")
message(STATUS "Access via browser:")
message(STATUS "  http://localhost:2600/video_left")
message(STATUS "  http://localhost:2600/video_right")
message(STATUS "")