#pragma once
#include <map>
#include <optional>
#include <string>

// Minimal HTTP/1.x request parsing. No sockets in here so it can be unit tested.
struct HttpRequest {
    std::string method;
    std::string path;                           // without the query string
    std::map<std::string, std::string> query;   // url-decoded

    std::optional<long long> get_int(const std::string& key) const;
};

// Parses the request line ("GET /set_pose?a=512 HTTP/1.1") out of the raw bytes.
// Returns false if the request line is malformed.
bool parse_http_request(const std::string& raw, HttpRequest& out);

std::string url_decode(const std::string& s);
