#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include "http_request.hpp"
#include "net.hpp"

// One thread per connection, handlers run on that thread and own the socket until they return.
// Raw sockets on purpose: see docs/architecture.md for why we did not use WebSocket.
class HttpServer {
public:
    using Handler = std::function<void(socket_t, const HttpRequest&)>;

    HttpServer(int port, Handler handler);
    ~HttpServer();

    bool start();   // false if bind/listen failed
    void stop();    // waits for the open connections to finish (handlers must watch their own stop flag)

    static void send_response(socket_t s, int status, const std::string& content_type,
                              const std::string& body);
    static void send_text(socket_t s, int status, const std::string& body);

private:
    void accept_loop();
    void serve_client(socket_t client);

    int port_;
    Handler handler_;
    socket_t listen_fd_ = kInvalidSocket;
    std::atomic<bool> running_{false};
    std::atomic<int> active_clients_{0};
    std::thread accept_thread_;
    bool wsa_started_ = false;
};
