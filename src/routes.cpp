#include "routes.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

#include "http_server.hpp"
#include "pose.hpp"
#include "timeutil.hpp"

namespace {

void handle_set_pose(AppContext& ctx, socket_t client, const HttpRequest& req) {
    const char* keys[3] = {"a", "b", "c"};
    bool updated = false;

    for (int i = 0; i < 3; ++i) {
        if (auto v = req.get_int(keys[i])) {
            ctx.pose.target[i] = pose::clamp_units(static_cast<int>(*v), ctx.cfg.safety_margin_deg);
            updated = true;
        }
    }

    if (updated) {
        long long now = unix_ms();
        ctx.pose.last_command_ms = now;

        PoseSample s;
        s.timestamp_ms = now;
        if (auto t = req.get_int("t")) s.latency_ms = now - *t;
        for (int i = 0; i < 3; ++i) {
            s.target[i] = ctx.pose.target[i];
            s.actual[i] = ctx.pose.actual[i];
        }
        ctx.logger.push(s);
    }
    HttpServer::send_response(client, 200, "text/plain", "");
}

void handle_get_angles(AppContext& ctx, socket_t client) {
    // keys match what viewer3d.html expects: alpha -> pan, beta -> tilt, gamma -> roll
    char json[128];
    std::snprintf(json, sizeof(json), "{\"pan\":%.2f,\"tilt\":%.2f,\"roll\":%.2f}",
                  pose::units_to_centered_deg(ctx.pose.actual[0]),
                  pose::units_to_centered_deg(ctx.pose.actual[1]),
                  pose::units_to_centered_deg(ctx.pose.actual[2]));
    HttpServer::send_response(client, 200, "application/json", json);
}

void stream_mjpeg(AppContext& ctx, socket_t client, FrameSlot& slot) {
    const std::string head =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n";
    if (!send_all(client, head.data(), head.size())) return;

    ViewerGuard guard(slot);
    uint64_t last_id = 0;
    std::vector<uchar> jpeg;
    while (ctx.running) {
        if (!slot.wait_jpeg(last_id, jpeg, std::chrono::milliseconds(1000))) continue;

        std::string part = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                           std::to_string(jpeg.size()) + "\r\n\r\n";
        if (!send_all(client, part.data(), part.size())) break;
        if (!send_all(client, reinterpret_cast<const char*>(jpeg.data()), jpeg.size())) break;
        if (!send_all(client, "\r\n", 2)) break;
    }
}

void serve_page(AppContext& ctx, socket_t client, const std::string& file) {
    std::ifstream in(ctx.cfg.web_dir + "/" + file, std::ios::binary);
    if (!in) {
        HttpServer::send_text(client, 404, "page not found: " + file + " (check --web-dir)");
        return;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    HttpServer::send_response(client, 200, "text/html; charset=utf-8", ss.str());
}

}  // namespace

void handle_request(AppContext& ctx, socket_t client, const HttpRequest& req) {
    if (req.method != "GET") {
        HttpServer::send_text(client, 405, "GET only");
        return;
    }

    static const std::map<std::string, std::string> pages = {
        {"/", "index.html"},
        {"/3d", "viewer3d.html"},
        {"/align", "stereo_align.html"},
        {"/audio", "audio.html"},
    };

    if (req.path == "/set_pose")         handle_set_pose(ctx, client, req);
    else if (req.path == "/get_angles")  handle_get_angles(ctx, client);
    else if (req.path == "/video_left")  stream_mjpeg(ctx, client, ctx.left);
    else if (req.path == "/video_right") stream_mjpeg(ctx, client, ctx.right);
    else if (req.path == "/video_depth") {
        if (ctx.cfg.depth) stream_mjpeg(ctx, client, ctx.depth);
        else HttpServer::send_text(client, 404, "depth stream is off, start with --depth");
    }
    else if (auto it = pages.find(req.path); it != pages.end()) serve_page(ctx, client, it->second);
    else HttpServer::send_text(client, 404, "not found");
}
