#include "thermal_data.hpp"

#include <algorithm>
#include <numeric>
#include <cmath>

namespace thermaldebt {

ThermalHistory::ThermalHistory(size_t max_size)
    : max_size_(max_size) {}

void ThermalHistory::push(const ThermalSample& sample) {
    std::lock_guard<std::mutex> lock(mutex_);
    samples_.push_back(sample);
    while (samples_.size() > max_size_) {
        samples_.pop_front();
    }
}

std::optional<ThermalSample> ThermalHistory::latest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (samples_.empty()) {
        return std::nullopt;
    }
    return samples_.back();
}

std::vector<ThermalSample> ThermalHistory::get_samples(size_t count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (count == 0 || count >= samples_.size()) {
        return std::vector<ThermalSample>(samples_.begin(), samples_.end());
    }
    return std::vector<ThermalSample>(samples_.end() - count, samples_.end());
}

std::vector<ThermalSample> ThermalHistory::get_samples_since(
    std::chrono::steady_clock::time_point since) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ThermalSample> result;
    for (const auto& sample : samples_) {
        if (sample.timestamp >= since) {
            result.push_back(sample);
        }
    }
    return result;
}

size_t ThermalHistory::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return samples_.size();
}

void ThermalHistory::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    samples_.clear();
}

double ThermalHistory::average_temperature(size_t last_n) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (samples_.empty()) {
        return 0.0;
    }
    
    size_t count = (last_n == 0 || last_n > samples_.size()) ? samples_.size() : last_n;
    double sum = 0.0;
    auto it = samples_.end() - count;
    while (it != samples_.end()) {
        sum += it->temperature_celsius;
        ++it;
    }
    return sum / static_cast<double>(count);
}

double ThermalHistory::max_temperature(size_t last_n) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (samples_.empty()) {
        return 0.0;
    }
    
    size_t count = (last_n == 0 || last_n > samples_.size()) ? samples_.size() : last_n;
    double max_temp = std::numeric_limits<double>::lowest();
    auto it = samples_.end() - count;
    while (it != samples_.end()) {
        max_temp = std::max(max_temp, it->temperature_celsius);
        ++it;
    }
    return max_temp;
}

double ThermalHistory::temperature_variance(size_t last_n) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (samples_.size() < 2) {
        return 0.0;
    }
    
    size_t count = (last_n == 0 || last_n > samples_.size()) ? samples_.size() : last_n;
    
    // Calculate mean
    double sum = 0.0;
    auto it = samples_.end() - count;
    while (it != samples_.end()) {
        sum += it->temperature_celsius;
        ++it;
    }
    double mean = sum / static_cast<double>(count);
    
    // Calculate variance
    double variance_sum = 0.0;
    it = samples_.end() - count;
    while (it != samples_.end()) {
        double diff = it->temperature_celsius - mean;
        variance_sum += diff * diff;
        ++it;
    }
    
    return variance_sum / static_cast<double>(count - 1);
}

} // namespace thermaldebt
