#include "config.hpp"
#include "thermal_monitor.hpp"
#include "thermal_predictor.hpp"
#include "mitigation_controller.hpp"
#include "process_scheduler.hpp"

#include <CLI/CLI.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/sinks/rotating_file_sink.h>

#include <atomic>
#include <csignal>
#include <iomanip>
#include <iostream>
#include <thread>

using namespace thermaldebt;

// Global flag for graceful shutdown
std::atomic<bool> g_running{true};

void signal_handler(int signal) {
    spdlog::info("Received signal {}, shutting down...", signal);
    g_running.store(false);
}

void setup_logging(const RuntimeConfig& config) {
    std::vector<spdlog::sink_ptr> sinks;
    
    // Console sink with colors
    auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    console_sink->set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
    sinks.push_back(console_sink);
    
    // File sink if specified
    if (!config.log_file.empty()) {
        auto file_sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
            config.log_file, 5 * 1024 * 1024, 3);
        file_sink->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] [%s:%#] %v");
        sinks.push_back(file_sink);
    }
    
    auto logger = std::make_shared<spdlog::logger>("thermaldebt", sinks.begin(), sinks.end());
    
    // Set log level
    if (config.log_level == "trace") {
        logger->set_level(spdlog::level::trace);
    } else if (config.log_level == "debug") {
        logger->set_level(spdlog::level::debug);
    } else if (config.log_level == "warn") {
        logger->set_level(spdlog::level::warn);
    } else if (config.log_level == "error") {
        logger->set_level(spdlog::level::err);
    } else {
        logger->set_level(spdlog::level::info);
    }
    
    spdlog::set_default_logger(logger);
    spdlog::flush_every(std::chrono::seconds(3));
}

void print_banner() {
    std::cout << R"(
  _____ _                            _ ____       _     _   
 |_   _| |__   ___ _ __ _ __ ___   _| |  _ \  ___| |__ | |_ 
   | | | '_ \ / _ \ '__| '_ ` _ \ / _` | | | |/ _ \ '_ \| __|
   | | | | | |  __/ |  | | | | | | (_| | |_| |  __/ |_) | |_ 
   |_| |_| |_|\___|_|  |_| |_| |_|\__,_|____/ \___|_.__/ \__|
                                                             
  CPU Thermal Prediction & Mitigation Engine v1.0.0
  Preventing thermal throttling before it happens
)" << std::endl;
}

void print_status(const SystemThermalSnapshot& snapshot,
                  const ThermalPrediction& prediction,
                  const MitigationController& controller,
                  bool verbose) {
    // Clear line and print status
    std::cout << "\r\033[K";  // Clear line
    
    // Color codes based on thermal state
    const char* color = "\033[32m";  // Green
    switch (snapshot.current_state) {
        case ThermalState::Elevated:
            color = "\033[33m";  // Yellow
            break;
        case ThermalState::Warning:
            color = "\033[38;5;208m";  // Orange
            break;
        case ThermalState::Critical:
        case ThermalState::Throttling:
            color = "\033[31m";  // Red
            break;
        default:
            break;
    }
    
    std::cout << color
              << std::fixed << std::setprecision(1)
              << "CPU: " << snapshot.cpu_package_temp << "°C"
              << " | Usage: " << snapshot.total_cpu_usage << "%"
              << " | State: " << thermal_state_to_string(snapshot.current_state)
              << "\033[0m";
    
    if (prediction.confidence > 0.5) {
        std::cout << " | Pred: " << prediction.predicted_temp_celsius << "°C";
        if (prediction.seconds_to_throttle < 60.0) {
            std::cout << " (throttle in " << prediction.seconds_to_throttle << "s)";
        }
    }
    
    if (controller.is_mitigation_active()) {
        std::cout << " | \033[35mMITIGATING\033[0m";
    }
    
    std::cout << std::flush;
    
    if (verbose) {
        std::cout << std::endl;
        std::cout << "  Rate: " << std::setprecision(2) 
                  << prediction.rate_of_change_per_second << "°C/s"
                  << " | Confidence: " << std::setprecision(0) 
                  << prediction.confidence * 100.0 << "%"
                  << " | Mitigated procs: " << controller.get_stats().successful_actions
                  << std::endl;
    }
}

