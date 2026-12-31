/// A bounded HTTP listener. One GET per connection, loopback by default.
#include "http.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <thread>

namespace castlemist::web {
namespace {

struct Socket {
    SOCKET value;
    ~Socket() { closesocket(value); }
};

bool decode(std::string_view input, std::string& output) {
    for (size_t i = 0; i < input.size(); ++i) {
        char c = input[i];
        if (c == '+') c = ' ';
        else if (c == '%') {
            if (i + 2 >= input.size()) return false;
            const char* hex = input.data() + i + 1;
            unsigned byte;
            auto result = std::from_chars(hex, hex + 2, byte, 16);
            if (result.ec != std::errc{} || result.ptr != hex + 2) return false;
            c = char(byte);
            i += 2;
        }
        if (!c) return false;
        output += c;
    }
    return true;
}

Response request(SOCKET client, const std::string& host, const std::string& root,
                 const Handler& handle, std::string& range) {
    std::string headers;
    const auto start = GetTickCount64();
    while (headers.find("\r\n\r\n") == std::string::npos) {
        char buffer[2048];
        int n = recv(client, buffer, sizeof buffer, 0);
        if (n <= 0 || GetTickCount64() - start > 5000) return Response::error(408, "Timeout");
        headers.append(buffer, n);
        if (headers.size() > 16384) return Response::error(431, "Headers too large");
    }
    const auto end = headers.find("\r\n");
    const auto line = headers.substr(0, end);
    if (!line.starts_with("GET ")) return Response::error(405, "Only GET is supported");
    auto bad = [] { return Response::error(400, "Invalid request"); };
    if (!line.starts_with("GET /") ||
        !(line.ends_with(" HTTP/1.1") || line.ends_with(" HTTP/1.0")) ||
        line.find(' ', 4) != line.size() - 9) return bad();

    // Don't answer for unrelated hostnames resolving to the loopback address.
    bool seen_host = false;
    for (size_t pos = end + 2; headers.compare(pos, 2, "\r\n");) {
        const auto next = headers.find("\r\n", pos);
        auto field = headers.substr(pos, next - pos);
        const auto colon = field.find(':');
        if (!colon || colon == field.npos) return bad();
        auto key = field.substr(0, colon);
        for (char& c : key) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        auto value = field.substr(colon + 1);
        value.erase(0, value.find_first_not_of(" \t"));
        if (key == "range") range = value;
        if (key == "host") {
            if (seen_host || value != host) return Response::error(403, "Unrecognized host");
            seen_host = true;
        }
        if ((key == "origin" && value != "http://" + host) ||
            (key == "sec-fetch-site" && value != "same-origin" && value != "none"))
            return Response::error(403, "Use the local Castlemist page");
        pos = next + 2;
    }
    if (!seen_host) return bad();

    auto target = line.substr(4, line.size() - 13);
    if (!target.starts_with(root)) return Response::error(404, "Not found");
    target.erase(0, root.size() - 1);
    const auto question = target.find('?');
    Query query;
    if (question != target.npos) {
        std::string_view rest(target);
        rest.remove_prefix(question + 1);
        while (!rest.empty()) {
            const auto pair = rest.substr(0, rest.find('&'));
            const auto equal = pair.find('=');
            std::string key, value;
            if (equal == pair.npos || !decode(pair.substr(0, equal), key) ||
                !decode(pair.substr(equal + 1), value) || !query.emplace(key, value).second)
                return bad();
            if (pair.size() == rest.size()) break;
            rest.remove_prefix(pair.size() + 1);
        }
    }
    return handle(target.substr(0, question), std::move(query));
}

bool write_all(SOCKET socket, const void* data, size_t length) {
    auto p = static_cast<const char*>(data);
    while (length) {
        int n = send(socket, p, int(std::min<size_t>(length, 65536)), 0);
        if (n <= 0) return false;
        p += n;
        length -= n;
    }
    return true;
}

// Mobile media players probe a few bytes before starting playback and use
// single byte ranges to seek. Offsets refer to the clip, not its bank.
bool audio_range(std::string_view range, size_t size, size_t& first, size_t& length) {
    if (!range.starts_with("bytes=") || !size) return false;
    range.remove_prefix(6);
    auto dash = range.find('-');
    if (dash == range.npos) return false;
    auto parse = [](std::string_view s, size_t& value) {
        const auto end = s.data() + s.size();
        auto result = std::from_chars(s.data(), end, value);
        return result.ec == std::errc{} && result.ptr == end;
    };
    if (!dash) {
        if (!parse(range.substr(1), length) || !length) return false;
        length = std::min(length, size);
        first = size - length;
        return true;
    }
    size_t last = size - 1;
    if (!parse(range.substr(0, dash), first) || first >= size) return false;
    if (dash + 1 < range.size() && !parse(range.substr(dash + 1), last)) return false;
    if (last < first) return false;
    length = std::min(last, size - 1) - first + 1;
    return true;
}

void send_response(SOCKET client, const Response& response, const std::string& range = {}) {
    const auto size = response.body.size();
    size_t first = 0, length = size;
    int status = response.status;
    std::string extra;
    if (status == 200 && response.type.starts_with("audio/")) {
        extra = "\r\nAccept-Ranges: bytes";
        if (!range.empty()) {
            if (audio_range(range, size, first, length)) {
                status = 206;
                extra += "\r\nContent-Range: bytes " + std::to_string(first) + "-" +
                         std::to_string(first + length - 1) + "/" + std::to_string(size);
            } else {
                status = 416;
                length = 0;
                extra += "\r\nContent-Range: bytes */" + std::to_string(size);
            }
        }
    }
    auto headers = "HTTP/1.1 " + std::to_string(status)
        + (status == 200 ? " OK" : status == 206 ? " Partial Content" : " Error")
        + "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff"
          "\r\nReferrer-Policy: no-referrer"
          "\r\nCross-Origin-Resource-Policy: same-origin"
          "\r\nContent-Security-Policy: default-src 'self'; img-src 'self' data:; "
          "frame-ancestors 'none'; object-src 'none'; base-uri 'none'; form-action 'none'"
          "\r\nContent-Type: " + response.type
        + "\r\nContent-Length: " + std::to_string(length) + extra;
    if (response.status == 405) headers += "\r\nAllow: GET";
    if (!response.filename.empty())
        headers += "\r\nContent-Disposition: attachment; filename=\"" + response.filename + "\"";
    headers += "\r\n\r\n";
    if (write_all(client, headers.data(), headers.size()) && length)
        write_all(client, response.body.data() + first, length);
}

// An explicit bind gets a private link for this run, including when testing
// on loopback. Avoid wildcard/public listeners and globally reusable URLs.
std::string private_root() {
    uint8_t random[16];
    if (BCryptGenRandom(nullptr, random, sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        throw std::runtime_error("Cannot create a private link.");
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "/";
    for (auto byte : random) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result + "/";
}

} // namespace

void serve(const std::wstring& bind_ip, uint16_t port, const Handler& handle,
           const std::function<void(const std::string&)>& ready) {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("Winsock unavailable");
    struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;
    Socket listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (!bind_ip.empty()) {
        if (InetPtonW(AF_INET, bind_ip.c_str(), &address.sin_addr) != 1)
            throw std::runtime_error("Expected a local IPv4 address after --bind.");
        const uint32_t ip = ntohl(address.sin_addr.s_addr);
        if (ip != INADDR_LOOPBACK && (ip >> 24) != 10 && (ip >> 20) != 0xac1 &&
            (ip >> 16) != 0xc0a8)
            throw std::runtime_error("Use a private LAN address or 127.0.0.1.");
    }
    address.sin_port = htons(port);
    int length = sizeof address;
    BOOL exclusive = TRUE;
    if (listener.value == INVALID_SOCKET ||
        setsockopt(listener.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&exclusive), sizeof exclusive) ||
        bind(listener.value, reinterpret_cast<sockaddr*>(&address), length) ||
        listen(listener.value, SOMAXCONN) ||
        getsockname(listener.value, reinterpret_cast<sockaddr*>(&address), &length))
        throw std::runtime_error("Cannot listen. Check the local address or try --port 0.");
    port = ntohs(address.sin_port);
    char ip[INET_ADDRSTRLEN]{};
    if (!InetNtopA(AF_INET, &address.sin_addr, ip, sizeof ip))
        throw std::runtime_error("Cannot format server address.");
    const auto host = std::string(ip) + (port == 80 ? "" : ":" + std::to_string(port));
    const auto root = bind_ip.empty() ? "/" : private_root();
    ready("http://" + host + root);

    // Browsers may preconnect without sending a request. Keep those sockets
    // from stalling active tabs, with a fixed upper bound on concurrent work.
    auto worker = [&] {
        for (;;) {
            Socket client{accept(listener.value, nullptr, nullptr)};
            if (client.value == INVALID_SOCKET) return;
            DWORD timeout = 5000;
            for (int opt : {SO_RCVTIMEO, SO_SNDTIMEO})
                setsockopt(client.value, SOL_SOCKET, opt,
                           reinterpret_cast<const char*>(&timeout), sizeof timeout);
            try {
                std::string range;
                auto response = request(client.value, host, root, handle, range);
                send_response(client.value, response, range);
            } catch (const std::exception&) {
                send_response(client.value, Response::error(500, "Failed to read archive data"));
            }
        }
    };
    std::jthread second(worker), third(worker);
    worker();
}

} // namespace castlemist::web
