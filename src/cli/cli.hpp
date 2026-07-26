#pragma once

#include "models/types.hpp"
#include "service/indicator_service.hpp"

#include <memory>
#include <vector>

namespace featac {

struct CliArgs {
    std::string command;
    std::vector<std::string> symbols;
    std::string from;
    std::string to;
    std::string interval = "1d";
    std::string market;
    std::vector<std::string> indicators;
    bool json_output = false;
    bool csv_output = false;
    bool quiet = false;
    bool list_indicators = false;
    bool refresh = false;
    bool list_symbols = false;
    std::vector<std::string> add_symbols;
    std::vector<std::string> del_symbols;
    std::string source = "yf";
    int target_days = 0;   // forward-return window for ML target, 0 = none
};

int run_cli(const CliArgs& args, std::shared_ptr<IndicatorService> service);

}  // namespace featac
