#include "thermal_predictor.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <numeric>
#include <cmath>

namespace thermaldebt {

ThermalPredictor::ThermalPredictor(const RuntimeConfig& config)
    : config_(config)
    , min_samples_for_prediction_(10) {}

void ThermalPredictor::update(const ThermalSample& sample) {
    samples_.push_back(sample);
    
    // Keep only recent samples for prediction
    while (samples_.size() > Config::PREDICTION_WINDOW_SAMPLES) {
        samples_.pop_front();
    }
    
    // Invalidate cached regression
    regression_valid_ = false;
}

bool ThermalPredictor::has_sufficient_data() const {
    return samples_.size() >= min_samples_for_prediction_;
}

ThermalPredictor::RegressionResult ThermalPredictor::compute_linear_regression() const {
    RegressionResult result{0.0, 0.0, 0.0, 0.0};
    
    if (samples_.size() < 2) {
        return result;
    }
    
    // Use time in seconds as x, temperature as y
    auto base_time = samples_.front().timestamp;
    
    std::vector<double> x_vals, y_vals;
    x_vals.reserve(samples_.size());
    y_vals.reserve(samples_.size());
    
    for (const auto& sample : samples_) {
        auto duration = std::chrono::duration<double>(sample.timestamp - base_time);
        x_vals.push_back(duration.count());
        y_vals.push_back(sample.temperature_celsius);
    }
    
    size_t n = x_vals.size();
    
    // Calculate means
    double x_mean = std::accumulate(x_vals.begin(), x_vals.end(), 0.0) / n;
    double y_mean = std::accumulate(y_vals.begin(), y_vals.end(), 0.0) / n;
    
    // Calculate slope and intercept
    double numerator = 0.0;
    double denominator = 0.0;
    double ss_tot = 0.0;
    double ss_res = 0.0;
    
    for (size_t i = 0; i < n; ++i) {
        double x_diff = x_vals[i] - x_mean;
        double y_diff = y_vals[i] - y_mean;
        numerator += x_diff * y_diff;
        denominator += x_diff * x_diff;
        ss_tot += y_diff * y_diff;
    }
    
    if (std::abs(denominator) < 1e-10) {
        result.slope = 0.0;
        result.intercept = y_mean;
        result.r_squared = 0.0;
        return result;
    }
    
    result.slope = numerator / denominator;
    result.intercept = y_mean - result.slope * x_mean;
    
    // Calculate R-squared and standard error
    for (size_t i = 0; i < n; ++i) {
        double predicted = result.intercept + result.slope * x_vals[i];
        double residual = y_vals[i] - predicted;
        ss_res += residual * residual;
    }
    
    result.r_squared = (ss_tot > 0) ? (1.0 - ss_res / ss_tot) : 0.0;
    result.std_error = std::sqrt(ss_res / (n - 2));
    
    return result;
}

double ThermalPredictor::compute_ewma(double alpha) const {
    if (samples_.empty()) {
        return 0.0;
    }
    
    double ewma = samples_.front().temperature_celsius;
    for (size_t i = 1; i < samples_.size(); ++i) {
        ewma = alpha * samples_[i].temperature_celsius + (1.0 - alpha) * ewma;
    }
    return ewma;
}

double ThermalPredictor::compute_confidence(const RegressionResult& regression) const {
    if (samples_.size() < min_samples_for_prediction_) {
        return 0.0;
    }
    
    double confidence = 0.0;
    
    // Factor 1: Sample count (more samples = higher confidence)
    double sample_factor = std::min(1.0, static_cast<double>(samples_.size()) / 50.0);
    
    // Factor 2: R-squared (better fit = higher confidence)
    double fit_factor = std::max(0.0, regression.r_squared);
    
    // Factor 3: Recency (more recent data = higher confidence)
    auto now = std::chrono::steady_clock::now();
    auto latest_time = samples_.back().timestamp;
    auto age = std::chrono::duration<double>(now - latest_time).count();
    double recency_factor = std::exp(-age / 5.0);  // Decay with 5s half-life
    
    // Factor 4: Stability (lower variance = higher confidence)
    double variance = 0.0;
    double mean = 0.0;
    for (const auto& s : samples_) {
        mean += s.temperature_celsius;
    }
    mean /= samples_.size();
    for (const auto& s : samples_) {
        double diff = s.temperature_celsius - mean;
        variance += diff * diff;
    }
    variance /= samples_.size();
    double stability_factor = 1.0 / (1.0 + variance / 10.0);
    
    // Weighted combination
    confidence = 0.3 * sample_factor + 
                 0.3 * fit_factor + 
                 0.2 * recency_factor + 
                 0.2 * stability_factor;
    
    return std::max(0.0, std::min(1.0, confidence));
}

ThermalPredictor::ThermalTrend ThermalPredictor::detect_trend() const {
    if (samples_.size() < 5) {
        return ThermalTrend::Stable;
    }
    
    // Compare recent average to older average
    size_t mid = samples_.size() / 2;
    double old_avg = 0.0, new_avg = 0.0;
    
    for (size_t i = 0; i < mid; ++i) {
        old_avg += samples_[i].temperature_celsius;
    }
    old_avg /= mid;
    
    for (size_t i = mid; i < samples_.size(); ++i) {
        new_avg += samples_[i].temperature_celsius;
    }
    new_avg /= (samples_.size() - mid);
    
    double diff = new_avg - old_avg;
    
    if (diff > 1.0) {
        return ThermalTrend::Heating;
    } else if (diff < -1.0) {
        return ThermalTrend::Cooling;
    }
    return ThermalTrend::Stable;
}

double ThermalPredictor::apply_thermal_model(double linear_prediction, double horizon) const {
    // Apply physical thermal model corrections
    // Temperature change follows Newton's law of cooling/heating
    
    if (samples_.empty()) {
        return linear_prediction;
    }
    
    double current_temp = samples_.back().temperature_celsius;
    double linear_delta = linear_prediction - current_temp;
    
    // Thermal inertia dampens rapid changes
    double damping = 1.0 - std::exp(-horizon / thermal_inertia_);
    
    // Apply asymptotic behavior near limits
    double max_temp = config_.critical_temp + 5.0;
    double temp_headroom = max_temp - current_temp;
    
    if (linear_delta > 0 && temp_headroom > 0) {
        // Heating: approach max asymptotically
        double asymptotic_factor = temp_headroom / max_temp;
        linear_delta *= asymptotic_factor;
    }
    
    // Apply passive cooling effect
    if (samples_.size() > 1) {
        double avg_cpu = 0.0;
        for (const auto& s : samples_) {
            avg_cpu += s.cpu_usage_percent;
        }
        avg_cpu /= samples_.size();
        
        // If CPU usage is low, expect cooling
        if (avg_cpu < 30.0) {
            double cooling_effect = cooling_coefficient_ * (current_temp - ambient_temp_) * horizon;
            linear_delta -= cooling_effect;
        }
    }
    
    return current_temp + linear_delta * damping;
}

double ThermalPredictor::get_temperature_rate() const {
    if (!regression_valid_ || samples_.size() < min_samples_for_prediction_) {
        // Compute fresh if needed
        auto regression = compute_linear_regression();
        return regression.slope;
    }
    return cached_regression_.slope;
}

double ThermalPredictor::get_confidence() const {
    auto regression = compute_linear_regression();
    return compute_confidence(regression);
}

ThermalPrediction ThermalPredictor::predict() const {
    return predict(config_.prediction_horizon);
}

ThermalPrediction ThermalPredictor::predict(double horizon_seconds) const {
    ThermalPrediction prediction;
    
    if (!has_sufficient_data()) {
        spdlog::trace("Insufficient data for prediction ({} samples)", samples_.size());
        return prediction;
    }
    
    // Compute regression
    auto regression = compute_linear_regression();
    
    // Get current time offset
    auto base_time = samples_.front().timestamp;
    auto current_time = samples_.back().timestamp;
    double current_offset = std::chrono::duration<double>(current_time - base_time).count();
    
    // Linear prediction
    double future_offset = current_offset + horizon_seconds;
    double linear_prediction = regression.intercept + regression.slope * future_offset;
    
    // Apply thermal model corrections
    prediction.predicted_temp_celsius = apply_thermal_model(linear_prediction, horizon_seconds);
    prediction.rate_of_change_per_second = regression.slope;
    prediction.confidence = compute_confidence(regression);
    
    // Estimate time to throttle
    double current_temp = samples_.back().temperature_celsius;
    if (regression.slope > 0.01) {  // Temperature rising
        double temp_to_throttle = config_.throttle_temp - current_temp;
        prediction.seconds_to_throttle = temp_to_throttle / regression.slope;
        
        // Clamp to reasonable range
        prediction.seconds_to_throttle = std::max(0.0, 
            std::min(prediction.seconds_to_throttle, 300.0));
    } else {
        prediction.seconds_to_throttle = std::numeric_limits<double>::infinity();
    }
    
    // Determine predicted state
    if (prediction.predicted_temp_celsius >= config_.critical_temp) {
        prediction.predicted_state = ThermalState::Throttling;
    } else if (prediction.predicted_temp_celsius >= config_.throttle_temp) {
        prediction.predicted_state = ThermalState::Critical;
    } else if (prediction.predicted_temp_celsius >= config_.warning_temp) {
        prediction.predicted_state = ThermalState::Warning;
    } else if (prediction.predicted_temp_celsius >= Config::SAFE_TEMP_CELSIUS) {
        prediction.predicted_state = ThermalState::Elevated;
    } else {
        prediction.predicted_state = ThermalState::Normal;
    }
    
    // Recommend mitigation if:
    // 1. Predicted to reach throttling within horizon
    // 2. Confidence is above threshold
    // 3. Temperature is rising
    prediction.mitigation_recommended = 
        (prediction.seconds_to_throttle <= horizon_seconds) &&
        (prediction.confidence >= Config::PREDICTION_CONFIDENCE_THRESHOLD) &&
        (regression.slope > 0.1);
    
    spdlog::trace("Prediction: {:.1f}°C in {:.1f}s (rate: {:.2f}°C/s, confidence: {:.2f})",
                  prediction.predicted_temp_celsius, horizon_seconds,
                  prediction.rate_of_change_per_second, prediction.confidence);
    
    return prediction;
}

double ThermalPredictor::estimate_time_to_throttle() const {
    auto prediction = predict(0.0);
    return prediction.seconds_to_throttle;
}

void ThermalPredictor::reset() {
    samples_.clear();
    regression_valid_ = false;
}

// EnsemblePredictor implementation

EnsemblePredictor::EnsemblePredictor(const RuntimeConfig& config)
    : linear_predictor_(config)
    , config_(config) {}

void EnsemblePredictor::update(const ThermalSample& sample) {
    linear_predictor_.update(sample);
    
    samples_.push_back(sample);
    while (samples_.size() > Config::PREDICTION_WINDOW_SAMPLES) {
        samples_.pop_front();
    }
}

ThermalPrediction EnsemblePredictor::predict(double horizon_seconds) const {
    if (horizon_seconds <= 0) {
        horizon_seconds = config_.prediction_horizon;
    }
    
    // Get linear prediction
    ThermalPrediction linear_pred = linear_predictor_.predict(horizon_seconds);
    
    if (samples_.size() < 10) {
        return linear_pred;
    }
    
    // EWMA prediction
    double alpha = 0.3;
    double ewma = samples_.front().temperature_celsius;
    double ewma_rate = 0.0;
    
    for (size_t i = 1; i < samples_.size(); ++i) {
        double prev_ewma = ewma;
        ewma = alpha * samples_[i].temperature_celsius + (1.0 - alpha) * ewma;
        
        auto dt = std::chrono::duration<double>(
            samples_[i].timestamp - samples_[i-1].timestamp).count();
        if (dt > 0) {
            ewma_rate = alpha * ((ewma - prev_ewma) / dt) + (1.0 - alpha) * ewma_rate;
        }
    }
    
    double ewma_prediction = ewma + ewma_rate * horizon_seconds;
    
    // Simple physical model: temperature approaches equilibrium
    double current_temp = samples_.back().temperature_celsius;
    double avg_cpu = 0.0;
    for (const auto& s : samples_) {
        avg_cpu += s.cpu_usage_percent;
    }
    avg_cpu /= samples_.size();
    
    // Estimate equilibrium temperature based on CPU load
    double equilibrium = 45.0 + (avg_cpu / 100.0) * 55.0;
    double tau = 30.0;  // Time constant in seconds
    double physical_prediction = equilibrium + 
        (current_temp - equilibrium) * std::exp(-horizon_seconds / tau);
    
    // Combine predictions
    ThermalPrediction ensemble;
    ensemble.predicted_temp_celsius = 
        linear_weight_ * linear_pred.predicted_temp_celsius +
        ewma_weight_ * ewma_prediction +
        physical_weight_ * physical_prediction;
    
    ensemble.rate_of_change_per_second = linear_pred.rate_of_change_per_second;
    ensemble.confidence = linear_pred.confidence;
    ensemble.seconds_to_throttle = linear_pred.seconds_to_throttle;
    ensemble.predicted_state = linear_pred.predicted_state;
    ensemble.mitigation_recommended = linear_pred.mitigation_recommended;
    
    return ensemble;
}

} // namespace thermaldebt
