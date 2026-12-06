#undef NDEBUG   // keep asserts in Release builds
// Starts the real server on localhost and talks to it with a plain socket. POSIX only.
#include <cassert>
#include <iostream>

#include "http_server.hpp"

#if !defined(_WIN32)
#include <arpa/inet.h>

static std::string get(int port, const std::string& request) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<unsigned short>(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    assert(rc == 0);
    (void)rc;
    send_all(fd, request.data(), request.size());
    std::string out;
    char buf[1024];
    int n;
    while ((n = static_cast<int>(::recv(fd, buf, sizeof(buf), 0))) > 0) out.append(buf, n);
    close_socket(fd);
    return out;
}

int main() {
    const int port = 28931;
    HttpServer server(port, [](socket_t s, const HttpRequest& r) {
        if (r.path == "/echo") {
            auto a = r.get_int("a");
            HttpServer::send_text(s, 200, a ? "a=" + std::to_string(*a) : "no a");
        } else {
            HttpServer::send_text(s, 404, "nope");
        }
    });
    bool started = server.start();
    assert(started);
    (void)started;

    std::string r1 = get(port, "GET /echo?a=42 HTTP/1.1\r\nHost: x\r\n\r\n");
    assert(r1.find("200 OK") != std::string::npos);
    assert(r1.find("Content-Length: 4") != std::string::npos);
    assert(r1.size() >= 4 && r1.substr(r1.size() - 4) == "a=42");

    std::string r2 = get(port, "GET /other HTTP/1.1\r\n\r\n");
    assert(r2.find("404") != std::string::npos);

    std::string r3 = get(port, "garbage\r\n\r\n");
    assert(r3.find("400") != std::string::npos);

    server.stop();
    std::cout << "test_http_server: OK\n";
    return 0;
}
#else
int main() { std::cout << "test_http_server: skipped on Windows\n"; return 0; }
#endif
