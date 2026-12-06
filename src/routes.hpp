#pragma once
#include <atomic>

#include "config.hpp"
#include "frame_slot.hpp"
#include "http_request.hpp"
#include "net.hpp"
#include "pose_logger.hpp"
#include "pose_state.hpp"

struct AppContext {
    const Config& cfg;
    PoseState& pose;
    PoseLogger& logger;
    FrameSlot& left;
    FrameSlot& right;
    FrameSlot& depth;
    std::atomic<bool>& running;
};

// Endpoints:
//   GET /set_pose?a=&b=&c=[&t=]   targets in servo units (0-1023), t = client Date.now() in ms
//   GET /get_angles               measured angles in degrees, centered on 0
//   GET /video_left | /video_right | /video_depth   MJPEG streams
//   GET /  /3d  /align  /audio    the html pages from the web folder
void handle_request(AppContext& ctx, socket_t client, const HttpRequest& req);
