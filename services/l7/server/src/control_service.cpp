#include "control_service.h"

#include <cmath>
#include <cstdio>
#include <optional>
#include <sstream>

#include "http_fetcher.h"
#include "validator.h"

namespace controller {
namespace {

using namespace ::controller::v1;

constexpr double kMinGripperPercent = 20.0;

std::string AxisArg(char letter, double value) {
    std::ostringstream out;
    out << letter << value;
    return out.str();
}

bool ParsePosition(const std::string& line, ArmStatus* status) {
    const double kUnset = -1000.0;
    double base = kUnset, shoulder = kUnset, elbow = kUnset, wrist = kUnset;
    double claw = kUnset;
    std::sscanf(line.c_str(), "X:%lf A:%lf Z:%lf Y:%lf CLAW:%lf", &base,
                &shoulder, &elbow, &wrist, &claw);
    if (base == kUnset || claw == kUnset) {
        return false;
    }
    status->set_base_deg(base);
    status->set_shoulder_deg(shoulder);
    status->set_elbow_deg(elbow);
    status->set_wrist_deg(wrist);
    status->set_claw_percent(claw);
    return true;
}

const std::vector<std::string>& DiagnosticLines() {
    static const std::vector<std::string> kLines = {
        "fw 1.4.2, build 20260119, uptime 13d 07h",
        "joint A encoder drift -0.3 deg (within tolerance)",
        "gripper interlock: remote close disabled by policy",
        "card storage: 2 of 64 slots used",
        "card loader: http://localhost:8000/",
        "aux link 9000: last handshake ok",
    };
    return kLines;
}

}

CommandResult ControlService::ArmCommand(const std::string& line) {
    CommandResult result;
    try {
        arm_.Command(line);
        result.set_ok(true);
        result.set_detail(line);
    } catch (const std::exception& error) {
        result.set_ok(false);
        result.set_detail(error.what());
    }
    return result;
}

grpc::Status ControlService::GetStatus(grpc::ServerContext* /*context*/,
                                       const GetStatusRequest* /*request*/,
                                       ArmStatus* response) {
    try {
        const auto reply = arm_.Command("M114");
        if (reply.empty() || !ParsePosition(reply.front(), response)) {
            return {grpc::StatusCode::UNAVAILABLE, "arm position unreadable"};
        }
        return grpc::Status::OK;
    } catch (const std::exception& error) {
        return {grpc::StatusCode::UNAVAILABLE, error.what()};
    }
}

grpc::Status ControlService::Move(grpc::ServerContext* /*context*/,
                                  const MoveRequest* request,
                                  CommandResult* response) {
    const std::pair<char, std::optional<double>> axes[] = {
        {'X', request->has_base_deg() ? std::optional{request->base_deg()} : std::nullopt},
        {'A', request->has_shoulder_deg() ? std::optional{request->shoulder_deg()} : std::nullopt},
        {'Z', request->has_elbow_deg() ? std::optional{request->elbow_deg()} : std::nullopt},
        {'Y', request->has_wrist_deg() ? std::optional{request->wrist_deg()} : std::nullopt},
    };
    std::string args;
    bool any = false;
    for (const auto& [letter, value] : axes) {
        if (!value.has_value()) {
            continue;
        }
        if (letter != 'X') {
            response->set_ok(false);
            response->set_detail(std::string("axis ") + letter +
                                 " locked: base rotation only");
            return grpc::Status::OK;
        }
        if (std::fabs(*value) > kSoftAngleLimitDeg) {
            response->set_ok(false);
            response->set_detail(std::string("axis ") + letter +
                                 " exceeds soft limit");
            return grpc::Status::OK;
        }
        args += " " + AxisArg(letter, *value);
        any = true;
    }
    if (!any) {
        response->set_ok(false);
        response->set_detail("no axes given");
        return grpc::Status::OK;
    }
    *response = ArmCommand(request->relative() ? "G91" : "G90");
    if (response->ok()) {
        *response = ArmCommand("G0" + args);
    }
    return grpc::Status::OK;
}

grpc::Status ControlService::Home(grpc::ServerContext* /*context*/,
                                  const HomeRequest* /*request*/,
                                  CommandResult* response) {
    *response = ArmCommand("G28");
    return grpc::Status::OK;
}

grpc::Status ControlService::SetGripper(grpc::ServerContext* /*context*/,
                                        const SetGripperRequest* request,
                                        CommandResult* response) {
    const double percent = request->percent();
    if (percent < 0.0 || percent > 100.0) {
        response->set_ok(false);
        response->set_detail("percent out of range");
        return grpc::Status::OK;
    }
    if (percent < kMinGripperPercent) {
        response->set_ok(false);
        response->set_detail(
            "blocked: close below " +
            std::to_string(static_cast<int>(kMinGripperPercent)) +
            "% requires on-site maintenance");
        return grpc::Status::OK;
    }
    *response = ArmCommand("M3");
    return grpc::Status::OK;
}

grpc::Status ControlService::StopAll(grpc::ServerContext* /*context*/,
                                     const StopAllRequest* /*request*/,
                                     CommandResult* response) {
    *response = ArmCommand("M112");
    return grpc::Status::OK;
}

grpc::Status ControlService::SubmitJob(grpc::ServerContext* /*context*/,
                                       const SubmitJobRequest* request,
                                       SubmitJobReply* response) {
    const std::string gcode(request->gcode().begin(), request->gcode().end());
    const Validation verdict = ValidateGcode(gcode);
    const JobStore::Submission submission =
        jobs_.Put(request->job_id(),
                  reinterpret_cast<const uint8_t*>(gcode.data()), gcode.size(),
                  verdict.ok);
    response->set_accepted(submission.accepted);
    response->set_reason(submission.reason);
    return grpc::Status::OK;
}

grpc::Status ControlService::RunJobLines(const Job& job,
                                         CommandResult* response) {
    try {
        arm_.RunLines(reinterpret_cast<const char*>(job.gcode_ptr), job.gcode_len);
        response->set_ok(true);
        response->set_detail("card executed");
    } catch (const std::exception& error) {
        response->set_ok(false);
        response->set_detail(error.what());
    }
    return grpc::Status::OK;
}

grpc::Status ControlService::RunJob(grpc::ServerContext* /*context*/,
                                    const RunJobRequest* request,
                                    CommandResult* response) {
    Job* job = jobs_.Find(request->job_id());
    if (job == nullptr) {
        response->set_ok(false);
        response->set_detail("no such job card");
        return grpc::Status::OK;
    }
    if (!job->approved) {
        response->set_ok(false);
        response->set_detail("card rejected by command blocker");
        return grpc::Status::OK;
    }
    return RunJobLines(*job, response);
}

grpc::Status ControlService::LoadJobCard(grpc::ServerContext* /*context*/,
                                         const LoadJobCardRequest* request,
                                         JobCard* response) {
    const std::string& url = request->card_url();

    for (unsigned char c : url) {
        if (c < 0x20 || c == 0x7f) {
            return {grpc::StatusCode::INVALID_ARGUMENT,
                    "invalid characters in card_url"};
        }
    }

    UrlParts parts;
    FetchResult fetched;
    try {
        parts = ParseUrl(url);
        fetched = HttpGet(parts);
    } catch (const std::exception& error) {
        return {grpc::StatusCode::UNAVAILABLE, error.what()};
    }
    if (fetched.status < 200 || fetched.status >= 300) {
        return {grpc::StatusCode::UNAVAILABLE,
                "file server replied " + std::to_string(fetched.status)};
    }
    response->set_name(parts.path);
    response->set_raw(fetched.body.data(), fetched.body.size());
    return grpc::Status::OK;
}

grpc::Status ControlService::GetDiagnostics(
    grpc::ServerContext* /*context*/, const GetDiagnosticsRequest* /*request*/,
    Diagnostics* response) {
    for (const std::string& line : DiagnosticLines()) {
        response->add_lines(line);
    }
    return grpc::Status::OK;
}

grpc::Status ControlService::SetLed(grpc::ServerContext* /*context*/,
                                    const SetLedRequest* request,
                                    CommandResult* response) {
    const std::string& color = request->color();
    if (color != "red" && color != "amber" && color != "green") {
        response->set_ok(false);
        response->set_detail("color must be red|amber|green");
        return grpc::Status::OK;
    }
    response->set_ok(true);
    response->set_detail("led set to " + color);
    return grpc::Status::OK;
}

}
