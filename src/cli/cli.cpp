#include "cli/cli.hpp"

#include <iomanip>
#include <iostream>
#include <nlohmann/json.hpp>

namespace featac {

namespace {

nlohmann::json row_to_json(const IndicatorRow& row) {
    nlohmann::json j;
    j["date"] = row.date;
    for (const auto& [key, value] : row.values) {
        j[key] = value;
    }
    return j;
}

void print_table(const SymbolResponse& resp) {
    std::cout << "Symbol: " << resp.symbol << "  Interval: " << resp.interval
              << "  From: " << resp.from << "  To: " << resp.to << "\n\n";

    if (resp.data.empty()) {
        std::cout << "(no data)\n";
        return;
    }

    std::vector<std::string> columns = {"date"};
    for (const auto& [key, _] : resp.data.front().values) {
        columns.push_back(key);
    }

    for (const auto& col : columns) {
        std::cout << std::setw(14) << col;
    }
    std::cout << "\n" << std::string(columns.size() * 14, '-') << "\n";

    for (const auto& row : resp.data) {
        std::cout << std::setw(14) << row.date;
        for (size_t i = 1; i < columns.size(); ++i) {
            const auto it = row.values.find(columns[i]);
            if (it != row.values.end()) {
                std::cout << std::setw(14) << std::fixed << std::setprecision(4) << it->second;
            } else {
                std::cout << std::setw(14) << "-";
            }
        }
        std::cout << "\n";
    }
}

}  // namespace

int run_cli(const CliArgs& args, std::shared_ptr<IndicatorService> service) {
    try {
        std::vector<SymbolResponse> results;
        if (args.command == "indicators") {
            auto indicators = args.indicators;
            if (indicators.empty()) {
                indicators = {"SMA20", "EMA50", "RSI14", "MACD", "BOLLINGER20", "ATR14"};
            }
            results = service->get_indicators(args.symbols, args.from, args.to,
                                              args.interval, indicators);
        } else if (args.command == "history") {
            results = service->get_history(args.symbols, args.from, args.to, args.interval);
        } else {
            std::cerr << "Unknown command: " << args.command << "\n";
            return 1;
        }

        if (args.json_output) {
            nlohmann::json out = nlohmann::json::array();
            for (const auto& r : results) {
                nlohmann::json j;
                j["symbol"] = r.symbol;
                j["interval"] = r.interval;
                j["from"] = r.from;
                j["to"] = r.to;
                j["data"] = nlohmann::json::array();
                for (const auto& row : r.data) {
                    j["data"].push_back(row_to_json(row));
                }
                out.push_back(j);
            }
            if (results.size() == 1) {
                std::cout << out[0].dump(2) << "\n";
            } else {
                std::cout << out.dump(2) << "\n";
            }
        } else {
            for (const auto& r : results) {
                print_table(r);
                if (&r != &results.back()) std::cout << "\n";
            }
        }
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }
}

}  // namespace featac
