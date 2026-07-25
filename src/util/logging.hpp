#pragma once

#include <string>

namespace featac {

enum class LogLevel { Debug, Info, Warn, Error };

void set_log_level(const std::string& level);
void log_json(LogLevel level, const std::string& message,
              const std::string& key = "", const std::string& value = "");

#define LOG_INFO(msg) featac::log_json(featac::LogLevel::Info, msg)
#define LOG_WARN(msg) featac::log_json(featac::LogLevel::Warn, msg)
#define LOG_ERROR(msg) featac::log_json(featac::LogLevel::Error, msg)
#define LOG_DEBUG(msg) featac::log_json(featac::LogLevel::Debug, msg)

}  // namespace featac
