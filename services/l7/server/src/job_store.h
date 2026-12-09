

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace controller {

inline constexpr std::size_t kMaxJobs = 64;
inline constexpr std::size_t kMaxSlots = 256;
inline constexpr std::size_t kGcodeSlotSize = 4096;
inline constexpr std::uintptr_t kArenaBase = 0x0000300000000000ULL;

struct Job {
    char annotation[64];
    uint8_t* gcode_ptr;
    std::size_t gcode_len;
    uint64_t id;
    bool approved;
    bool used;
};

static_assert(offsetof(Job, gcode_ptr) == 64, "layout is part of the challenge");
static_assert(offsetof(Job, gcode_len) == 72, "layout is part of the challenge");

class JobStore {
public:
    JobStore();
    ~JobStore();

    JobStore(const JobStore&) = delete;
    JobStore& operator=(const JobStore&) = delete;

    struct Submission {
        bool accepted;
        std::string reason;
    };

    Submission Put(uint64_t id, const uint8_t* gcode, std::size_t len,
                   bool approved);

    Job* Find(uint64_t id);

    std::vector<Job> ListAll() const;

    std::uintptr_t arena_base() const { return arena_base_; }

private:
    Job jobs_[kMaxJobs]{};
    uint8_t* arena_ = nullptr;
    std::uintptr_t arena_base_ = 0;
    std::size_t next_slot_ = 0;
    mutable std::mutex mu_;
};

}
