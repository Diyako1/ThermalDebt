#include "thermal_monitor.hpp"

#include <spdlog/spdlog.h>

#include <mach/mach.h>
#include <mach/processor_info.h>
#include <mach/mach_host.h>
#include <IOKit/IOKitLib.h>
#include <CoreFoundation/CoreFoundation.h>

#include <cstring>
#include <thread>

namespace thermaldebt {

// SMC key structure
struct SMCKeyData {
    uint32_t key;
    uint8_t  vers[6];
    uint8_t  pLimitData;
    uint8_t  keyInfo[8];
    uint8_t  result;
    uint8_t  status;
    uint8_t  data8;
    uint32_t data32;
    uint8_t  bytes[32];
};

// SMC commands
static constexpr uint32_t SMC_CMD_READ_BYTES = 5;
static constexpr uint32_t SMC_CMD_READ_KEYINFO = 9;

// Convert 4-char key to uint32
static uint32_t smc_key_to_uint32(const char* key) {
    return (static_cast<uint32_t>(key[0]) << 24) |
           (static_cast<uint32_t>(key[1]) << 16) |
           (static_cast<uint32_t>(key[2]) << 8) |
           static_cast<uint32_t>(key[3]);
}

ThermalMonitor::ThermalMonitor(const RuntimeConfig& config)
    : config_(config)
    , history_(Config::THERMAL_HISTORY_SIZE) {}

ThermalMonitor::~ThermalMonitor() {
    stop();
    close_smc_connection();
}

bool ThermalMonitor::initialize() {
    if (initialized_.load()) {
        return true;
    }
    
    if (!open_smc_connection()) {
        spdlog::warn("Could not open SMC connection, using fallback thermal monitoring");
        // Continue anyway - we'll use fallback methods
    }
    
    // Initialize CPU usage tracking
    calculate_cpu_usage();
    
    initialized_.store(true);
    spdlog::info("Thermal monitor initialized");
    return true;
}

bool ThermalMonitor::open_smc_connection() {
    io_service_t service = IOServiceGetMatchingService(
        kIOMainPortDefault,
        IOServiceMatching("AppleSMC")
    );
    
    if (!service) {
        spdlog::debug("AppleSMC service not found");
        return false;
    }
    
    kern_return_t result = IOServiceOpen(service, mach_task_self(), 0, &smc_connection_);
    IOObjectRelease(service);
    
    if (result != KERN_SUCCESS) {
        spdlog::debug("Failed to open SMC connection: {}", result);
        return false;
    }
    
    spdlog::debug("SMC connection opened successfully");
    return true;
}

void ThermalMonitor::close_smc_connection() {
    if (smc_connection_) {
        IOServiceClose(smc_connection_);
        smc_connection_ = 0;
    }
}

uint32_t ThermalMonitor::read_smc_key(const char* key, void* buffer, size_t buffer_size) {
    if (!smc_connection_) {
        return 0;
    }
    
    SMCKeyData input{};
    SMCKeyData output{};
    
    input.key = smc_key_to_uint32(key);
    input.data8 = SMC_CMD_READ_KEYINFO;
    
    size_t output_size = sizeof(SMCKeyData);
    kern_return_t result = IOConnectCallStructMethod(
        smc_connection_,
        2,  // kSMCHandleYPCEvent
        &input,
        sizeof(SMCKeyData),
        &output,
        &output_size
    );
    
    if (result != KERN_SUCCESS) {
        return 0;
    }
    
    // Now read the actual data
    input.data8 = SMC_CMD_READ_BYTES;
    std::memcpy(input.keyInfo, output.keyInfo, sizeof(input.keyInfo));
    
    output_size = sizeof(SMCKeyData);
    result = IOConnectCallStructMethod(
        smc_connection_,
        2,
        &input,
        sizeof(SMCKeyData),
        &output,
        &output_size
    );
    
    if (result != KERN_SUCCESS) {
        return 0;
    }
    
    size_t copy_size = std::min(buffer_size, sizeof(output.bytes));
    std::memcpy(buffer, output.bytes, copy_size);
    
    return static_cast<uint32_t>(copy_size);
}

double ThermalMonitor::read_smc_temperature(const char* key) {
    uint8_t buffer[32] = {0};
    uint32_t bytes_read = read_smc_key(key, buffer, sizeof(buffer));
    
    if (bytes_read < 2) {
        return -1.0;
    }
    
    // SMC temperatures are typically in sp78 format (signed 7.8 fixed point)
    // or flt format (float)
    int16_t raw_temp = (static_cast<int16_t>(buffer[0]) << 8) | buffer[1];
    double temp = static_cast<double>(raw_temp) / 256.0;
    
    // Sanity check
    if (temp < -20.0 || temp > 150.0) {
        return -1.0;
    }
    
    return temp;
}

void ThermalMonitor::start() {
    if (running_.load()) {
        return;
    }
    
    if (!initialized_.load()) {
        if (!initialize()) {
            spdlog::error("Failed to initialize thermal monitor");
            return;
        }
    }
    
    running_.store(true);
    monitor_thread_ = std::make_unique<std::thread>(&ThermalMonitor::monitoring_loop, this);
    spdlog::info("Thermal monitoring started (interval: {}ms)", config_.poll_interval_ms);
}

void ThermalMonitor::stop() {
    running_.store(false);
    if (monitor_thread_ && monitor_thread_->joinable()) {
        monitor_thread_->join();
    }
    monitor_thread_.reset();
    spdlog::info("Thermal monitoring stopped");
}

void ThermalMonitor::monitoring_loop() {
    while (running_.load()) {
        auto start_time = std::chrono::steady_clock::now();
        
        // Read thermal sensors
        SystemThermalSnapshot snapshot = read_thermal_sensors();
        
        // Update current snapshot
        {
            std::lock_guard<std::mutex> lock(snapshot_mutex_);
            current_snapshot_ = snapshot;
        }
        
        // Add to history
        ThermalSample sample(
            snapshot.cpu_package_temp,
            snapshot.total_cpu_usage,
            snapshot.total_power_watts
        );
        history_.push(sample);
        
        // Invoke callback if registered
        if (callback_) {
            callback_(snapshot);
        }
        
        // Sleep for remaining interval
        auto elapsed = std::chrono::steady_clock::now() - start_time;
        auto sleep_time = std::chrono::duration<double, std::milli>(config_.poll_interval_ms) - elapsed;
        if (sleep_time.count() > 0) {
            std::this_thread::sleep_for(sleep_time);
        }
    }
}

SystemThermalSnapshot ThermalMonitor::read_thermal_sensors() {
    SystemThermalSnapshot snapshot;
    snapshot.timestamp = std::chrono::steady_clock::now();
    
    // Try to read CPU temperature from SMC
    double cpu_temp = read_smc_temperature(Config::SMC_KEY_CPU_DIE);
    if (cpu_temp < 0) {
        cpu_temp = read_smc_temperature(Config::SMC_KEY_CPU_PROXIMITY);
    }
    if (cpu_temp < 0) {
        cpu_temp = read_smc_temperature(Config::SMC_KEY_CPU_HEATSINK);
    }
    
    // Fallback: Use thermal pressure API or estimate from CPU usage
    if (cpu_temp < 0) {
        // On newer macOS, we can use IOHIDEventSystemClient for thermal pressure
        // For now, estimate based on CPU usage (rough approximation)
        double cpu_usage = calculate_cpu_usage();
        // Rough estimation: idle ~45°C, full load ~95°C
        cpu_temp = 45.0 + (cpu_usage / 100.0) * 50.0;
        spdlog::trace("Using estimated CPU temperature: {:.1f}°C", cpu_temp);
    }
    
    snapshot.cpu_package_temp = cpu_temp;
    
    // Try to read GPU temperature
    double gpu_temp = read_smc_temperature(Config::SMC_KEY_GPU_PROXIMITY);
    snapshot.gpu_temp = (gpu_temp > 0) ? gpu_temp : cpu_temp * 0.9;
    
    // Get CPU usage
    snapshot.total_cpu_usage = calculate_cpu_usage();
    
    // Determine thermal state
    snapshot.current_state = determine_thermal_state(cpu_temp);
    snapshot.is_throttling = detect_throttling();
    
    return snapshot;
}

double ThermalMonitor::calculate_cpu_usage() {
    std::lock_guard<std::mutex> lock(cpu_mutex_);
    
    natural_t num_cpus = 0;
    processor_info_array_t cpu_info;
    mach_msg_type_number_t num_cpu_info;
    
    kern_return_t result = host_processor_info(
        mach_host_self(),
        PROCESSOR_CPU_LOAD_INFO,
        &num_cpus,
        &cpu_info,
        &num_cpu_info
    );
    
    if (result != KERN_SUCCESS) {
        spdlog::warn("Failed to get CPU info: {}", result);
        return 0.0;
    }
    
    uint64_t total_ticks = 0;
    uint64_t idle_ticks = 0;
    
    for (natural_t i = 0; i < num_cpus; ++i) {
        auto* info = reinterpret_cast<processor_cpu_load_info_data_t*>(
            cpu_info + i * CPU_STATE_MAX
        );
        total_ticks += info->cpu_ticks[CPU_STATE_USER];
        total_ticks += info->cpu_ticks[CPU_STATE_SYSTEM];
        total_ticks += info->cpu_ticks[CPU_STATE_NICE];
        total_ticks += info->cpu_ticks[CPU_STATE_IDLE];
        idle_ticks += info->cpu_ticks[CPU_STATE_IDLE];
    }
    
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(cpu_info),
                  num_cpu_info * sizeof(integer_t));
    
