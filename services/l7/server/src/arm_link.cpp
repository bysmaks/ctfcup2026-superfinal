#include "arm_link.h"

#include "gcode_client.h"

#include <cstdio>

namespace controller {

void ArmLink::RunLines(const char* data, std::size_t len) {
    std::size_t line_no = 0;
    std::size_t begin = 0;
    while (begin < len) {
        std::size_t end = begin;
        while (end < len && data[end] != '\n') {
            ++end;
        }
        ++line_no;
        const std::string raw(data + begin, end - begin);
        begin = end + 1;
        const std::size_t first = raw.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            continue;
        }
        const std::size_t last = raw.find_last_not_of(" \t\r\n");
        const std::string line = raw.substr(first, last - first + 1);
        if (line[0] == ';' || (line.front() == '(' && line.back() == ')')) {
            continue;
        }
        try {
            Command(line);
        } catch (const GcodeError& error) {
            throw GcodeError("line " + std::to_string(line_no) + ": " +
                             error.what());
        }
    }
}

}
