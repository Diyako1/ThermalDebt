#include "mitigation_controller.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace thermaldebt {

MitigationController::MitigationController(const RuntimeConfig& config,
                                           ProcessScheduler& scheduler)
    : config_(config)
    , scheduler_(scheduler)
    , effective_throttle_temp_(config.throttle_temp)
    , last_mitigation_time_(std::chrono::steady_clock::now() - 
                            std::chrono::seconds(10)) {}

bool MitigationController::is_in_cooldown() const {
    auto now = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration<double>(now - last_mitigation_time_).count();
    return elapsed < Config::MITIGATION_COOLDOWN_SECONDS;
}

double MitigationController::calculate_mitigation_level(
    const ThermalPrediction& prediction) const {
    
    // No mitigation needed if not recommended
    if (!prediction.mitigation_recommended) {
        return 0.0;
    }
    
    // Calculate based on urgency (time to throttle) and confidence
    double urgency = 0.0;
    
    if (prediction.seconds_to_throttle < 3.0) {
        urgency = 1.0;  // Maximum urgency
    } else if (prediction.seconds_to_throttle < 5.0) {
        urgency = 0.8;
    } else if (prediction.seconds_to_throttle < 8.0) {
        urgency = 0.5;
    } else if (prediction.seconds_to_throttle < 10.0) {
        urgency = 0.3;
    } else {
        urgency = 0.1;
    }
    
    // Scale by confidence
    double level = urgency * prediction.confidence;
    
    // Scale by temperature rate
    if (prediction.rate_of_change_per_second > 2.0) {
        level *= 1.2;  // Rapid heating, increase mitigation
    } else if (prediction.rate_of_change_per_second < 0.5) {
        level *= 0.8;  // Slow heating, reduce mitigation
    }
    
    return std::max(0.0, std::min(1.0, level));
}

void MitigationController::apply_mitigation(double level, 
                                            const ThermalPrediction& prediction) {
    if (level <= 0.0) {
        return;
    }
    
    // Determine CPU threshold based on mitigation level
    // Higher level = lower threshold = more processes affected
    double cpu_threshold = 80.0 - (level * 50.0);  // Range: 30-80%
    cpu_threshold = std::max(20.0, cpu_threshold);
    
    // Apply mitigation
    size_t affected = scheduler_.reduce_cpu_intensive_priorities(cpu_threshold);
    
    if (affected > 0) {
        mitigation_active_ = true;
        current_mitigation_level_ = level;
        last_mitigation_time_ = std::chrono::steady_clock::now();
        
        record_action(
            "priority_reduction",
            "Reduced priority of CPU-intensive processes",
            static_cast<int>(affected),
            prediction.predicted_temp_celsius - 
                prediction.rate_of_change_per_second * prediction.seconds_to_throttle,
            prediction.predicted_temp_celsius,
            true
        );
        
        spdlog::info("Applied mitigation level {:.0f}%: {} processes affected (threshold: {:.0f}%)",
                     level * 100.0, affected, cpu_threshold);
    }
}

void MitigationController::ease_mitigation(const SystemThermalSnapshot& current) {
    if (!mitigation_active_) {
        return;
    }
    
    // Check if temperature has dropped sufficiently
    if (current.cpu_package_temp < config_.warning_temp) {
        // Temperature is safe, release mitigation
        scheduler_.restore_all_priorities();
        
        double temp_reduction = pre_mitigation_temp_ - current.cpu_package_temp;
        update_stats(true, temp_reduction);
        
        record_action(
            "mitigation_released",
            "Temperature normalized, restored process priorities",
            static_cast<int>(scheduler_.get_mitigated_count()),
            current.cpu_package_temp,
            0.0,
            true
        );
        
        mitigation_active_ = false;
        current_mitigation_level_ = 0.0;
        tracking_effectiveness_ = false;
        
        spdlog::info("Mitigation released: temperature {:.1f}°C (target: {:.1f}°C)",
                     current.cpu_package_temp, config_.warning_temp);
    } else if (current.cpu_package_temp < config_.throttle_temp - 5.0) {
        // Temperature dropping but still elevated - reduce mitigation gradually
        current_mitigation_level_ *= 0.9;
        
        if (current_mitigation_level_ < 0.1) {
            scheduler_.restore_all_priorities();
            mitigation_active_ = false;
            current_mitigation_level_ = 0.0;
        }
    }
}

