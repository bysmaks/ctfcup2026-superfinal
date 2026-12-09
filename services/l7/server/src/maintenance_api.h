

#pragma once

#include <grpcpp/grpcpp.h>

#include "controller/v1/maintenance.grpc.pb.h"
#include "arm_link.h"
#include "job_store.h"

namespace controller {

namespace cm = ::controller::v1::maint;

class MaintenanceApiService final : public cm::MaintenanceApi::Service {
public:
    MaintenanceApiService(ArmLink& arm, JobStore& jobs);

    grpc::Status SetJobAnnotation(grpc::ServerContext* context,
                                  const cm::SetJobAnnotationRequest* request,
                                  cm::CommandResult* response) override;
    grpc::Status GetJobInfo(grpc::ServerContext* context,
                            const cm::GetJobInfoRequest* request,
                            cm::JobInfo* response) override;
    grpc::Status ListJobs(grpc::ServerContext* context,
                          const cm::ListJobsRequest* request,
                          cm::JobList* response) override;

private:
    ArmLink* arm_;
    JobStore& jobs_;
};

}
