#include "util/config.hpp"

#include <fstream>
#include <nlohmann/json.hpp>

namespace featac {

ServiceConfig load_config(const std::string& path) {
    ServiceConfig cfg;
    std::ifstream in(path);
    if (!in.is_open()) {
        return cfg;
    }

    nlohmann::json j;
    in >> j;

    if (j.contains("port")) cfg.port = j["port"].get<int>();
    if (j.contains("host")) cfg.host = j["host"].get<std::string>();
    if (j.contains("log_level")) cfg.log_level = j["log_level"].get<std::string>();
    if (j.contains("default_indicators") && j["default_indicators"].is_array()) {
        cfg.default_indicators.clear();
        for (const auto& item : j["default_indicators"]) {
            cfg.default_indicators.push_back(item.get<std::string>());
        }
    }
    return cfg;
}

}  // namespace featac
