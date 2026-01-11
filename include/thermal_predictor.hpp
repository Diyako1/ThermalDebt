#pragma once

#include "thermal_data.hpp"
#include "config.hpp"

#include <vector>
#include <deque>
#include <cmath>

namespace thermaldebt {

/// Thermal prediction engine using linear regression and trend analysis
/// Predicts CPU throttling 5-10 seconds in advance
class ThermalPredictor {
public:
    explicit ThermalPredictor(const RuntimeConfig& config);
    
    /// Update predictor with new thermal sample
    void update(const ThermalSample& sample);
    
    /// Get prediction for specified horizon (seconds ahead)
    ThermalPrediction predict(double horizon_seconds) const;
    
    /// Get prediction using default horizon from config
    ThermalPrediction predict() const;
    
    /// Check if we have enough data for reliable predictions
    bool has_sufficient_data() const;
    
    /// Get current rate of temperature change (°C/second)
    double get_temperature_rate() const;
    
    /// Get prediction confidence based on data quality
    double get_confidence() const;
    
    /// Reset predictor state
    void reset();
    
    /// Get estimated time until throttling threshold
    double estimate_time_to_throttle() const;
    
private:
    /// Linear regression coefficients
    struct RegressionResult {
        double slope;       // Rate of change
        double intercept;   // Current baseline
        double r_squared;   // Goodness of fit
        double std_error;   // Standard error
    };
    
    /// Perform linear regression on temperature data
    RegressionResult compute_linear_regression() const;
    
    /// Exponential weighted moving average for smoothing
    double compute_ewma(double alpha = 0.3) const;
    
    /// Compute prediction confidence based on multiple factors
    double compute_confidence(const RegressionResult& regression) const;
    
    /// Detect thermal trend (heating, cooling, stable)
    enum class ThermalTrend { Heating, Cooling, Stable };
    ThermalTrend detect_trend() const;
    
    /// Apply thermal model corrections
    double apply_thermal_model(double linear_prediction, double horizon) const;
    
    RuntimeConfig config_;
    std::deque<ThermalSample> samples_;
    size_t min_samples_for_prediction_{10};
    
    // Cached regression for performance
    mutable RegressionResult cached_regression_;
    mutable bool regression_valid_{false};
    mutable std::chrono::steady_clock::time_point last_regression_time_;
    
    // Thermal model parameters (learned from data)
    double thermal_inertia_{0.1};      // How quickly temp responds to load
    double ambient_temp_{25.0};         // Estimated ambient temperature
    double cooling_coefficient_{0.05};  // Passive cooling rate
};

/// Advanced predictor using multiple models
class EnsemblePredictor {
public:
    explicit EnsemblePredictor(const RuntimeConfig& config);
    
    void update(const ThermalSample& sample);
    ThermalPrediction predict(double horizon_seconds = 0) const;
    
private:
    ThermalPredictor linear_predictor_;
    
    // Additional model weights
    double linear_weight_{0.6};
    double ewma_weight_{0.3};
    double physical_weight_{0.1};
    
    RuntimeConfig config_;
    std::deque<ThermalSample> samples_;
};

} // namespace thermaldebt
