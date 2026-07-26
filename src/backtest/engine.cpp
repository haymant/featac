#include "backtest/engine.hpp"
#include "backtest/performance.hpp"
#include "models/types.hpp"
#include "util/logging.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace featac {

BacktestEngine::BacktestEngine(std::shared_ptr<DuckDBManager> cache,
                               std::shared_ptr<IndicatorService> service)
    : cache_(std::move(cache))
    , service_(std::move(service))
{
}

// ---------------------------------------------------------------------------
// Load aligned features — query indicators + OHLCV for all symbols, pivoted
// by date, returning a matrix indexed by [symbol_idx][date_idx].
// ---------------------------------------------------------------------------
AlignedFeatures BacktestEngine::load_aligned_features(const BacktestConfig& config) {
    AlignedFeatures af;

    // Get registered symbols, optionally filtered by market
    auto all_symbols = cache_->get_all_symbols();
    if (all_symbols.empty()) {
        LOG_ERROR("No symbols registered. Use 'symbols --add' first.");
        return af;
    }

    // Filter by market if specified
    std::vector<std::string> symbols;
    for (const auto& sym : all_symbols) {
        std::string m = cache_->get_market(sym);
        if (config.market.empty() || m == config.market) {
            symbols.push_back(sym);
        }
    }

    if (symbols.empty()) {
        LOG_ERROR("No symbols found for market: " + config.market);
        return af;
    }

    // Build a set of default indicators (all)
    auto indicators = default_all_indicators();

    // For each symbol, pre-compute indicators if not already cached.
    auto indicator_specs = parse_indicator_list(indicators);
    for (const auto& sym : symbols) {
        auto rows = cache_->get_indicators_with_ohlcv(sym, config.interval,
                                                       config.from, config.to,
                                                       indicator_specs);
        if (rows.empty()) {
            LOG_WARN("No indicator data for " + sym + " in range");
        }
    }

    // Collect all unique dates across all symbols
    std::unordered_set<std::string> date_set;
    std::vector<std::vector<IndicatorRow>> all_rows;
    for (const auto& sym : symbols) {
        auto rows = cache_->get_indicators_with_ohlcv(sym, config.interval,
                                                       config.from, config.to,
                                                       indicator_specs);
        all_rows.push_back(std::move(rows));
        for (const auto& row : all_rows.back()) {
            date_set.insert(row.date);
        }
    }

    if (date_set.empty()) {
        LOG_ERROR("No data found for the given range");
        return af;
    }

    // Sort dates chronologically
    af.dates.assign(date_set.begin(), date_set.end());
    std::sort(af.dates.begin(), af.dates.end());

    // Build feature names: all indicator columns (excluding OHLCV and date)
    std::unordered_set<std::string> feat_set;
    for (size_t s = 0; s < symbols.size(); ++s) {
        for (const auto& row : all_rows[s]) {
            for (const auto& [k, v] : row.values) {
                if (k != "date" && k != "open" && k != "high" && k != "low"
                    && k != "close" && k != "volume" && k != "adjusted_close") {
                    feat_set.insert(k);
                }
            }
        }
    }
    af.feature_names.assign(feat_set.begin(), feat_set.end());
    std::sort(af.feature_names.begin(), af.feature_names.end());

    // Build map: symbol → {date → {feat → value, close → value}}
    struct SymbolData {
        std::unordered_map<std::string, std::unordered_map<std::string, double>> features;
        std::unordered_map<std::string, double> closes;
    };
    std::unordered_map<std::string, SymbolData> data_map;

    for (size_t s = 0; s < symbols.size(); ++s) {
        auto& sd = data_map[symbols[s]];
        for (const auto& row : all_rows[s]) {
            auto& by_date = sd.features[row.date];
            for (const auto& [k, v] : row.values) {
                if (k == "close") {
                    sd.closes[row.date] = v;
                } else if (k != "date" && k != "open" && k != "high" && k != "low"
                           && k != "volume" && k != "adjusted_close") {
                    by_date[k] = v;
                }
            }
            if (sd.closes.find(row.date) == sd.closes.end()) {
                auto close_it = row.values.find("close");
                if (close_it != row.values.end()) {
                    sd.closes[row.date] = close_it->second;
                }
            }
        }
    }

    // Build matrices
    af.symbols = symbols;
    af.feature_matrix.resize(symbols.size(),
        std::vector<std::vector<double>>(af.dates.size()));
    af.price_matrix.resize(symbols.size(),
        std::vector<double>(af.dates.size(), 0.0));

    for (size_t s = 0; s < symbols.size(); ++s) {
        auto& sd = data_map[symbols[s]];
        for (size_t d = 0; d < af.dates.size(); ++d) {
            const auto& date = af.dates[d];
            auto& feat_vec = af.feature_matrix[s][d];
            feat_vec.resize(af.feature_names.size(), 0.0);
            auto fit = sd.features.find(date);
            if (fit != sd.features.end()) {
                for (size_t f = 0; f < af.feature_names.size(); ++f) {
                    auto vit = fit->second.find(af.feature_names[f]);
                    if (vit != fit->second.end()) {
                        feat_vec[f] = vit->second;
                    }
                }
            }
            // Price
            auto pit = sd.closes.find(date);
            if (pit != sd.closes.end()) {
                af.price_matrix[s][d] = pit->second;
            }
        }
    }

    LOG_INFO("Loaded " + std::to_string(symbols.size()) + " symbols x "
             + std::to_string(af.dates.size()) + " dates x "
             + std::to_string(af.feature_names.size()) + " features");
    return af;
}

