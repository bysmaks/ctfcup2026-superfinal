#pragma once

#include "arm_link.h"

#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace controller {

class GcodeError : public std::runtime_error {
public:
    explicit GcodeError(const std::string& what) : std::runtime_error(what) {}
};

class GcodeClient final : public ArmLink {
public:
    explicit GcodeClient(std::string addr) : addr_(std::move(addr)) {}

    std::vector<std::string> Command(const std::string& line) override;

private:
    void EnsureConnected();
    std::string ReadLine();
    void SendLine(const std::string& line);
    void Close();

    std::string addr_;
    int fd_ = -1;
    std::mutex mu_;
};

}
