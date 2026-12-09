#include <grpcpp/ext/proto_server_reflection_plugin.h>
#include <grpcpp/grpcpp.h>
#include <signal.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

#include "control_service.h"
#include "gcode_client.h"
#include "job_store.h"
#include "maintenance_api.h"
#include "serial_arm.h"

namespace {

std::string EnvOr(const char* name, const std::string& fallback) {
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? value : fallback;
}

}

int main() {
    signal(SIGPIPE, SIG_IGN);

    const std::string listen_addr = EnvOr("CTRL_LISTEN", "0.0.0.0:50051");
    const std::string arm_addr = EnvOr("CTRL_ARM_ADDR", "127.0.0.1:9000");
    const int baud = std::stoi(EnvOr("CTRL_SERIAL_BAUD", "115200"));

    controller::JobStore jobs;

    const bool serial_mode = arm_addr.rfind("tcp://", 0) == 0 ||
                             (!arm_addr.empty() && arm_addr[0] == '/');
    static controller::SerialArm serial(arm_addr, baud);
    static controller::GcodeClient tcp(arm_addr);
    controller::ArmLink& arm = serial_mode
                                   ? static_cast<controller::ArmLink&>(serial)
                                   : static_cast<controller::ArmLink&>(tcp);

    try {
        arm.Connect();
    } catch (const std::exception& error) {
        std::cerr << "controllerd: " << error.what() << std::endl;
        return 1;
    }

    controller::ControlService control(arm, jobs);
    controller::MaintenanceApiService maintenance(arm, jobs);

    grpc::EnableDefaultHealthCheckService(true);
    grpc::reflection::InitProtoReflectionServerBuilderPlugin();
    grpc::ServerBuilder builder;
    builder.AddListeningPort(listen_addr, grpc::InsecureServerCredentials());
    builder.RegisterService(&control);
    builder.RegisterService(&maintenance);
    builder.SetMaxReceiveMessageSize(16 * 1024 * 1024);
    builder.SetMaxSendMessageSize(16 * 1024 * 1024);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    if (server == nullptr) {
        return 1;
    }
    server->Wait();
    return 0;
}
