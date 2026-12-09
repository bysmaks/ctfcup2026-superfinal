#include "gcode_client.h"

#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace controller {
namespace {

constexpr int kIoTimeoutSec = 5;

std::string FullAddr(const std::string& addr, const std::string& fallback_port) {
    const std::size_t colon = addr.rfind(':');
    return colon == std::string::npos ? addr + ":" + fallback_port : addr;
}

}

void GcodeClient::Close() {
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
}

void GcodeClient::EnsureConnected() {
    if (fd_ != -1) {
        return;
    }
    const std::string full = FullAddr(addr_, "9000");
    const std::size_t colon = full.rfind(':');
    const std::string host = full.substr(0, colon);
    const std::string port = full.substr(colon + 1);

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (::getaddrinfo(host.c_str(), port.c_str(), &hints, &list) != 0 ||
        list == nullptr) {
        throw GcodeError("armd resolve failed: " + host);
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
        throw GcodeError("armd connect failed: " + full +
                         " (" + std::strerror(errno) + ")");
    }
    fd_ = fd;

    const std::string banner = ReadLine();
    if (banner.rfind(";", 0) != 0) {
        throw GcodeError("armd greeting unexpected: " + banner);
    }

    SendLine("M17");
    (void)ReadLine();
}

void GcodeClient::SendLine(const std::string& line) {
    const std::string payload = line + "\n";
    if (::send(fd_, payload.data(), payload.size(), 0) !=
        static_cast<ssize_t>(payload.size())) {
        throw GcodeError(std::string("armd send: ") + std::strerror(errno));
    }
}

std::string GcodeClient::ReadLine() {
    static constexpr char kEnd = '\n';
    std::string line;
    char byte = 0;
    while (true) {
        const ssize_t got = ::recv(fd_, &byte, 1, 0);
        if (got == 0) {
            throw GcodeError("armd closed connection");
        }
        if (got == -1) {
            throw GcodeError(std::string("armd recv: ") + std::strerror(errno));
        }
        if (byte == kEnd) {
            break;
        }
        line.push_back(byte);
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

std::vector<std::string> GcodeClient::Command(const std::string& line) {
    std::lock_guard<std::mutex> lock(mu_);

    for (int attempt = 0; attempt < 2; ++attempt) {
        try {
            EnsureConnected();
            const std::string payload = line + "\n";
            if (::send(fd_, payload.data(), payload.size(), 0) !=
                static_cast<ssize_t>(payload.size())) {
                throw GcodeError(std::string("armd send: ") + std::strerror(errno));
            }
            std::vector<std::string> reply;
            while (true) {
                std::string current = ReadLine();
                if (current == "ok") {
                    return reply;
                }
                if (current.rfind("error:", 0) == 0) {
                    throw GcodeError(current);
                }
                reply.push_back(std::move(current));
            }
        } catch (const GcodeError&) {
            Close();
            if (attempt == 1) {
                throw;
            }
        }
    }
    throw GcodeError("unreachable");
}

}
