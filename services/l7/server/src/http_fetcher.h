

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace controller {

struct FetchResult {
    long status = 0;
    std::vector<uint8_t> body;
};

struct UrlParts {
    std::string host;
    std::string port;
    std::string path;
};

UrlParts ParseUrl(const std::string& url);

FetchResult HttpGet(const UrlParts& parts);

}
