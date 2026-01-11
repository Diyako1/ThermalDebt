#pragma once

#include "thermal_data.hpp"
#include "thermal_predictor.hpp"
#include "process_scheduler.hpp"
#include "config.hpp"

#include <chrono>
#include <vector>
#include <functional>

namespace thermaldebt {

/// Mitigation action taken
struct MitigationAction {
    std::chrono::steady_clock::time_point timestamp;
    std::string action_type;
    std::string description;
    int processes_affected;
    double temperature_at_action;
    double predicted_temperature;
    bool success;
};

/// Statistics about mitigation effectiveness
struct MitigationStats {
    size_t total_actions;
    size_t successful_actions;
    size_t throttle_events_prevented;
    double avg_temp_reduction;
    double total_throttle_time_saved_seconds;
    std::chrono::steady_clock::time_point start_time;
    
    MitigationStats()
        : total_actions(0)
        , successful_actions(0)
        , throttle_events_prevented(0)
        , avg_temp_reduction(0.0)
        , total_throttle_time_saved_seconds(0.0)
        , start_time(std::chrono::steady_clock::now()) {}
};

/// Callback for mitigation events
using MitigationCallback = std::function<void(const MitigationAction&)>;

/// Proactive mitigation controller
/// Uses predictions to prevent thermal throttling before it occurs
class MitigationController {
public:
    MitigationController(const RuntimeConfig& config, 
                         ProcessScheduler& scheduler);
    
    /// Process a thermal prediction and take action if needed
    void process_prediction(const ThermalPrediction& prediction,
                           const SystemThermalSnapshot& current);
    
    /// Force immediate mitigation (emergency)
    void force_mitigation();
    
    /// Release all mitigations and restore normal operation
    void release_all();
    
    /// Check if mitigation is currently active
    bool is_mitigation_active() const { return mitigation_active_; }
    
    /// Get current mitigation level (0-100%)
    double get_mitigation_level() const { return current_mitigation_level_; }
    
    /// Get mitigation statistics
    const MitigationStats& get_stats() const { return stats_; }
    
    /// Get history of mitigation actions
    const std::vector<MitigationAction>& get_action_history() const { return action_history_; }
    
    /// Set callback for mitigation events
    void set_callback(MitigationCallback callback) { callback_ = std::move(callback); }
    
    /// Check if we're in cooldown period
    bool is_in_cooldown() const;
    
    /// Get estimated throttle reduction percentage
    double get_throttle_reduction_estimate() const;
    
private:
    /// Determine appropriate mitigation level based on prediction
    double calculate_mitigation_level(const ThermalPrediction& prediction) const;
    
    /// Apply mitigation at specified level
    void apply_mitigation(double level, const ThermalPrediction& prediction);
    
    /// Gradually reduce mitigation as temperature drops
    void ease_mitigation(const SystemThermalSnapshot& current);
    
    /// Record mitigation action
    void record_action(const std::string& type, const std::string& desc,
                      int processes, double temp, double predicted, bool success);
    
    /// Update statistics based on outcomes
    void update_stats(bool prevented_throttle, double temp_reduction);
    
    RuntimeConfig config_;
    ProcessScheduler& scheduler_;
    MitigationCallback callback_;
    
    bool mitigation_active_{false};
    double current_mitigation_level_{0.0};
    std::chrono::steady_clock::time_point last_mitigation_time_;
    
    MitigationStats stats_;
    std::vector<MitigationAction> action_history_;
    
    // Adaptive thresholds based on learning
    double effective_throttle_temp_;
    double learned_thermal_response_{1.0};
    
    // Track temperature before/after mitigation for effectiveness
    double pre_mitigation_temp_{0.0};
    bool tracking_effectiveness_{false};
};

} // namespace thermaldebt
