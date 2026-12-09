#include "validator.h"

#include <cctype>
#include <cmath>
#include <charconv>
#include <map>
#include <vector>

namespace controller {
namespace {

std::string Trim(const std::string& text) {
    std::size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    std::size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

std::vector<std::string> SplitLines(const std::string& gcode) {
    std::vector<std::string> lines;
    std::size_t begin = 0;
    while (begin <= gcode.size() && lines.size() <= kMaxGcodeLines) {
        std::size_t end = gcode.find('\n', begin);
        if (end == std::string::npos) {
            lines.push_back(Trim(gcode.substr(begin)));
            break;
        }
        lines.push_back(Trim(gcode.substr(begin, end - begin)));
        begin = end + 1;
    }
    return lines;
}

bool ParseLine(const std::string& line, std::string* code,
               std::map<char, double>* args) {
    std::size_t pos = 0;
    while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) {
        ++pos;
    }
    std::size_t word_end = pos;
    while (word_end < line.size() && !std::isspace(static_cast<unsigned char>(line[word_end]))) {
        ++word_end;
    }
    if (word_end == pos) {
        return false;
    }
    *code = line.substr(pos, word_end - pos);
    for (std::size_t i = word_end; i < line.size();) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        const char letter = line[i];
        ++i;
        std::size_t num_begin = i;
        while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
        }
        double value = 0.0;
        const char* first = line.data() + num_begin;
        const char* last = line.data() + i;
        auto result = std::from_chars(first, last, value);
        if (result.ec != std::errc() || result.ptr != last || num_begin == i) {
            return false;
        }
        (*args)[letter] = value;
    }
    return true;
}

bool IsAxisLetter(char letter) {
    return letter == 'X' || letter == 'A' || letter == 'Z' || letter == 'Y';
}

Validation Reject(std::size_t line_no, const std::string& why) {
    return {false, "line " + std::to_string(line_no) + ": " + why};
}

}

Validation ValidateGcode(const std::string& gcode) {
    const auto lines = SplitLines(gcode);
    if (lines.size() > kMaxGcodeLines) {
        return {false, "too many lines"};
    }
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        if (line.empty() || line[0] == ';' ||
            (line.front() == '(' && line.back() == ')')) {
            continue;
        }
        std::string code;
        std::map<char, double> args;
        if (!ParseLine(line, &code, &args)) {
            return Reject(i + 1, "cannot parse command");
        }
        if (code == "M5") {
            return Reject(i + 1, "gripper close is disabled remotely");
        }
        if (code == "G28" || code == "M112" || code == "M17" || code == "M18" ||
            code == "M114" || code == "M114.1") {
            return Reject(i + 1, "command " + code + " requires maintenance mode");
        }
        if (code == "G0" || code == "G1") {
            for (const auto& [letter, value] : args) {
                if (!IsAxisLetter(letter)) {
                    return Reject(i + 1, std::string("unexpected arg ") + letter);
                }
                if (letter != 'X') {
                    return Reject(i + 1, "axis " + std::string(1, letter) +
                                              " locked: base rotation only");
                }
                if (std::fabs(value) > kSoftAngleLimitDeg) {
                    return Reject(i + 1, "axis " + std::string(1, letter) +
                                              " exceeds soft limit");
                }
            }
            continue;
        }
        if (code == "G4") {
            if (args.size() != 1 || args.count('P') != 1 ||
                args.at('P') < 0.0 || args.at('P') > kMaxDwellMs) {
                return Reject(i + 1, "bad dwell");
            }
            continue;
        }
        if (code == "G90" || code == "G91" || code == "G92" || code == "M3") {
            if (!args.empty()) {
                return Reject(i + 1, "command " + code + " takes no args");
            }
            continue;
        }
        return Reject(i + 1, "unknown command " + code);
    }
    return {true, "accepted"};
}

}
