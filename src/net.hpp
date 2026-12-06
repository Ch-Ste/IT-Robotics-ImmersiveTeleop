#pragma once
// Thin layer over BSD sockets / Winsock so the rest of the code does not care.
#include <cstddef>

#if defined(_WIN32)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using socket_t = SOCKET;
  constexpr socket_t kInvalidSocket = INVALID_SOCKET;
  inline void close_socket(socket_t s) { closesocket(s); }
#else
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <sys/select.h>
  #include <sys/socket.h>
  #include <unistd.h>
  using socket_t = int;
  constexpr socket_t kInvalidSocket = -1;
  inline void close_socket(socket_t s) { ::close(s); }
#endif

// Sends the whole buffer. Returns false if the peer is gone.
inline bool send_all(socket_t s, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = static_cast<int>(::send(s, data + sent, static_cast<int>(len - sent), 0));
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}
