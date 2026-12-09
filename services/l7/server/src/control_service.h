

#pragma once

#include <grpcpp/grpcpp.h>

#include "controller/v1/controller.grpc.pb.h"
#include "arm_link.h"
#include "job_store.h"

namespace controller {

namespace cv1 = ::controller::v1;

class ControlService final : public cv1::Controller::Service {
public:
    ControlService(ArmLink& arm, JobStore& jobs) : arm_(arm), jobs_(jobs) {}

    grpc::Status GetStatus(grpc::ServerContext* context,
                           const cv1::GetStatusRequest* request,
                           cv1::ArmStatus* response) override;
    grpc::Status Move(grpc::ServerContext* context, const cv1::MoveRequest* request,
                      cv1::CommandResult* response) override;
    grpc::Status Home(grpc::ServerContext* context, const cv1::HomeRequest* request,
                      cv1::CommandResult* response) override;
    grpc::Status SetGripper(grpc::ServerContext* context,
                            const cv1::SetGripperRequest* request,
                            cv1::CommandResult* response) override;
    grpc::Status StopAll(grpc::ServerContext* context,
                         const cv1::StopAllRequest* request,
                         cv1::CommandResult* response) override;
    grpc::Status SubmitJob(grpc::ServerContext* context,
                           const cv1::SubmitJobRequest* request,
                           cv1::SubmitJobReply* response) override;
    grpc::Status RunJob(grpc::ServerContext* context,
                        const cv1::RunJobRequest* request,
                        cv1::CommandResult* response) override;
    grpc::Status LoadJobCard(grpc::ServerContext* context,
                             const cv1::LoadJobCardRequest* request,
                             cv1::JobCard* response) override;
    grpc::Status GetDiagnostics(grpc::ServerContext* context,
                                const cv1::GetDiagnosticsRequest* request,
                                cv1::Diagnostics* response) override;
    grpc::Status SetLed(grpc::ServerContext* context, const cv1::SetLedRequest* request,
                        cv1::CommandResult* response) override;

private:

    cv1::CommandResult ArmCommand(const std::string& line);
    grpc::Status RunJobLines(const Job& job, cv1::CommandResult* response);

    ArmLink& arm_;
    JobStore& jobs_;
};

}
