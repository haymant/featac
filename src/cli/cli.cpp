#include "cli/cli.hpp"

#include "backtest/engine.hpp"
#include "util/logging.hpp"

#include <ctime>
#include <iomanip>
#include <iostream>
#include <nlohmann/json.hpp>
#include <unordered_set>

namespace featac {

namespace {

const std::unordered_set<std::string> kOHLCVFields = {
    "open", "high", "low", "close", "volume", "adjusted_close"
};

bool is_indicator_field(const std::string& name) {
    return kOHLCVFields.find(name) == kOHLCVFields.end();
}

nlohmann::json row_to_json(const IndicatorRow& row, bool indicators_only) {
    nlohmann::json j;
    j["date"] = row.date;
    for (const auto& [key, value] : row.values) {
        if (indicators_only && !is_indicator_field(key)) continue;
        j[key] = value;
    }
    return j;
}

void print_table(const SymbolResponse& resp, bool indicators_only) {
    std::cout << "Symbol: " << resp.symbol << "  Interval: " << resp.interval
              << "  From: " << resp.from << "  To: " << resp.to << "\n\n";

    if (resp.data.empty()) {
        std::cout << "(no data)\n";
        return;
    }

    std::vector<std::string> columns = {"date"};
    // Collect all unique keys across all rows — the first row may not have
    // indicators that require warmup periods (SMA20, RSI14, etc.).
    std::unordered_set<std::string> seen;
    for (const auto& row : resp.data) {
        for (const auto& [key, _] : row.values) {
            if (indicators_only && !is_indicator_field(key)) continue;
            if (seen.insert(key).second) {
                columns.push_back(key);
            }
        }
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

int run_backtest(const BacktestConfig& config, std::shared_ptr<IndicatorService> service) {
    BacktestEngine engine(service->cache(), service);
    return engine.run(config);
}

// ---------------------------------------------------------------------------
// CLI runner
// ---------------------------------------------------------------------------

int run_cli(const CliArgs& args, std::shared_ptr<IndicatorService> service) {
    if (args.quiet) set_log_level("error");
    try {
        // --list: context-aware — features, indicators, or symbols
        if (args.list_indicators) {
            if (args.command == "features") {
                std::cout << service->list_features() << std::flush;
            } else if (args.command == "symbols") {
                std::cout << service->list_symbols() << std::flush;
            } else {
                std::cout << service->list_indicators() << std::flush;
            }
            return 0;
        }

        // --refresh: iterate all symbols, fetch missing data since last_fetch_date
        if (args.refresh) {
            auto all_syms = service->get_all_symbols();
            if (all_syms.empty()) {
                std::cerr << "No symbols in registry. Use 'symbols --add' first.\n";
                return 1;
            }
            // Determine fetch range: from max(last_fetch_date, 10 years ago) to today
            time_t now = std::time(nullptr);
            char today_buf[11];
            std::strftime(today_buf, sizeof(today_buf), "%Y-%m-%d", std::gmtime(&now));
            std::string today(today_buf);

            for (const auto& sym : all_syms) {
                std::string from = service->get_last_fetch_date(sym);
                if (from.empty()) {
                    // No last fetch — default to 10 years back
                    std::time_t ten_years = now - 10LL * 365 * 24 * 3600;
                    char buf[11];
                    std::strftime(buf, sizeof(buf), "%Y-%m-%d", std::gmtime(&ten_years));
                    from = buf;
                } else {
                    // Fetch from the day after last_fetch_date
                    from = from;
                }
                std::cout << "Refreshing " << sym << " from " << from << " to " << today << "\n";
                auto indicators = default_all_indicators();
                try {
                    service->get_indicators({sym}, from, today, "1d", indicators, args.source);
                } catch (const std::exception& ex) {
                    std::cerr << "  Error: " << ex.what() << "\n";
                }
            }
            return 0;
        }

        // backtest command
        if (args.command == "backtest") {
            BacktestConfig bt_config;
            bt_config.model_path = args.model_path;
            bt_config.from = args.from;
            bt_config.to = args.to;
            bt_config.market = args.market;
            bt_config.benchmark = args.benchmark;
            bt_config.topk = args.topk;
            bt_config.init_cash = args.init_cash;
            bt_config.interval = args.interval;
            bt_config.source = args.source;
            bt_config.csv_dir = args.csv_output ? ".tmp" : "";
            bt_config.json_output = args.json_output;
            bt_config.quiet = args.quiet;
            bt_config.commission_pct = args.commission_pct;
            bt_config.slippage_pct = args.slippage_pct;
            return run_backtest(bt_config, service);
        }

        // symbols --list / --add / --del
        if (args.command == "symbols") {
            if (!args.add_symbols.empty() || !args.del_symbols.empty()) {
                for (const auto& sym : args.add_symbols) {
                    std::string m = args.market;
                    if (m.empty()) m = detect_market(sym);
                    service->register_symbol(sym, m);
                    std::cout << "Added: " << sym << " (" << m << ")\n";
                }
                for (const auto& sym : args.del_symbols) {
                    service->delete_symbol(sym);
                    std::cout << "Deleted: " << sym << "\n";
                }
            } else {
                std::cout << service->list_symbols() << std::flush;
            }
            return 0;
        }

        // Process symbol additions/deletions for any command.
        for (const auto& sym : args.add_symbols) {
            std::string m = args.market;
            if (m.empty()) m = detect_market(sym);
            service->register_symbol(sym, m);
            std::cout << "Added: " << sym << " (" << m << ")\n";
        }
        for (const auto& sym : args.del_symbols) {
            service->delete_symbol(sym);
            std::cout << "Deleted: " << sym << "\n";
        }
        if (!args.add_symbols.empty() || !args.del_symbols.empty()) return 0;

        // Register all symbols — auto-detect market from symbol suffix when
        // no explicit --market was given (market stays at default "US").
        for (const auto& sym : args.symbols) {
            std::string m = args.market;
            if (m.empty()) m = detect_market(sym);
            service->register_symbol(sym, m);
        }

        std::vector<SymbolResponse> results;
        if (args.command == "indicators") {
            auto indicators = args.indicators;
            if (indicators.empty()) {
                indicators = default_all_indicators();
            }
            results = service->get_indicators(args.symbols, args.from, args.to,
                                              args.interval, indicators, args.source);
        } else if (args.command == "features") {
            if (args.list_features) {
                std::cout << service->list_features() << std::flush;
            } else if (args.sync_features) {
                service->sync_features();
                std::cout << "Features table synced.\n";
            } else {
                std::cerr << "Usage: featac features --list | featac features --sync\n";
                return 1;
            }
            return 0;
        } else if (args.command == "history") {
            results = service->get_history(args.symbols, args.from, args.to,
                                           args.interval, args.source);
        } else {
            std::cerr << "Unknown command: " << args.command << "\n";
            return 1;
        }

        const bool indicators_only = (args.command == "indicators");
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
                    j["data"].push_back(row_to_json(row, indicators_only));
                }
                out.push_back(j);
            }
            if (results.size() == 1) {
                std::cout << out[0].dump(2) << "\n";
            } else {
                std::cout << out.dump(2) << "\n";
            }
        } else if (args.csv_output && !results.empty()) {
            // CSV output with optional forward-return target.
            // Build unified column set from all results, emit header once.
            std::vector<std::string> cols = {"date"};
            {
                std::unordered_set<std::string> seen;
                for (const auto& r : results) {
                    for (const auto& row : r.data) {
                        for (const auto& [k, _] : row.values) {
                            if (k.rfind("target_", 0) == 0) continue;
                            if (is_indicator_field(k) && seen.insert(k).second)
                                cols.push_back(k);
                        }
                    }
                }
            }
            if (args.target_days > 0) {
                cols.push_back("target_" + std::to_string(args.target_days) + "d");
            }
            // Header
            for (size_t i = 0; i < cols.size(); ++i) {
                if (i) std::cout << ",";
                std::cout << cols[i];
            }
            std::cout << "\n";

            // Data rows for all symbols
            for (const auto& r : results) {
                const auto& data = r.data;
                for (size_t r_idx = 0; r_idx < data.size(); ++r_idx) {
                    const auto& row = data[r_idx];
                    std::cout << row.date;
                    // Print indicator columns; skip the last column if it's
                    // target_Nd (printed separately in the next block).
                    size_t loop_end = cols.size();
                    if (args.target_days > 0) loop_end = cols.size() - 1;
                    for (size_t c = 1; c < loop_end; ++c) {
                        std::cout << ",";
                        auto it = row.values.find(cols[c]);
                        if (it != row.values.end()) {
                            std::cout << std::fixed << std::setprecision(8) << it->second;
                        }
                    }
                    // Target: forward return
                    if (args.target_days > 0) {
                        std::cout << ",";
                        auto close_it = row.values.find("close");
                        size_t fwd = r_idx + static_cast<size_t>(args.target_days);
                        if (fwd < data.size() && close_it != row.values.end()) {
                            auto fwd_close = data[fwd].values.find("close");
                            if (fwd_close != data[fwd].values.end() && close_it->second != 0.0) {
                                double ret = (fwd_close->second - close_it->second) / close_it->second;
                                std::cout << std::fixed << std::setprecision(8) << ret;
                            }
                        }
                    }
                    std::cout << "\n";
                }
            }
        } else {
            for (const auto& r : results) {
                print_table(r, indicators_only);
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
