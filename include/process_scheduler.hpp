#pragma once

#include "config.hpp"

#include <vector>
#include <unordered_map>
#include <string>
#include <mutex>
#include <sys/types.h>

namespace thermaldebt {

/// Information about a running process
struct ProcessInfo {
    pid_t pid;
    std::string name;
    double cpu_percent;
    int nice_value;
    int original_nice;
    bool is_mitigated;
    uint64_t cpu_time_us;
    
    ProcessInfo()
        : pid(0)
        , cpu_percent(0.0)
        , nice_value(0)
        , original_nice(0)
        , is_mitigated(false)
        , cpu_time_us(0) {}
};

/// Process scheduling and priority management using OS APIs
class ProcessScheduler {
public:
    explicit ProcessScheduler(const RuntimeConfig& config);
    ~ProcessScheduler();
    
    /// Refresh the list of running processes
    void refresh_process_list();
    
    /// Get processes sorted by CPU usage (descending)
    std::vector<ProcessInfo> get_top_cpu_processes(size_t count = 10) const;
    
    /// Reduce priority of high-CPU processes
    /// Returns number of processes affected
    size_t reduce_cpu_intensive_priorities(double cpu_threshold = 50.0);
    
    /// Restore original priorities for all mitigated processes
    void restore_all_priorities();
    
    /// Restore priority for a specific process
    bool restore_priority(pid_t pid);
    
    /// Set process affinity to efficiency cores (Apple Silicon)
    bool set_efficiency_core_affinity(pid_t pid);
    
    /// Reset process affinity to default
    bool reset_core_affinity(pid_t pid);
    
    /// Get current number of mitigated processes
    size_t get_mitigated_count() const;
    
    /// Check if a process is currently mitigated
    bool is_process_mitigated(pid_t pid) const;
    
    /// Get total CPU usage of all processes
    double get_total_cpu_usage() const;
    
    /// Throttle a specific process by reducing its priority
    bool throttle_process(pid_t pid, int priority_reduction = 5);
    
    /// Get list of all mitigated processes
    std::vector<ProcessInfo> get_mitigated_processes() const;
    
private:
    /// Read process info from /proc or sysctl
    std::vector<ProcessInfo> enumerate_processes() const;
    
    /// Get CPU time for a process
    uint64_t get_process_cpu_time(pid_t pid) const;
    
    /// Calculate CPU percentage from time deltas
    void calculate_cpu_percentages();
    
    /// Check if we have permission to modify a process
    bool can_modify_process(pid_t pid) const;
    
    /// Set nice value for a process
    bool set_nice_value(pid_t pid, int nice_value);
    
    /// Get current nice value for a process
    int get_nice_value(pid_t pid) const;
    
    RuntimeConfig config_;
    
    mutable std::mutex mutex_;
    std::vector<ProcessInfo> processes_;
    std::unordered_map<pid_t, ProcessInfo> mitigated_processes_;
    
    // For CPU percentage calculation
    std::unordered_map<pid_t, uint64_t> prev_cpu_times_;
    std::chrono::steady_clock::time_point last_refresh_;
};

} // namespace thermaldebt
