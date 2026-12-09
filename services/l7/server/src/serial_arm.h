#pragma once

#include "arm_link.h"

#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

namespace controller {

class SerialArm final : public ArmLink {
public:
    SerialArm(std::string dev, int baud);

    void Connect() override;

    std::vector<std::string> Command(const std::string& line) override;

private:
    struct GcodeMove {
        std::string fw_axis;
        double degrees = 0;
        double steps_per_deg = 0;
        double vmax_deg_s = 0;
    };

    void EnsureOpen();
    std::string ReadLine(int timeout_s);
    void WriteLine(const std::string& line);
    std::vector<std::string> Transact(const std::string& cmd,
                                      const std::string& expect_prefix,
                                      int timeout_s);
    void Drain();
    void WaitBoardReady();
    void EnableAndSync();
    void ReadPos(const std::vector<std::string>& lines);
    void Close();
    std::string PosToGcode();
    void ApplyAxes(const std::string& args, bool relative);
    void Home();
    void HandleGcode(const std::string& line, std::vector<std::string>* out);

    std::string dev_;
    int baud_;
    int fd_ = -1;
    std::mutex mu_;
    bool absolute_ = true;
    double pos_[4] = {0, 0, 0, 0};
    double claw_ = 0;
};

}