// ---------------------------------------------------------------------------
// Load benchmark — fetch historical close prices, normalize to starting cash
// ---------------------------------------------------------------------------
std::vector<double> BacktestEngine::load_benchmark(const BacktestConfig& config) {
    std::vector<double> nav_series;

    auto bars = cache_->get_historical_data(config.benchmark, config.interval,
                                            config.from, config.to);
    if (bars.empty()) {
        // Try fetching via service
        LOG_WARN("No benchmark data for " + config.benchmark
                 + ", trying to fetch...");
        try {
            service_->get_history({config.benchmark}, config.from, config.to,
                                 config.interval, config.source);
            bars = cache_->get_historical_data(config.benchmark, config.interval,
                                               config.from, config.to);
        } catch (const std::exception& ex) {
            LOG_WARN("Cannot fetch benchmark: " + std::string(ex.what()));
        }
    }

    if (bars.empty()) {
        LOG_WARN("No benchmark data available, using flat 0% return");
        return nav_series;
    }

    double init_nav = config.init_cash;
    double first_close = bars.front().close;
    if (first_close <= 0.0) return nav_series;

    for (const auto& bar : bars) {
        double bm_nav = (bar.close / first_close) * init_nav;
        nav_series.push_back(bm_nav);
    }

    LOG_INFO("Loaded benchmark " + config.benchmark + ": "
             + std::to_string(nav_series.size()) + " days");
    return nav_series;
}

