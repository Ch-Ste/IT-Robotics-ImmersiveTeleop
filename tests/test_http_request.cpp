#undef NDEBUG   // keep asserts in Release builds
#include <cassert>
#include <iostream>

#include "http_request.hpp"

int main() {
    HttpRequest r;

    // the request the phone sends
    assert(parse_http_request("GET /set_pose?a=512&b=300&c=1023&t=1773764880000 HTTP/1.1\r\nHost: x\r\n\r\n", r));
    assert(r.method == "GET");
    assert(r.path == "/set_pose");
    assert(r.get_int("a") == 512);
    assert(r.get_int("b") == 300);
    assert(r.get_int("c") == 1023);
    assert(r.get_int("t") == 1773764880000LL);
    assert(!r.get_int("missing"));

    // no query
    assert(parse_http_request("GET /video_left HTTP/1.1\r\n\r\n", r));
    assert(r.path == "/video_left");
    assert(r.query.empty());

    // 'a' must not match 'alpha=' (the old find("a=") string search could mix these up)
    assert(parse_http_request("GET /set_pose?alpha=7&b=1 HTTP/1.1\r\n\r\n", r));
    assert(!r.get_int("a"));
    assert(r.get_int("b") == 1);

    // garbage values are rejected, not parsed halfway
    assert(parse_http_request("GET /set_pose?a=12abc&b=&c=-5 HTTP/1.1\r\n\r\n", r));
    assert(!r.get_int("a"));
    assert(!r.get_int("b"));
    assert(r.get_int("c") == -5);

    // url decoding
    assert(url_decode("a%20b+c%2Fd") == "a b c/d");
    assert(url_decode("100%") == "100%");

    // malformed request lines
    assert(!parse_http_request("", r));
    assert(!parse_http_request("GET\r\n\r\n", r));
    assert(!parse_http_request("GET nopath HTTP/1.1\r\n\r\n", r));

    std::cout << "test_http_request: OK\n";
    return 0;
}
