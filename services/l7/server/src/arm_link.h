#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace controller {

class ArmLink {
public:
    virtual ~ArmLink() = default;

    virtual std::vector<std::string> Command(const std::string& line) = 0;

    virtual void RunLines(const char* data, std::size_t len);

    virtual void Connect() {}
};

}
