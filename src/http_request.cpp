#include "http_request.hpp"

#include <cctype>
#include <exception>

std::string url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size() &&
                   std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
                   std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

bool parse_http_request(const std::string& raw, HttpRequest& out) {
    size_t line_end = raw.find("\r\n");
    if (line_end == std::string::npos) line_end = raw.find('\n');
    if (line_end == std::string::npos) return false;

    std::string line = raw.substr(0, line_end);
    size_t sp1 = line.find(' ');
    if (sp1 == std::string::npos) return false;
    size_t sp2 = line.find(' ', sp1 + 1);
    if (sp2 == std::string::npos) return false;

    out = HttpRequest{};
    out.method = line.substr(0, sp1);
    std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    if (out.method.empty() || target.empty() || target[0] != '/') return false;

    size_t q = target.find('?');
    out.path = target.substr(0, q);
    if (q == std::string::npos) return true;

    std::string qs = target.substr(q + 1);
    size_t pos = 0;
    while (pos <= qs.size()) {
        size_t amp = qs.find('&', pos);
        std::string pair = qs.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        if (!pair.empty()) {
            size_t eq = pair.find('=');
            std::string key = url_decode(pair.substr(0, eq));
            std::string val = eq == std::string::npos ? "" : url_decode(pair.substr(eq + 1));
            if (!key.empty()) out.query[key] = val;
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return true;
}

std::optional<long long> HttpRequest::get_int(const std::string& key) const {
    auto it = query.find(key);
    if (it == query.end() || it->second.empty()) return std::nullopt;
    try {
        size_t used = 0;
        long long v = std::stoll(it->second, &used);
        if (used != it->second.size()) return std::nullopt;
        return v;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}
