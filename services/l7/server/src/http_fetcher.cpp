#include "http_fetcher.h"

#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cctype>
#include <arpa/inet.h>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace controller {
namespace {

constexpr int kIoTimeoutSec = 5;
constexpr std::size_t kMaxBodyBytes = 8u << 20;

int ConnectTcp(const std::string& host, const std::string& port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (::getaddrinfo(host.c_str(), port.c_str(), &hints, &list) != 0 ||
        list == nullptr) {
        throw std::runtime_error("fetch failed: dns");
    }
    int fd = -1;
    for (addrinfo* it = list; it != nullptr; it = it->ai_next) {
        fd = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd == -1) {
            continue;
        }
        timeval tv{kIoTimeoutSec, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (::connect(fd, it->ai_addr, it->ai_addrlen) == 0) {
            break;
        }
        ::close(fd);
        fd = -1;
    }
    ::freeaddrinfo(list);
    if (fd == -1) {

        throw std::runtime_error("fetch failed: " +
                                 std::string(std::strerror(errno)));
    }
    return fd;
}

std::string RecvAll(int fd, std::size_t limit) {
    std::string data;
    char buffer[4096];
    while (data.size() < limit) {
        const ssize_t got = ::recv(fd, buffer, sizeof(buffer), 0);
        if (got == 0) {
            break;
        }
        if (got == -1) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            throw std::runtime_error("fetch failed: recv " +
                                     std::string(std::strerror(errno)));
        }
        data.append(buffer, static_cast<std::size_t>(got));
    }
    return data;
}

std::vector<uint8_t> Dechunk(const std::string& body) {
    std::vector<uint8_t> out;
    std::size_t pos = 0;
    while (pos < body.size()) {
        const std::size_t eol = body.find("\r\n", pos);
        if (eol == std::string::npos) {
            break;
        }
        std::size_t size = 0;
        const char* first = body.data() + pos;
        auto parsed = std::from_chars(first, body.data() + eol, size, 16);
        if (parsed.ec != std::errc() || size == 0) {
            break;
        }
        pos = eol + 2;
        if (pos + size > body.size()) {
            break;
        }
        out.insert(out.end(), body.begin() + static_cast<long>(pos),
                   body.begin() + static_cast<long>(pos + size));
        pos += size + 2;
    }
    return out;
}

}

UrlParts ParseUrl(const std::string& url) {
    const std::string scheme = "http://";
    if (url.rfind(scheme, 0) != 0) {
        throw std::runtime_error("fetch failed: only http supported");
    }
    const std::string rest = url.substr(scheme.size());
    const std::size_t slash = rest.find('/');
    const std::string authority =
        slash == std::string::npos ? rest : rest.substr(0, slash);
    const std::string path =
        slash == std::string::npos ? "/" : rest.substr(slash);
    const std::size_t colon = authority.rfind(':');
    if (colon == std::string::npos || colon == 0 ||
        colon == authority.size() - 1) {
        return {authority, "80", path};
    }
    return {authority.substr(0, colon), authority.substr(colon + 1), path};
}

FetchResult HttpGet(const UrlParts& parts) {
    int fd = ConnectTcp(parts.host, parts.port);
    std::string request = "GET " + parts.path + " HTTP/1.1\r\n"
                          "Host: " + parts.host + "\r\n"
                          "User-Agent: controllerd/1.0\r\n"
                          "Accept: */*\r\n"
                          "Connection: close\r\n\r\n";
    if (::send(fd, request.data(), request.size(), 0) <= 0) {
        ::close(fd);
        throw std::runtime_error("fetch failed: send");
    }
    const std::string raw = RecvAll(fd, kMaxBodyBytes * 2);
    ::close(fd);

    const std::size_t header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos) {
        throw std::runtime_error("fetch failed: bad response");
    }
    const std::string head = raw.substr(0, header_end);
    const std::string body = raw.substr(header_end + 4);

    FetchResult result;
    if (head.rfind("HTTP/", 0) == 0) {
        const std::size_t sp = head.find(' ');
        result.status = std::strtol(head.c_str() + sp + 1, nullptr, 10);
    }
    std::string lower_head;
    lower_head.reserve(head.size());
    for (char c : head) {
        lower_head.push_back(
            static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (lower_head.find("transfer-encoding: chunked") != std::string::npos) {
        result.body = Dechunk(body);
    } else {
        result.body.assign(body.begin(), body.end());
    }
    if (result.body.size() > kMaxBodyBytes) {
        result.body.resize(kMaxBodyBytes);
    }
    return result;
}

}