int run_monitor(const RuntimeConfig& config) {
    spdlog::info("Starting thermal monitoring...");
    
    // Create components
    ThermalMonitor monitor(config);
    EnsemblePredictor predictor(config);
    ProcessScheduler scheduler(config);
    MitigationController controller(config, scheduler);
    
    // Initialize monitor
    if (!monitor.initialize()) {
        spdlog::error("Failed to initialize thermal monitor");
        return 1;
    }
    
    // Set up thermal update callback
    monitor.set_callback([&](const SystemThermalSnapshot& snapshot) {
        // Update predictor
        ThermalSample sample(
            snapshot.cpu_package_temp,
            snapshot.total_cpu_usage,
            snapshot.total_power_watts
        );
        predictor.update(sample);
        
        // Get prediction
        ThermalPrediction prediction = predictor.predict();
        
        // Process prediction for mitigation
        controller.process_prediction(prediction, snapshot);
        
        // Print status
        print_status(snapshot, prediction, controller, config.verbose);
    });
    
    // Set up mitigation callback
    controller.set_callback([&](const MitigationAction& action) {
        if (config.verbose) {
            spdlog::info("Mitigation action: {} - {} ({} processes)",
                        action.action_type, action.description, 
                        action.processes_affected);
        }
    });
    
    // Start monitoring
    monitor.start();
    
    spdlog::info("Monitoring active. Press Ctrl+C to stop.");
    std::cout << std::endl;
    
    // Main loop
    while (g_running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    // Cleanup
    std::cout << std::endl;
    monitor.stop();
    controller.release_all();
    
    // Print final statistics
    const auto& stats = controller.get_stats();
    auto runtime = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - stats.start_time).count();
    
    spdlog::info("=== Session Statistics ===");
    spdlog::info("Runtime: {:.1f} seconds", runtime);
    spdlog::info("Total mitigation actions: {}", stats.total_actions);
    spdlog::info("Successful mitigations: {}", stats.successful_actions);
    spdlog::info("Throttle events prevented: {}", stats.throttle_events_prevented);
    spdlog::info("Average temperature reduction: {:.1f}°C", stats.avg_temp_reduction);
    spdlog::info("Estimated throttle reduction: {:.0f}%", 
                 controller.get_throttle_reduction_estimate());
    
    return 0;
}

int run_benchmark(const RuntimeConfig& config) {
    spdlog::info("Running thermal prediction benchmark...");
    
    ThermalMonitor monitor(config);
    ThermalPredictor predictor(config);
    
    if (!monitor.initialize()) {
        spdlog::error("Failed to initialize thermal monitor");
        return 1;
    }
    
    // Collect samples for 30 seconds
    constexpr int BENCHMARK_SECONDS = 30;
    spdlog::info("Collecting thermal data for {} seconds...", BENCHMARK_SECONDS);
    
    monitor.start();
    
    std::vector<ThermalSample> samples;
    auto start_time = std::chrono::steady_clock::now();
    
    while (true) {
        auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - start_time).count();
        
        if (elapsed >= BENCHMARK_SECONDS) {
            break;
        }
        
        auto snapshot = monitor.get_current_snapshot();
        ThermalSample sample(
            snapshot.cpu_package_temp,
            snapshot.total_cpu_usage,
            snapshot.total_power_watts
        );
        samples.push_back(sample);
        predictor.update(sample);
        
        std::cout << "\rCollecting... " << std::fixed << std::setprecision(0)
                  << (elapsed / BENCHMARK_SECONDS * 100.0) << "%" << std::flush;
        
        std::this_thread::sleep_for(std::chrono::milliseconds(
            static_cast<int>(config.poll_interval_ms)));
    }
    
    monitor.stop();
    std::cout << std::endl;
    
    // Analyze prediction accuracy
    spdlog::info("Analyzing prediction accuracy...");
    
    size_t correct_predictions = 0;
    size_t total_predictions = 0;
    double total_error = 0.0;
    
    // Use first 70% for training, last 30% for testing
    size_t train_size = samples.size() * 7 / 10;
    
    ThermalPredictor test_predictor(config);
    for (size_t i = 0; i < train_size; ++i) {
        test_predictor.update(samples[i]);
    }
    
    for (size_t i = train_size; i < samples.size() - 50; ++i) {
        // Predict 5 seconds ahead
        auto prediction = test_predictor.predict(5.0);
        
        // Find actual temperature ~5 seconds later
        size_t future_idx = std::min(i + 50, samples.size() - 1);
        double actual_temp = samples[future_idx].temperature_celsius;
        
        double error = std::abs(prediction.predicted_temp_celsius - actual_temp);
        total_error += error;
        total_predictions++;
        
        if (error < 3.0) {  // Within 3°C is considered correct
            correct_predictions++;
        }
        
        test_predictor.update(samples[i]);
    }
    
    if (total_predictions > 0) {
        double accuracy = static_cast<double>(correct_predictions) / total_predictions * 100.0;
        double mae = total_error / total_predictions;
        
        spdlog::info("=== Benchmark Results ===");
        spdlog::info("Samples collected: {}", samples.size());
        spdlog::info("Predictions tested: {}", total_predictions);
        spdlog::info("Prediction accuracy (±3°C): {:.1f}%", accuracy);
        spdlog::info("Mean absolute error: {:.2f}°C", mae);
    }
    
    return 0;
}

