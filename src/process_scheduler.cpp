#include "process_scheduler.hpp"

#include <spdlog/spdlog.h>

#include <sys/sysctl.h>
#include <sys/resource.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>

#include <algorithm>

namespace thermaldebt {

ProcessScheduler::ProcessScheduler(const RuntimeConfig& config)
    : config_(config)
    , last_refresh_(std::chrono::steady_clock::now()) {}

ProcessScheduler::~ProcessScheduler() {
    restore_all_priorities();
}

std::vector<ProcessInfo> ProcessScheduler::enumerate_processes() const {
    std::vector<ProcessInfo> result;
    
    // Get list of all PIDs
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0};
    size_t size = 0;
    
    if (sysctl(mib, 4, nullptr, &size, nullptr, 0) < 0) {
        spdlog::warn("Failed to get process list size: {}", strerror(errno));
        return result;
    }
    
    std::vector<kinfo_proc> procs(size / sizeof(kinfo_proc));
    if (sysctl(mib, 4, procs.data(), &size, nullptr, 0) < 0) {
        spdlog::warn("Failed to get process list: {}", strerror(errno));
        return result;
    }
    
    size_t num_procs = size / sizeof(kinfo_proc);
    result.reserve(num_procs);
    
    for (size_t i = 0; i < num_procs; ++i) {
        ProcessInfo info;
        info.pid = procs[i].kp_proc.p_pid;
        info.name = procs[i].kp_proc.p_comm;
        info.nice_value = procs[i].kp_proc.p_nice;
        info.original_nice = info.nice_value;
        info.is_mitigated = false;
        
        // Get CPU time
        info.cpu_time_us = get_process_cpu_time(info.pid);
        
        result.push_back(info);
    }
    
    return result;
}

uint64_t ProcessScheduler::get_process_cpu_time(pid_t pid) const {
    struct proc_taskinfo task_info;
    int ret = proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &task_info, sizeof(task_info));
    
    if (ret <= 0) {
        return 0;
    }
    
    // Return total CPU time in microseconds
    return (task_info.pti_total_user + task_info.pti_total_system) / 1000;
}

void ProcessScheduler::calculate_cpu_percentages() {
    auto now = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration<double>(now - last_refresh_).count();
    
    if (elapsed < 0.01) {
        return;  // Too soon to calculate meaningful percentages
    }
    
    for (auto& proc : processes_) {
        auto prev_it = prev_cpu_times_.find(proc.pid);
        if (prev_it != prev_cpu_times_.end()) {
            uint64_t cpu_delta = proc.cpu_time_us - prev_it->second;
            // Convert to percentage (cpu_delta is in microseconds)
            proc.cpu_percent = (static_cast<double>(cpu_delta) / (elapsed * 1e6)) * 100.0;
            proc.cpu_percent = std::max(0.0, std::min(100.0, proc.cpu_percent));
        } else {
            proc.cpu_percent = 0.0;
        }
        prev_cpu_times_[proc.pid] = proc.cpu_time_us;
    }
    
    last_refresh_ = now;
}

void ProcessScheduler::refresh_process_list() {
    std::lock_guard<std::mutex> lock(mutex_);
    
    processes_ = enumerate_processes();
    calculate_cpu_percentages();
    
    // Update mitigated status from our tracking map
    for (auto& proc : processes_) {
        auto it = mitigated_processes_.find(proc.pid);
        if (it != mitigated_processes_.end()) {
            proc.is_mitigated = true;
            proc.original_nice = it->second.original_nice;
        }
    }
    
    spdlog::trace("Refreshed process list: {} processes", processes_.size());
}

std::vector<ProcessInfo> ProcessScheduler::get_top_cpu_processes(size_t count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    
    std::vector<ProcessInfo> sorted = processes_;
    std::sort(sorted.begin(), sorted.end(),
              [](const ProcessInfo& a, const ProcessInfo& b) {
                  return a.cpu_percent > b.cpu_percent;
              });
    
    if (count > 0 && count < sorted.size()) {
        sorted.resize(count);
    }
    
    return sorted;
}

bool ProcessScheduler::can_modify_process(pid_t pid) const {
    // Can't modify kernel processes
    if (pid <= 0) {
        return false;
    }
    
    // Can't modify our own process
    if (pid == getpid()) {
        return false;
    }
    
    // Check if we have permission (need to be root or same user)
    struct kinfo_proc proc_info;
    size_t size = sizeof(proc_info);
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    
    if (sysctl(mib, 4, &proc_info, &size, nullptr, 0) < 0) {
        return false;
    }
    
    // Can modify if we're root or same user
    uid_t our_uid = getuid();
    return our_uid == 0 || proc_info.kp_eproc.e_ucred.cr_uid == our_uid;
}

bool ProcessScheduler::set_nice_value(pid_t pid, int nice_value) {
    // Clamp nice value to valid range
    nice_value = std::max(-20, std::min(20, nice_value));
    
    if (setpriority(PRIO_PROCESS, pid, nice_value) < 0) {
        spdlog::debug("Failed to set nice value for PID {}: {}", pid, strerror(errno));
        return false;
    }
    
    return true;
}

