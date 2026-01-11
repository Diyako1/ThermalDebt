#pragma once

#include "thermal_data.hpp"
#include "config.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

// Forward declarations for IOKit types
typedef struct __IOHIDEventSystemClient* IOHIDEventSystemClientRef;

namespace thermaldebt {

/// Callback type for thermal updates
using ThermalCallback = std::function<void(const SystemThermalSnapshot&)>;

/// Real-time CPU thermal monitoring using IOKit
class ThermalMonitor {
public:
    explicit ThermalMonitor(const RuntimeConfig& config);
    ~ThermalMonitor();
    
    // Non-copyable, non-movable
    ThermalMonitor(const ThermalMonitor&) = delete;
    ThermalMonitor& operator=(const ThermalMonitor&) = delete;
    ThermalMonitor(ThermalMonitor&&) = delete;
    ThermalMonitor& operator=(ThermalMonitor&&) = delete;
    
    /// Initialize the thermal monitoring subsystem
    bool initialize();
    
    /// Start continuous monitoring
    void start();
    
    /// Stop monitoring
    void stop();
    
    /// Check if monitoring is active
    bool is_running() const { return running_.load(); }
    
    /// Get the latest thermal snapshot
    SystemThermalSnapshot get_current_snapshot() const;
    
    /// Get thermal history
    const ThermalHistory& get_history() const { return history_; }
    
    /// Register callback for thermal updates
    void set_callback(ThermalCallback callback) { callback_ = std::move(callback); }
    
    /// Get current thermal state
    ThermalState get_current_state() const;
    
    /// Check if system is currently throttling
    bool is_throttling() const;
    
    /// Get CPU usage percentage
    double get_cpu_usage() const;
    
private:
    void monitoring_loop();
    SystemThermalSnapshot read_thermal_sensors();
    double read_smc_temperature(const char* key);
    double calculate_cpu_usage();
    ThermalState determine_thermal_state(double temperature) const;
    bool detect_throttling() const;
    
    // SMC access helpers
    bool open_smc_connection();
    void close_smc_connection();
    uint32_t read_smc_key(const char* key, void* buffer, size_t buffer_size);
    
    RuntimeConfig config_;
    ThermalHistory history_;
    ThermalCallback callback_;
    
    std::atomic<bool> running_{false};
    std::atomic<bool> initialized_{false};
    std::unique_ptr<std::thread> monitor_thread_;
    
    mutable std::mutex snapshot_mutex_;
    SystemThermalSnapshot current_snapshot_;
    
    // SMC connection
    uint32_t smc_connection_{0};
    
    // CPU usage tracking
    mutable std::mutex cpu_mutex_;
    uint64_t prev_total_ticks_{0};
    uint64_t prev_idle_ticks_{0};
};

} // namespace thermaldebt
