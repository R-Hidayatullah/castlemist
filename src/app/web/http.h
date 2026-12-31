#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace castlemist::web {

using Query = std::map<std::string, std::string>;

struct Response {
    std::string type;
    std::vector<uint8_t> body;
    std::string filename{};
    int status = 200;

    static Response text(std::string_view type, std::string_view body, int status = 200) {
        return {std::string(type), {body.begin(), body.end()}, {}, status};
    }
    static Response error(int status, std::string_view message) {
        return text("text/plain; charset=utf-8", message, status);
    }
};

using Handler = std::function<Response(const std::string&, Query)>;
void serve(const std::wstring& bind_ip, uint16_t port, const Handler& handle,
           const std::function<void(const std::string&)>& ready);
int run(int argc, wchar_t** argv);

} // namespace castlemist::web