// ---------------------------------------------------------------------------
// Write CSV output files
// ---------------------------------------------------------------------------
void BacktestEngine::write_csv_output(const std::string& dir,
                                      const Portfolio& portfolio,
                                      const PerformanceSummary& ps,
                                      const std::vector<SignalRecord>& signal_log) {
    fs::create_directories(dir);

    // Trade log
    {
        std::ofstream out(dir + "/trades.csv");
        out << "date,symbol,action,price,shares,value,commission,slippage,pnl\n";
        for (const auto& tr : portfolio.trades()) {
            out << tr.date << ","
                << tr.symbol << ","
                << tr.action << ","
                << std::fixed << std::setprecision(4) << tr.price << ","
                << tr.shares << ","
                << std::fixed << std::setprecision(2) << tr.value << ","
                << std::fixed << std::setprecision(2) << tr.commission << ","
                << std::fixed << std::setprecision(4) << tr.slippage << ","
                << std::fixed << std::setprecision(2) << tr.pnl << "\n";
        }
        LOG_INFO("Wrote " + dir + "/trades.csv");
    }

    // Daily NAV
    {
        std::ofstream out(dir + "/nav.csv");
        out << "date,cash,market_value,nav,daily_return,benchmark_nav,positions\n";
        for (const auto& dn : portfolio.daily_navs()) {
            out << dn.date << ","
                << std::fixed << std::setprecision(2) << dn.cash << ","
                << std::fixed << std::setprecision(2) << dn.market_value << ","
                << std::fixed << std::setprecision(2) << dn.nav << ","
                << std::fixed << std::setprecision(6) << dn.daily_return << ","
                << std::fixed << std::setprecision(2) << dn.benchmark_nav << ","
                << dn.position_count << "\n";
        }
        LOG_INFO("Wrote " + dir + "/nav.csv");
    }

    // Signal log
    if (!signal_log.empty()) {
        std::ofstream out(dir + "/signals.csv");
        out << "date,symbol,predicted_return,action,position_shares\n";
        for (const auto& sr : signal_log) {
            out << sr.date << ","
                << sr.symbol << ","
                << std::fixed << std::setprecision(8) << sr.predicted_return << ","
                << sr.action << ","
                << sr.position_shares << "\n";
        }
        LOG_INFO("Wrote " + dir + "/signals.csv (" + std::to_string(signal_log.size()) + " rows)");
    }
}

