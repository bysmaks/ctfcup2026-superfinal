#include "job_store.h"

#include <sys/mman.h>

#include <cstdio>

namespace controller {
namespace {

uint8_t* AllocArena(std::uintptr_t hint) {
    void* mapped = mmap(reinterpret_cast<void*>(hint), kMaxSlots * kGcodeSlotSize,
                        PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mapped == MAP_FAILED) {

        mapped = mmap(nullptr, kMaxSlots * kGcodeSlotSize, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapped == MAP_FAILED) {
            throw std::runtime_error("gcode arena mmap failed");
        }
    }
    return static_cast<uint8_t*>(mapped);
}

}

JobStore::JobStore() {
    arena_ = AllocArena(kArenaBase);
    arena_base_ = reinterpret_cast<std::uintptr_t>(arena_);
}

JobStore::~JobStore() { munmap(arena_, kMaxSlots * kGcodeSlotSize); }

JobStore::Submission JobStore::Put(uint64_t id, const uint8_t* gcode,
                                   std::size_t len, bool approved) {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& job : jobs_) {
        if (job.used && job.id == id) {
            return {false, "duplicate job id"};
        }
    }
    if (len > kGcodeSlotSize) {
        return {false, "gcode too large"};
    }
    const std::size_t slot = next_slot_ % kMaxSlots;
    uint8_t* buffer = arena_ + slot * kGcodeSlotSize;
    std::memcpy(buffer, gcode, len);

    Job* job = &jobs_[next_slot_ % kMaxJobs];
    job->annotation[0] = '\0';
    job->gcode_ptr = buffer;
    job->gcode_len = len;
    job->id = id;
    job->approved = approved;
    job->used = true;
    ++next_slot_;
    return {approved, approved ? "accepted" : "rejected by safety validator"};
}

Job* JobStore::Find(uint64_t id) {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& job : jobs_) {
        if (job.used && job.id == id) {
            return &job;
        }
    }
    return nullptr;
}

std::vector<Job> JobStore::ListAll() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Job> out;
    out.reserve(kMaxJobs);
    for (const auto& job : jobs_) {
        if (job.used) {
            out.push_back(job);
        }
    }
    return out;
}

}
