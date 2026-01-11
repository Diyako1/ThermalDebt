#pragma once

#include <cstdint>
#include <string>

namespace thermaldebt {

/// Configuration constants for the thermal prediction engine
struct Config {
    // Thermal monitoring settings
    static constexpr double DEFAULT_POLL_INTERVAL_MS = 100.0;      // Polling interval in milliseconds
    static constexpr double CRITICAL_TEMP_CELSIUS = 100.0;          // Critical temperature threshold
    static constexpr double THROTTLE_TEMP_CELSIUS = 90.0;           // Throttling temperature threshold
    static constexpr double WARNING_TEMP_CELSIUS = 80.0;            // Warning temperature threshold
    static constexpr double SAFE_TEMP_CELSIUS = 70.0;               // Safe operating temperature
    
    // Prediction engine settings
    static constexpr size_t PREDICTION_WINDOW_SAMPLES = 100;        // Number of samples for prediction
    static constexpr double PREDICTION_HORIZON_SECONDS = 10.0;      // How far ahead to predict (5-10s)
    static constexpr double MIN_PREDICTION_HORIZON_SECONDS = 5.0;   // Minimum prediction horizon
    static constexpr double PREDICTION_CONFIDENCE_THRESHOLD = 0.7;  // Minimum confidence for action
    
    // Mitigation settings
    static constexpr int MAX_PROCESS_PRIORITY_REDUCTION = 10;       // Max nice value increase
    static constexpr double MITIGATION_COOLDOWN_SECONDS = 2.0;      // Cooldown between mitigations
    static constexpr double THROTTLE_REDUCTION_TARGET = 0.30;       // Target 30% throttle reduction
    
    // Ring buffer sizes
    static constexpr size_t THERMAL_HISTORY_SIZE = 1000;            // Temperature history buffer
    static constexpr size_t CPU_USAGE_HISTORY_SIZE = 500;           // CPU usage history buffer
    
    // IOKit SMC keys for thermal sensors (Apple Silicon / Intel)
    static constexpr const char* SMC_KEY_CPU_PROXIMITY = "TC0P";
    static constexpr const char* SMC_KEY_CPU_DIE = "TC0D";
    static constexpr const char* SMC_KEY_CPU_HEATSINK = "TC0H";
    static constexpr const char* SMC_KEY_GPU_PROXIMITY = "TG0P";
};

/// Runtime configuration (modifiable via CLI)
struct RuntimeConfig {
    double poll_interval_ms = Config::DEFAULT_POLL_INTERVAL_MS;
    double critical_temp = Config::CRITICAL_TEMP_CELSIUS;
    double throttle_temp = Config::THROTTLE_TEMP_CELSIUS;
    double warning_temp = Config::WARNING_TEMP_CELSIUS;
    double prediction_horizon = Config::PREDICTION_HORIZON_SECONDS;
    bool enable_mitigation = true;
    bool verbose = false;
    std::string log_file;
    std::string log_level = "info";
};

} // namespace thermaldebt