// ---------------------------------------------------------------------------
// Main backtest run
// ---------------------------------------------------------------------------
int BacktestEngine::run(const BacktestConfig& config) {
    LOG_INFO("Starting backtest: model=" + config.model_path
             + " from=" + config.from + " to=" + config.to
             + " market=" + (config.market.empty() ? "all" : config.market)
             + " topk=" + std::to_string(config.topk)
             + " cash=" + std::to_string(static_cast<long long>(config.init_cash)));

    // 1. Ensure indicators are computed for all symbols
    //    (this may trigger Yahoo Finance fetches)
    auto symbols = cache_->get_all_symbols();
    std::vector<std::string> filtered;
    for (const auto& sym : symbols) {
        std::string m = cache_->get_market(sym);
        if (config.market.empty() || m == config.market) {
            filtered.push_back(sym);
        }
    }

    if (filtered.empty()) {
        std::cerr << "No symbols registered" << (config.market.empty() ? "" : " for market " + config.market)
                  << ". Use 'symbols --add' first.\n";
        return 1;
    }

    // Ensure indicators are computed for all filtered symbols
    auto indicators = default_all_indicators();
    for (const auto& sym : filtered) {
        try {
            service_->get_indicators({sym}, config.from, config.to,
                                     config.interval, indicators, config.source);
        } catch (const std::exception& ex) {
            LOG_WARN("Error computing indicators for " + sym + ": " + ex.what());
        }
    }

    // 2. Load aligned features
    AlignedFeatures af = load_aligned_features(config);
    if (af.dates.empty() || af.symbols.empty()) {
        std::cerr << "Failed to load aligned features.\n";
        return 1;
    }

    // 3. Load model and predict
    ModelPredictor predictor;
    if (!predictor.load(config.model_path)) {
        std::cerr << "Failed to load model: " << config.model_path << "\n";
        return 1;
    }

    // Align feature names to model's expected names
    std::vector<std::string> aligned_feat_names = predictor.feature_names();
    // Remap feature matrix columns to model's order
    for (size_t s = 0; s < af.symbols.size(); ++s) {
        for (size_t d = 0; d < af.dates.size(); ++d) {
            std::vector<double> remapped(aligned_feat_names.size(), 0.0);
            for (size_t f = 0; f < af.feature_names.size(); ++f) {
                auto it = std::find(aligned_feat_names.begin(), aligned_feat_names.end(),
                                    af.feature_names[f]);
                if (it != aligned_feat_names.end()) {
                    size_t idx = it - aligned_feat_names.begin();
                    remapped[idx] = af.feature_matrix[s][d][f];
                }
            }
            af.feature_matrix[s][d] = std::move(remapped);
        }
    }
    af.feature_names = aligned_feat_names;

    // Batch predict
    std::string output_dir = config.csv_dir.empty() ? ".tmp" : config.csv_dir;
    fs::create_directories(output_dir);

    auto predictions = predictor.predict_from_data(
        af.dates, af.symbols, af.feature_names,
        af.feature_matrix, output_dir);

    if (predictions.empty()) {
        std::cerr << "Prediction failed. Check model and feature alignment.\n";
        return 1;
    }

    // 4. Load benchmark
    auto bench_nav = load_benchmark(config);

    // 5. Per-bar backtest loop
    Portfolio portfolio(config.init_cash);
    TopKStrategy strategy(config.topk);
    std::vector<SignalRecord> signal_log;

    for (size_t d = 0; d < af.dates.size(); ++d) {
        const auto& date = af.dates[d];

        // Build price map for this date
        std::unordered_map<std::string, double> prices;
        for (size_t s = 0; s < af.symbols.size(); ++s) {
            if (af.price_matrix[s][d] > 0.0) {
                prices[af.symbols[s]] = af.price_matrix[s][d];
            }
        }

        // Get predictions for this date
        std::unordered_map<std::string, double> preds;
        auto date_it = predictions.find(date);
        if (date_it != predictions.end()) {
            preds = date_it->second;
        }

        // Generate signals
        auto signals = strategy.generate_signals(preds, portfolio.positions());

        // Log signals for diagnostics
        for (const auto& sig : signals) {
            SignalRecord sr;
            sr.date = date;
            sr.symbol = sig.symbol;
            sr.action = (sig.action == Signal::BUY) ? "BUY"
                      : (sig.action == Signal::SELL) ? "SELL" : "HOLD";
            auto pit = preds.find(sig.symbol);
            sr.predicted_return = (pit != preds.end()) ? pit->second : 0.0;
            auto cpos = portfolio.positions().find(sig.symbol);
            sr.position_shares = (cpos != portfolio.positions().end()) ? cpos->second.shares : 0;
            signal_log.push_back(sr);
        }

        // Execute signals
        portfolio.execute(signals, prices, config.commission_pct, config.slippage_pct);

        // Mark-to-market
        double bm_nav = (d < bench_nav.size()) ? bench_nav[d] : portfolio.nav();
        portfolio.mark_to_market(prices, date, bm_nav);
    }

    // 6. Compute performance
    Performance perf;
    auto ps = perf.compute(portfolio);

    // 7. Output — always output results; --quiet only suppresses logs
    if (config.json_output) {
        std::cout << perf.to_json(ps, config.benchmark);
    } else if (!config.quiet) {
        std::cout << "\n## Backtest Results\n\n";
        std::cout << "Symbols: " << af.symbols.size()
                  << "  Range: " << config.from << " → " << config.to
                  << "  TopK: " << config.topk
                  << "  Initial Cash: $" << std::fixed << std::setprecision(0)
                  << config.init_cash << "\n\n";
        std::cout << perf.to_table(ps, config.benchmark) << "\n";
    }

    // 8. CSV output (if requested)
    if (!config.csv_dir.empty()) {
        write_csv_output(config.csv_dir, portfolio, ps, signal_log);
    }

    LOG_INFO("Backtest complete: "
             + std::to_string(ps.total_trades) + " trades, "
             + std::to_string(portfolio.daily_navs().size()) + " days, "
             + "return=" + std::to_string(ps.total_return_pct) + "%");
    return 0;
}

} // namespace featac