void MitigationController::process_prediction(const ThermalPrediction& prediction,
                                              const SystemThermalSnapshot& current) {
    if (!config_.enable_mitigation) {
        return;
    }
    
    // Track pre-mitigation temperature for effectiveness measurement
    if (!tracking_effectiveness_ && prediction.mitigation_recommended) {
        pre_mitigation_temp_ = current.cpu_package_temp;
        tracking_effectiveness_ = true;
    }
    
    // If already mitigating, check if we should ease off
    if (mitigation_active_) {
        ease_mitigation(current);
        return;
    }
    
    // Check if we're in cooldown
    if (is_in_cooldown()) {
        return;
    }
    
    // Calculate appropriate mitigation level
    double level = calculate_mitigation_level(prediction);
    
    if (level > 0.0) {
        spdlog::debug("Prediction indicates throttling in {:.1f}s (confidence: {:.0f}%)",
                      prediction.seconds_to_throttle, prediction.confidence * 100.0);
        apply_mitigation(level, prediction);
    }
}

void MitigationController::force_mitigation() {
    spdlog::warn("Forcing emergency mitigation");
    
    // Apply maximum mitigation
    size_t affected = scheduler_.reduce_cpu_intensive_priorities(20.0);
    
    mitigation_active_ = true;
    current_mitigation_level_ = 1.0;
    last_mitigation_time_ = std::chrono::steady_clock::now();
    
    record_action(
        "emergency_mitigation",
        "Emergency thermal mitigation activated",
        static_cast<int>(affected),
        0.0,
        0.0,
        affected > 0
    );
}

void MitigationController::release_all() {
    scheduler_.restore_all_priorities();
    mitigation_active_ = false;
    current_mitigation_level_ = 0.0;
    
    record_action(
        "manual_release",
        "All mitigations manually released",
        0,
        0.0,
        0.0,
        true
    );
    
    spdlog::info("All mitigations released");
}

void MitigationController::record_action(const std::string& type,
                                         const std::string& desc,
                                         int processes,
                                         double temp,
                                         double predicted,
                                         bool success) {
    MitigationAction action;
    action.timestamp = std::chrono::steady_clock::now();
    action.action_type = type;
    action.description = desc;
    action.processes_affected = processes;
    action.temperature_at_action = temp;
    action.predicted_temperature = predicted;
    action.success = success;
    
    action_history_.push_back(action);
    
    // Keep history bounded
    if (action_history_.size() > 1000) {
        action_history_.erase(action_history_.begin());
    }
    
    // Invoke callback
    if (callback_) {
        callback_(action);
    }
    
    stats_.total_actions++;
    if (success) {
        stats_.successful_actions++;
    }
}

void MitigationController::update_stats(bool prevented_throttle, double temp_reduction) {
    if (prevented_throttle) {
        stats_.throttle_events_prevented++;
    }
    
    // Update average temperature reduction (exponential moving average)
    if (temp_reduction > 0) {
        if (stats_.avg_temp_reduction == 0.0) {
            stats_.avg_temp_reduction = temp_reduction;
        } else {
            stats_.avg_temp_reduction = 0.8 * stats_.avg_temp_reduction + 0.2 * temp_reduction;
        }
    }
}

double MitigationController::get_throttle_reduction_estimate() const {
    if (stats_.total_actions == 0) {
        return 0.0;
    }
    
    // Estimate based on:
    // 1. Percentage of successful mitigations
    // 2. Number of throttle events prevented
    // 3. Average temperature reduction achieved
    
    double success_rate = static_cast<double>(stats_.successful_actions) / 
                          stats_.total_actions;
    
    double prevention_factor = std::min(1.0, 
        static_cast<double>(stats_.throttle_events_prevented) / 
        std::max(1.0, static_cast<double>(stats_.total_actions) * 0.5));
    
    double temp_factor = std::min(1.0, stats_.avg_temp_reduction / 10.0);
    
    double reduction = (success_rate * 0.4 + prevention_factor * 0.4 + temp_factor * 0.2);
    
    // Target is 30% reduction
    return reduction * Config::THROTTLE_REDUCTION_TARGET * 100.0;
}

} // namespace thermaldebt
