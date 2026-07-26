#include "util/logging.hpp"

#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>

namespace featac {

namespace {
std::mutex g_log_mutex;
LogLevel g_level = LogLevel::Info;

const char* level_str(LogLevel level) {
    switch (level) {
        case LogLevel::Debug: return "debug";
        case LogLevel::Info: return "info";
        case LogLevel::Warn: return "warn";
        case LogLevel::Error: return "error";
    }
    return "info";
}

bool should_log(LogLevel level) {
    return static_cast<int>(level) >= static_cast<int>(g_level);
}
}  // namespace

void set_log_level(const std::string& level) {
    if (level == "debug") g_level = LogLevel::Debug;
    else if (level == "warn") g_level = LogLevel::Warn;
    else if (level == "error") g_level = LogLevel::Error;
    else g_level = LogLevel::Info;
}

void log_json(LogLevel level, const std::string& message,
              const std::string& key, const std::string& value) {
    if (!should_log(level)) return;

    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;
    const auto tt = std::chrono::system_clock::to_time_t(now);

    std::ostringstream oss;
    oss << std::put_time(std::gmtime(&tt), "%Y-%m-%dT%H:%M:%S")
        << '.' << std::setfill('0') << std::setw(3) << ms.count() << 'Z';

    std::lock_guard<std::mutex> lock(g_log_mutex);
    std::cerr << "{\"timestamp\":\"" << oss.str()
              << "\",\"level\":\"" << level_str(level)
              << "\",\"message\":\"" << message << '"';
    if (!key.empty()) {
        std::cerr << ",\"" << key << "\":\"" << value << '"';
    }
    std::cerr << '}' << std::endl;
}

}  // namespace featac