int main(int argc, char** argv) {
    // Set up signal handlers
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    
    // CLI setup
    CLI::App app{"ThermalDebt - CPU Thermal Prediction & Mitigation Engine"};
    app.set_version_flag("-v,--version", "1.0.0");
    
    RuntimeConfig config;
    bool run_bench = false;
    bool show_status = false;
    
    // Global options
    app.add_option("-i,--interval", config.poll_interval_ms,
                   "Polling interval in milliseconds")
        ->default_val(Config::DEFAULT_POLL_INTERVAL_MS);
    
    app.add_option("-t,--throttle-temp", config.throttle_temp,
                   "Throttling temperature threshold (°C)")
        ->default_val(Config::THROTTLE_TEMP_CELSIUS);
    
    app.add_option("-w,--warning-temp", config.warning_temp,
                   "Warning temperature threshold (°C)")
        ->default_val(Config::WARNING_TEMP_CELSIUS);
    
    app.add_option("-p,--prediction-horizon", config.prediction_horizon,
                   "Prediction horizon in seconds")
        ->default_val(Config::PREDICTION_HORIZON_SECONDS);
    
    app.add_flag("-m,--no-mitigation", [&](int64_t) { 
        config.enable_mitigation = false; 
    }, "Disable automatic mitigation");
    
    app.add_flag("--verbose", config.verbose,
                 "Enable verbose output");
    
    app.add_option("-l,--log-file", config.log_file,
                   "Log file path");
    
    app.add_option("--log-level", config.log_level,
                   "Log level (trace, debug, info, warn, error)")
        ->default_val("info");
    
    // Subcommands
    auto* monitor_cmd = app.add_subcommand("monitor", "Start thermal monitoring (default)");
    monitor_cmd->fallthrough();
    
    auto* bench_cmd = app.add_subcommand("benchmark", "Run prediction accuracy benchmark");
    bench_cmd->callback([&]() { run_bench = true; });
    
    auto* status_cmd = app.add_subcommand("status", "Show current thermal status and exit");
    status_cmd->callback([&]() { show_status = true; });
    
    // Parse CLI
    CLI11_PARSE(app, argc, argv);
    
    // Setup logging
    setup_logging(config);
    
    // Print banner
    if (!show_status) {
        print_banner();
    }
    
    // Run appropriate mode
    if (show_status) {
        ThermalMonitor monitor(config);
        if (!monitor.initialize()) {
            spdlog::error("Failed to initialize thermal monitor");
            return 1;
        }
        
        monitor.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        
        auto snapshot = monitor.get_current_snapshot();
        monitor.stop();
        
        std::cout << "CPU Temperature: " << std::fixed << std::setprecision(1)
                  << snapshot.cpu_package_temp << "°C" << std::endl;
        std::cout << "CPU Usage: " << snapshot.total_cpu_usage << "%" << std::endl;
        std::cout << "Thermal State: " << thermal_state_to_string(snapshot.current_state) 
                  << std::endl;
        std::cout << "Throttling: " << (snapshot.is_throttling ? "Yes" : "No") << std::endl;
        
        return 0;
    }
    
    if (run_bench) {
        return run_benchmark(config);
    }
    
    return run_monitor(config);
}