int ProcessScheduler::get_nice_value(pid_t pid) const {
    errno = 0;
    int nice = getpriority(PRIO_PROCESS, pid);
    if (nice == -1 && errno != 0) {
        return 0;
    }
    return nice;
}

bool ProcessScheduler::throttle_process(pid_t pid, int priority_reduction) {
    std::lock_guard<std::mutex> lock(mutex_);
    
    if (!can_modify_process(pid)) {
        spdlog::debug("Cannot modify process {}", pid);
        return false;
    }
    
    // Check if already mitigated
    if (mitigated_processes_.find(pid) != mitigated_processes_.end()) {
        return true;  // Already mitigated
    }
    
    int current_nice = get_nice_value(pid);
    int new_nice = std::min(20, current_nice + priority_reduction);
    
    if (!set_nice_value(pid, new_nice)) {
        return false;
    }
    
    // Record the mitigation
    ProcessInfo info;
    info.pid = pid;
    info.original_nice = current_nice;
    info.nice_value = new_nice;
    info.is_mitigated = true;
    
    // Get process name
    char name[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_name(pid, name, sizeof(name)) > 0) {
        info.name = name;
    }
    
    mitigated_processes_[pid] = info;
    
    spdlog::debug("Throttled process {} ({}): nice {} -> {}", 
                  pid, info.name, current_nice, new_nice);
    
    return true;
}

size_t ProcessScheduler::reduce_cpu_intensive_priorities(double cpu_threshold) {
    refresh_process_list();
    
    std::lock_guard<std::mutex> lock(mutex_);
    
    size_t affected = 0;
    int priority_reduction = Config::MAX_PROCESS_PRIORITY_REDUCTION;
    
    for (const auto& proc : processes_) {
        if (proc.cpu_percent >= cpu_threshold && can_modify_process(proc.pid)) {
            // Already holding lock, call internal version
            if (mitigated_processes_.find(proc.pid) == mitigated_processes_.end()) {
                int current_nice = get_nice_value(proc.pid);
                int new_nice = std::min(20, current_nice + priority_reduction);
                
                if (set_nice_value(proc.pid, new_nice)) {
                    ProcessInfo info = proc;
                    info.original_nice = current_nice;
                    info.nice_value = new_nice;
                    info.is_mitigated = true;
                    mitigated_processes_[proc.pid] = info;
                    affected++;
                    
                    spdlog::info("Reduced priority of {} (PID {}, CPU {:.1f}%): nice {} -> {}",
                                proc.name, proc.pid, proc.cpu_percent, current_nice, new_nice);
                }
            }
        }
    }
    
    return affected;
}

bool ProcessScheduler::restore_priority(pid_t pid) {
    std::lock_guard<std::mutex> lock(mutex_);
    
    auto it = mitigated_processes_.find(pid);
    if (it == mitigated_processes_.end()) {
        return false;
    }
    
    if (set_nice_value(pid, it->second.original_nice)) {
        spdlog::debug("Restored priority of {} (PID {}): nice {} -> {}",
                      it->second.name, pid, it->second.nice_value, it->second.original_nice);
        mitigated_processes_.erase(it);
        return true;
    }
    
    return false;
}

void ProcessScheduler::restore_all_priorities() {
    std::lock_guard<std::mutex> lock(mutex_);
    
    for (const auto& [pid, info] : mitigated_processes_) {
        if (set_nice_value(pid, info.original_nice)) {
            spdlog::debug("Restored priority of {} (PID {})", info.name, pid);
        }
    }
    
    size_t count = mitigated_processes_.size();
    mitigated_processes_.clear();
    
    if (count > 0) {
        spdlog::info("Restored priorities for {} processes", count);
    }
}

bool ProcessScheduler::set_efficiency_core_affinity(pid_t pid) {
    // On Apple Silicon, we can use QoS to prefer efficiency cores
    // This requires thread-level access which is complex for external processes
    
    // For now, we use nice value as a proxy - higher nice = more likely to run on E-cores
    // macOS scheduler considers this when assigning threads to cores
    
    std::lock_guard<std::mutex> lock(mutex_);
    
    if (!can_modify_process(pid)) {
        return false;
    }
    
    // Set to low priority (high nice value) to encourage E-core scheduling
    return set_nice_value(pid, 19);
}

bool ProcessScheduler::reset_core_affinity(pid_t pid) {
    return restore_priority(pid);
}

size_t ProcessScheduler::get_mitigated_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mitigated_processes_.size();
}

bool ProcessScheduler::is_process_mitigated(pid_t pid) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mitigated_processes_.find(pid) != mitigated_processes_.end();
}

double ProcessScheduler::get_total_cpu_usage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    double total = 0.0;
    for (const auto& proc : processes_) {
        total += proc.cpu_percent;
    }
    return total;
}

std::vector<ProcessInfo> ProcessScheduler::get_mitigated_processes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ProcessInfo> result;
    result.reserve(mitigated_processes_.size());
    for (const auto& [pid, info] : mitigated_processes_) {
        result.push_back(info);
    }
    return result;
}

} // namespace thermaldebt
