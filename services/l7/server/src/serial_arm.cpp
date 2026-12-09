#include "serial_arm.h"

#include "gcode_client.h"

#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#include <cmath>
#include <charconv>
#include <cerrno>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <thread>

namespace controller {
namespace {

constexpr int kMicrosteps = 1600;
constexpr int kIoTimeoutSec = 6;
constexpr int kConnectAttempts = 5;
constexpr int kConnectRetrySec = 2;
constexpr int kBootMaxSec = 8;
constexpr double kSpeedUnit = 10.0;
constexpr double kSpeedMax = 4000.0;
constexpr double kAccelUnit = 20.0;
constexpr double kAccelSteps = 600.0;
constexpr double kClawOpen = 100.0;
constexpr double kClawClosed = 0.0;

struct AxisSpec {
    const char* fw_name;
    double gear;
    bool invert;
    double vmax_deg_s;
};

constexpr AxisSpec kAxes[4] = {
    {"X", 1.0, false, 30.0},
    {"A", 15.0, true, 15.0},
    {"Y", 15.714, true, 15.0},
    {"Z", 1.0, true, 60.0},
};

int LogicalIndex(char gcode_axis) {
    switch (gcode_axis) {
    case 'X': return 0;
    case 'A': return 1;
    case 'Z': return 2;
    case 'Y': return 3;
    }
    return -1;
}

double DegreesToSteps(int logical, double deg) {
    const AxisSpec& spec = kAxes[logical];
    double steps = deg * kMicrosteps * spec.gear / 360.0;
    return spec.invert ? -steps : steps;
}

double StepsToDegrees(int logical, double steps) {
    const AxisSpec& spec = kAxes[logical];
    double deg = steps * 360.0 / (kMicrosteps * spec.gear);
    return spec.invert ? -deg : deg;
}

std::vector<std::string> SplitArgs(const std::string& args) {
    std::vector<std::string> out;
    std::size_t begin = 0;
    while (begin < args.size()) {
        while (begin < args.size() && args[begin] == ' ') ++begin;
        std::size_t end = begin;
        while (end < args.size() && args[end] != ' ') ++end;
        if (end > begin) out.push_back(args.substr(begin, end - begin));
        begin = end;
    }
    return out;
}

}

SerialArm::SerialArm(std::string dev, int baud) : dev_(std::move(dev)), baud_(baud) {}

void SerialArm::EnsureOpen() {
    if (fd_ != -1) {
        return;
    }
    if (dev_.rfind("tcp://", 0) == 0) {
        const std::string target = dev_.substr(6);
        const std::size_t colon = target.rfind(':');
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* list = nullptr;
        if (::getaddrinfo(target.substr(0, colon).c_str(),
                          target.substr(colon + 1).c_str(), &hints,
                          &list) != 0 || list == nullptr) {
            throw GcodeError("serial-tcp resolve failed: " + target);
        }
        for (addrinfo* it = list; it != nullptr; it = it->ai_next) {
            fd_ = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
            if (fd_ == -1) {
                continue;
            }
            timeval tv{0, 200000};
            ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (::connect(fd_, it->ai_addr, it->ai_addrlen) == 0) {
                break;
            }
            ::close(fd_);
            fd_ = -1;
        }
        ::freeaddrinfo(list);
        if (fd_ == -1) {
            throw GcodeError("serial-tcp connect failed: " + target);
        }
        EnableAndSync();
        return;
    }

    fd_ = ::open(dev_.c_str(), O_RDWR | O_NOCTTY);
    if (fd_ == -1) {
        throw GcodeError("serial open " + dev_ + ": " + std::strerror(errno));
    }
    termios tty{};
    if (::tcgetattr(fd_, &tty) != 0) {
        throw GcodeError("serial tcgetattr failed");
    }
    speed_t speed = baud_ == 9600 ? B9600 : B115200;
    ::cfsetispeed(&tty, speed);
    ::cfsetospeed(&tty, speed);
    tty.c_cflag |= CLOCAL | CREAD;
    tty.c_cflag &= ~static_cast<unsigned>(PARENB | CSTOPB | CSIZE);
    tty.c_cflag |= CS8;
    tty.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
    tty.c_iflag &= ~(IXON | IXOFF | IXANY | INLCR | ICRNL);
    tty.c_oflag &= ~OPOST;
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 1;
    if (::tcsetattr(fd_, TCSANOW, &tty) != 0) {
        throw GcodeError("serial tcsetattr " + dev_ + ": " + std::strerror(errno));
    }

    WaitBoardReady();
    EnableAndSync();
}

void SerialArm::Close() {
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
}

void SerialArm::Connect() {
    std::lock_guard<std::mutex> lock(mu_);
    for (int attempt = 0; attempt < kConnectAttempts; ++attempt) {
        try {
            EnsureOpen();
            return;
        } catch (const GcodeError&) {
            Close();
            if (attempt + 1 < kConnectAttempts) {
                std::this_thread::sleep_for(std::chrono::seconds(kConnectRetrySec));
            }
        }
    }
    throw GcodeError("arm link: " + dev_ + " not responding after boot");
}

void SerialArm::WaitBoardReady() {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(kBootMaxSec);
    while (std::chrono::steady_clock::now() < deadline) {
        try {
            Transact("PING", "PONG", 1);
            return;
        } catch (const GcodeError&) {
        }
    }
    throw GcodeError("arm board: no PONG within " + std::to_string(kBootMaxSec) + "s");
}

std::string SerialArm::ReadLine(int timeout_s) {
    std::string line;
    const int budget_ds = timeout_s * 10;
    int idle_ds = 0;
    char byte = 0;
    while (idle_ds < budget_ds) {
        const ssize_t got = ::read(fd_, &byte, 1);
        if (got == 1) {
            idle_ds = 0;
            if (byte == '\n') {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                return line;
            }
            if (byte != '\r') line.push_back(byte);
            continue;
        }
        ++idle_ds;
    }
    throw GcodeError("serial idle");
}

void SerialArm::WriteLine(const std::string& line) {
    const std::string payload = line + "\n";
    const ssize_t wrote = ::write(fd_, payload.data(), payload.size());
    if (wrote != static_cast<ssize_t>(payload.size())) {
        throw GcodeError(std::string("serial write: ") + std::strerror(errno));
    }
}

void SerialArm::Drain() {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(500);
    char byte = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        if (::read(fd_, &byte, 1) == 1) {
            continue;
        }
    }
}

