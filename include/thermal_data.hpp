#pragma once

#include <chrono>
#include <vector>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

namespace thermaldebt {

/// Represents a single thermal reading
struct ThermalSample {
    std::chrono::steady_clock::time_point timestamp;
    double temperature_celsius;
    double cpu_usage_percent;
    double power_watts;
    
    ThermalSample() = default;
    ThermalSample(double temp, double cpu, double power = 0.0)
        : timestamp(std::chrono::steady_clock::now())
        , temperature_celsius(temp)
        , cpu_usage_percent(cpu)
        , power_watts(power) {}
};

/// Thermal state enumeration
enum class ThermalState {
    Normal,      // Operating within safe limits
    Elevated,    // Temperature rising, monitoring closely
    Warning,     // Approaching throttle threshold
    Critical,    // Near or at throttling temperature
    Throttling   // Active thermal throttling detected
};

/// Convert ThermalState to string
inline std::string thermal_state_to_string(ThermalState state) {
    switch (state) {
        case ThermalState::Normal: return "Normal";
        case ThermalState::Elevated: return "Elevated";
        case ThermalState::Warning: return "Warning";
        case ThermalState::Critical: return "Critical";
        case ThermalState::Throttling: return "Throttling";
        default: return "Unknown";
    }
}

/// Prediction result from the thermal predictor
struct ThermalPrediction {
    double predicted_temp_celsius;           // Predicted temperature
    double seconds_to_throttle;              // Estimated time until throttling
    double confidence;                       // Prediction confidence [0, 1]
    ThermalState predicted_state;            // Predicted thermal state
    double rate_of_change_per_second;        // Temperature change rate
    bool mitigation_recommended;             // Whether mitigation should be applied
    
    ThermalPrediction()
        : predicted_temp_celsius(0.0)
        , seconds_to_throttle(std::numeric_limits<double>::infinity())
        , confidence(0.0)
        , predicted_state(ThermalState::Normal)
        , rate_of_change_per_second(0.0)
        , mitigation_recommended(false) {}
};

/// Thread-safe ring buffer for thermal samples
class ThermalHistory {
public:
    explicit ThermalHistory(size_t max_size = 1000);
    
    void push(const ThermalSample& sample);
    std::optional<ThermalSample> latest() const;
    std::vector<ThermalSample> get_samples(size_t count) const;
    std::vector<ThermalSample> get_samples_since(std::chrono::steady_clock::time_point since) const;
    size_t size() const;
    void clear();
    
    // Statistical methods
    double average_temperature(size_t last_n = 0) const;
    double max_temperature(size_t last_n = 0) const;
    double temperature_variance(size_t last_n = 0) const;
    
private:
    mutable std::mutex mutex_;
    std::deque<ThermalSample> samples_;
    size_t max_size_;
};

/// CPU core information
struct CPUCoreInfo {
    int core_id;
    double temperature_celsius;
    double usage_percent;
    double frequency_mhz;
    bool is_efficiency_core;  // For Apple Silicon
};

/// System thermal snapshot
struct SystemThermalSnapshot {
    std::chrono::steady_clock::time_point timestamp;
    double cpu_package_temp;
    double gpu_temp;
    double ambient_temp;
    std::vector<CPUCoreInfo> cores;
    double total_cpu_usage;
    double total_power_watts;
    ThermalState current_state;
    bool is_throttling;
    
    SystemThermalSnapshot()
        : timestamp(std::chrono::steady_clock::now())
        , cpu_package_temp(0.0)
        , gpu_temp(0.0)
        , ambient_temp(0.0)
        , total_cpu_usage(0.0)
        , total_power_watts(0.0)
        , current_state(ThermalState::Normal)
        , is_throttling(false) {}
};

} // namespace thermaldebt