    double usage = 0.0;
    if (prev_total_ticks_ > 0) {
        uint64_t total_delta = total_ticks - prev_total_ticks_;
        uint64_t idle_delta = idle_ticks - prev_idle_ticks_;
        if (total_delta > 0) {
            usage = 100.0 * (1.0 - static_cast<double>(idle_delta) / static_cast<double>(total_delta));
        }
    }
    
    prev_total_ticks_ = total_ticks;
    prev_idle_ticks_ = idle_ticks;
    
    return std::max(0.0, std::min(100.0, usage));
}

ThermalState ThermalMonitor::determine_thermal_state(double temperature) const {
    if (temperature >= config_.critical_temp) {
        return ThermalState::Throttling;
    } else if (temperature >= config_.throttle_temp) {
        return ThermalState::Critical;
    } else if (temperature >= config_.warning_temp) {
        return ThermalState::Warning;
    } else if (temperature >= Config::SAFE_TEMP_CELSIUS) {
        return ThermalState::Elevated;
    }
    return ThermalState::Normal;
}

bool ThermalMonitor::detect_throttling() const {
    // Check if CPU frequency is reduced
    // On macOS, we can detect this through various means
    
    // Method 1: Check thermal pressure via IOKit
    io_registry_entry_t root = IORegistryEntryFromPath(
        kIOMainPortDefault,
        "IOService:/AppleARMPE/arm-io"
    );
    
    if (root) {
        CFTypeRef thermal_pressure = IORegistryEntryCreateCFProperty(
            root,
            CFSTR("thermal-pressure"),
            kCFAllocatorDefault,
            0
        );
        
        if (thermal_pressure) {
            if (CFGetTypeID(thermal_pressure) == CFNumberGetTypeID()) {
                int pressure = 0;
                CFNumberGetValue(static_cast<CFNumberRef>(thermal_pressure),
                                kCFNumberIntType, &pressure);
                CFRelease(thermal_pressure);
                IOObjectRelease(root);
                return pressure > 0;
            }
            CFRelease(thermal_pressure);
        }
        IOObjectRelease(root);
    }
    
    // Method 2: Infer from temperature
    auto snapshot = get_current_snapshot();
    return snapshot.cpu_package_temp >= config_.throttle_temp;
}

SystemThermalSnapshot ThermalMonitor::get_current_snapshot() const {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    return current_snapshot_;
}

ThermalState ThermalMonitor::get_current_state() const {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    return current_snapshot_.current_state;
}

bool ThermalMonitor::is_throttling() const {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    return current_snapshot_.is_throttling;
}

double ThermalMonitor::get_cpu_usage() const {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    return current_snapshot_.total_cpu_usage;
}

} // namespace thermaldebt