std::vector<std::string> SerialArm::Transact(const std::string& cmd,
                                             const std::string& expect_prefix,
                                             int timeout_s) {
    WriteLine(cmd);
    std::vector<std::string> collected;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(timeout_s);
    while (std::chrono::steady_clock::now() < deadline) {
        std::string line;
        try {
            line = ReadLine(1);
        } catch (const GcodeError&) {
            continue;
        }
        if (line.rfind("ERR ", 0) == 0) {
            throw GcodeError(line);
        }
        if (line.rfind("ALARM", 0) == 0) {
            throw GcodeError(line);
        }
        if (line.rfind(expect_prefix, 0) == 0) {
            collected.push_back(std::move(line));
            return collected;
        }
        collected.push_back(std::move(line));
    }
    throw GcodeError("serial timeout waiting '" + expect_prefix + "' for: " + cmd);
}

std::string SpeedArg(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << value;
    return out.str();
}

std::string SerialSpeedCmd(const AxisSpec& spec) {
    const double stepsPerSec = spec.vmax_deg_s * kMicrosteps * spec.gear / 360.0;
    const double capped = std::min(stepsPerSec, kSpeedMax);
    return "SET SPEED " + std::string(spec.fw_name) + " " +
           SpeedArg(capped / kSpeedUnit);
}

void SerialArm::ReadPos(const std::vector<std::string>& lines) {
    for (const std::string& line : lines) {
        if (line.rfind("POS ", 0) != 0) {
            continue;
        }
        std::istringstream in(line.substr(4));
        std::string axis;
        double steps = 0;
        while (in >> axis >> steps) {
            if (axis == "CLAW") {
                claw_ = steps;
                continue;
            }
            const int logical = LogicalIndex(axis[0]);
            if (logical >= 0) {
                pos_[logical] = StepsToDegrees(logical, steps);
            }
        }
        return;
    }
    throw GcodeError("arm status: no POS line");
}

void SerialArm::EnableAndSync() {
    Transact("ENABLE ALL", "OK DRIVERS_ENABLED", 3);
    Transact("SET ACCEL ALL " + SpeedArg(kAccelSteps / kAccelUnit), "OK", 3);
    ReadPos(Transact("STATUS", "POS ", 3));
}

std::string SerialArm::PosToGcode() {
    std::ostringstream out;
    out << "X:" << pos_[0] << " A:" << pos_[1] << " Z:" << pos_[2]
        << " Y:" << pos_[3] << " CLAW:" << claw_;
    return out.str();
}

