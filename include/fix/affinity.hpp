#pragma once
#include <cstdint>

#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace fix {

// Pin the calling thread to a specific logical core.
// Returns true on success.  Core numbering is 0-based.
inline bool pin_thread_to_core(int core_id) noexcept {
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core_id, &set);
    return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
#else
    (void)core_id;
    return false;
#endif
}

// Promote the calling thread to SCHED_FIFO at the given priority (1–99).
// Requires CAP_SYS_NICE or equivalent.  Returns false if unprivileged.
inline bool set_realtime_priority(int priority = 50) noexcept {
#ifdef __linux__
    sched_param p{priority};
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &p) == 0;
#else
    (void)priority;
    return false;
#endif
}

// Request the OS to keep CPU frequency at maximum for this process.
// Best-effort: works only if the 'performance' governor is writable.
// In CI this will return false — the caller must handle that gracefully.
inline bool request_performance_governor() noexcept {
#ifdef __linux__
    // Writing to cpufreq governor requires root on most distros.
    // We set the nice level to -20 as a portable approximation.
    return setpriority(PRIO_PROCESS, 0, -20) == 0;
#else
    return false;
#endif
}

} // namespace fix
