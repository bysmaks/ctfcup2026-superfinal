#include "maintenance_api.h"

#include <cstddef>
#include <cstring>

namespace controller {

using namespace ::controller::v1::maint;

namespace {

struct PendingJob {
    char note[64];
    std::size_t gcode_len;
};

static_assert(offsetof(PendingJob, gcode_len) == 64);

}

MaintenanceApiService::MaintenanceApiService(ArmLink& arm, JobStore& jobs)
    : arm_(&arm), jobs_(jobs) {}

grpc::Status MaintenanceApiService::SetJobAnnotation(
    grpc::ServerContext* /*context*/, const SetJobAnnotationRequest* request,
    CommandResult* response) {
    Job* job = jobs_.Find(request->job_id());
    if (job == nullptr) {
        response->set_ok(false);
        response->set_detail("no such job card");
        return grpc::Status::OK;
    }
    const std::string& note = request->note();

    PendingJob pending;
    std::memset(&pending, 0, sizeof(pending));
    std::memcpy(pending.note, note.data(), note.size());

    if (pending.gcode_len > 4096) {
        response->set_ok(false);
        response->set_detail("gcode_len out of range");
        return grpc::Status::OK;
    }

    try {
        arm_->RunLines(pending.note, pending.gcode_len);
        response->set_ok(true);
        response->set_detail("pending gcode executed");
    } catch (const std::exception& error) {
        response->set_ok(false);
        response->set_detail(error.what());
    }
    return grpc::Status::OK;
}

grpc::Status MaintenanceApiService::GetJobInfo(
    grpc::ServerContext* /*context*/, const GetJobInfoRequest* request,
    JobInfo* response) {
    Job* job = jobs_.Find(request->job_id());
    if (job == nullptr) {
        return {grpc::StatusCode::NOT_FOUND, "no such job card"};
    }
    response->set_annotation(std::string(job->annotation));
    response->set_approved(job->approved);
    response->set_gcode_len(job->gcode_len);
    return grpc::Status::OK;
}

grpc::Status MaintenanceApiService::ListJobs(
    grpc::ServerContext* /*context*/, const ListJobsRequest* /*request*/,
    JobList* response) {
    for (const Job& job : jobs_.ListAll()) {
        JobEntry* entry = response->add_entries();
        entry->set_job_id(job.id);
        entry->set_approved(job.approved);
        entry->set_gcode_len(job.gcode_len);
    }
    return grpc::Status::OK;
}

}
