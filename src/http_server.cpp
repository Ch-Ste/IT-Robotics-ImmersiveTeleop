#include "http_server.hpp"

#include <chrono>
#include <iostream>

namespace {

const char* reason(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        default:  return "Error";
    }
}

}  // namespace

HttpServer::HttpServer(int port, Handler handler) : port_(port), handler_(std::move(handler)) {}

HttpServer::~HttpServer() { stop(); }

bool HttpServer::start() {
#if defined(_WIN32)
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "SERVER ERROR: WSAStartup failed\n";
        return false;
    }
    wsa_started_ = true;
#endif
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ == kInvalidSocket) {
        std::cerr << "SERVER ERROR: socket() failed\n";
        return false;
    }

    int yes = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);   // the phone has to reach us over the wifi
    addr.sin_port = htons(static_cast<unsigned short>(port_));

    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "SERVER ERROR: cannot bind port " << port_ << " (already in use?)\n";
        close_socket(listen_fd_);
        listen_fd_ = kInvalidSocket;
        return false;
    }
    if (::listen(listen_fd_, 16) < 0) {
        std::cerr << "SERVER ERROR: listen() failed\n";
        close_socket(listen_fd_);
        listen_fd_ = kInvalidSocket;
        return false;
    }

    running_ = true;
    accept_thread_ = std::thread(&HttpServer::accept_loop, this);
    return true;
}

void HttpServer::stop() {
    if (!running_.exchange(false)) return;
    if (accept_thread_.joinable()) accept_thread_.join();
    if (listen_fd_ != kInvalidSocket) {
        close_socket(listen_fd_);
        listen_fd_ = kInvalidSocket;
    }
    // Give the client threads a moment to notice the stop flag.
    for (int i = 0; i < 40 && active_clients_ > 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
#if defined(_WIN32)
    if (wsa_started_) { WSACleanup(); wsa_started_ = false; }
#endif
}

void HttpServer::accept_loop() {
    while (running_) {
        // select() with a timeout so we can look at running_ regularly
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(listen_fd_, &fds);
        timeval tv{0, 200000};
        int ready = ::select(static_cast<int>(listen_fd_) + 1, &fds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        socket_t client = ::accept(listen_fd_, nullptr, nullptr);
        if (client == kInvalidSocket) continue;

        int yes = 1;   // no Nagle: small packets, we care about latency
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof(yes));

        ++active_clients_;
        std::thread([this, client] {
            serve_client(client);
            --active_clients_;
        }).detach();
    }
}

void HttpServer::serve_client(socket_t client) {
#if defined(_WIN32)
    DWORD timeout = 2000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
    timeval timeout{2, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#endif

    // Read until the end of the headers (we never need a body).
    std::string raw;
    char buf[2048];
    while (raw.find("\r\n\r\n") == std::string::npos && raw.size() < 16384) {
        int n = static_cast<int>(::recv(client, buf, sizeof(buf), 0));
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
    }

    HttpRequest req;
    if (!parse_http_request(raw, req)) {
        send_text(client, 400, "bad request");
    } else {
        handler_(client, req);
    }
    close_socket(client);
}

void HttpServer::send_response(socket_t s, int status, const std::string& content_type,
                               const std::string& body) {
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + reason(status) + "\r\n" +
                       "Content-Type: " + content_type + "\r\n" +
                       "Content-Length: " + std::to_string(body.size()) + "\r\n" +
                       "Cache-Control: no-store\r\n" +
                       "Connection: close\r\n\r\n";
    if (send_all(s, head.data(), head.size()) && !body.empty())
        send_all(s, body.data(), body.size());
}

void HttpServer::send_text(socket_t s, int status, const std::string& body) {
    send_response(s, status, "text/plain; charset=utf-8", body);
}