void SerialArm::ApplyAxes(const std::string& args, bool relative) {
    for (const std::string& token : SplitArgs(args)) {
        const char letter = token[0];
        double deg = 0;
        auto parsed = std::from_chars(token.data() + 1, token.data() + token.size(), deg);
        if (parsed.ec != std::errc()) {
            throw GcodeError("bad axis token " + token);
        }
        const int logical = LogicalIndex(letter);
        if (logical < 0) {
            throw GcodeError("unknown axis " + std::string(1, letter));
        }
        const AxisSpec& spec = kAxes[logical];
        if (std::fabs(deg) > 90.0) {
            throw GcodeError("axis exceeds soft limit");
        }
        const double target = relative ? pos_[logical] + deg : deg;
        const double delta_deg = target - pos_[logical];
        if (std::fabs(delta_deg) < 0.01) {
            continue;
        }
        const long steps = relative ? static_cast<long>(DegreesToSteps(logical, delta_deg))
                                    : static_cast<long>(DegreesToSteps(logical, target));
        const long delta_steps = relative ? steps
                                          : static_cast<long>(DegreesToSteps(logical, delta_deg));

        Transact(SerialSpeedCmd(spec), "OK", 3);

        std::ostringstream move_cmd;
        move_cmd << (relative ? "MOVE " : "MOVETO ") << spec.fw_name << " " << steps;
        const double steps_per_sec =
            std::min(spec.vmax_deg_s * kMicrosteps * spec.gear / 360.0, kSpeedMax);
        const double motion_s =
            std::fabs(static_cast<double>(delta_steps)) / steps_per_sec;
        const int timeout_s = static_cast<int>(motion_s) + 10;
        Transact(move_cmd.str(), "OK MOVE_DONE", timeout_s);
        pos_[logical] = target;
    }
}

void SerialArm::Home() {
    for (int logical = 0; logical < 4; ++logical) {
        const AxisSpec& spec = kAxes[logical];
        Transact(SerialSpeedCmd(spec), "OK", 3);
        std::ostringstream move_cmd;
        move_cmd << "MOVETO " << spec.fw_name << " 0";
        Transact(move_cmd.str(), "OK MOVE_DONE", 60);
        pos_[logical] = 0;
    }
}

void SerialArm::HandleGcode(const std::string& line, std::vector<std::string>* out) {
    std::istringstream in(line);
    std::string code, args;
    in >> code >> std::ws;
    std::getline(in, args);

    if (code == "M114") {
        ReadPos(Transact("STATUS", "POS ", 3));
        out->push_back(PosToGcode());
        return;
    }
    if (code == "G90") {
        absolute_ = true;
        return;
    }
    if (code == "G91") {
        absolute_ = false;
        return;
    }
    if (code == "G0" || code == "G1") {
        ApplyAxes(args, !absolute_);
        return;
    }
    if (code == "G28") {
        Home();
        return;
    }
    if (code == "G4") {
        double ms = 0;
        std::istringstream pa(args);
        std::string p, val;
        pa >> p >> val;
        if (p == "P") ms = std::stod(val);
        std::this_thread::sleep_for(
            std::chrono::milliseconds(static_cast<long long>(ms)));
        return;
    }
    if (code == "M3") {
        Transact("CLAW 100", "OK CLAW", 3);
        claw_ = 100;
        return;
    }
    if (code == "M5") {
        Transact("CLAW 0", "OK CLAW", 3);
        claw_ = 0;
        return;
    }
    if (code == "M112") {
        Transact("STOP ALL", "OK STOPPED", 3);
        return;
    }
    if (code == "M17") {
        Transact("ENABLE ALL", "OK DRIVERS_ENABLED", 3);
        return;
    }
    if (code == "M18") {
        Transact("DISABLE ALL", "OK DRIVERS_DISABLED", 3);
        return;
    }
    throw GcodeError("unsupported gcode " + code);
}

std::vector<std::string> SerialArm::Command(const std::string& line) {
    std::lock_guard<std::mutex> lock(mu_);
    for (int attempt = 0; attempt < 2; ++attempt) {
        try {
            EnsureOpen();
            std::vector<std::string> out;
            HandleGcode(line, &out);
            return out;
        } catch (const GcodeError&) {
            Close();
            if (attempt == 1) {
                throw;
            }
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    throw GcodeError("unreachable");
}

}
