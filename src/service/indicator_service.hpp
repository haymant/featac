#pragma once

#include "cache/duckdb_manager.hpp"
#include "fetcher/alpaca_client.hpp"
#include "fetcher/yahoo_client.hpp"
#include "indicators/calculator.hpp"
#include "models/types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace featac {

class IndicatorService {
public:
    IndicatorService();

    void register_symbol(const std::string& symbol, const std::string& market) {
        cache_->register_symbol(symbol, market);
    }

    void delete_symbol(const std::string& symbol) {
        cache_->delete_symbol(symbol);
    }

    std::string list_symbols() const {
        return cache_->list_all_symbols();
    }

    std::vector<std::string> get_all_symbols() const {
        return cache_->get_all_symbols();
    }

    std::string get_last_fetch_date(const std::string& symbol) const {
        return cache_->get_last_fetch_date(symbol);
    }

    std::string list_indicators() const {
        return cache_->list_indicators();
    }

    std::vector<SymbolResponse> get_indicators(
        const std::vector<std::string>& symbols,
        const std::string& from,
        const std::string& to,
        const std::string& interval,
        const std::vector<std::string>& indicator_names,
        const std::string& source = "yf");

    std::vector<SymbolResponse> get_history(
        const std::vector<std::string>& symbols,
        const std::string& from,
        const std::string& to,
        const std::string& interval,
        const std::string& source = "yf");

    /// Sync the materialised features table.
    void sync_features() { cache_->sync_features(); }

    /// Return feature names as a markdown table.
    std::string list_features() const { return cache_->list_features(); }

    /// Access cache directly (for backtesting engine).
    std::shared_ptr<DuckDBManager> cache() const { return cache_; }

private:
    std::shared_ptr<DuckDBManager> cache_;
    YahooClient yahoo_;
    AlpacaClient alpaca_;

    std::vector<OHLCVBar> ensure_history(const std::string& symbol,
                                         const std::string& interval,
                                         const std::string& from,
                                         const std::string& to,
                                         const std::string& source);

    void ensure_indicators(const std::string& symbol,
                           const std::string& interval,
                           const std::string& from,
                           const std::string& to,
                           const std::vector<OHLCVBar>& bars,
                           const std::vector<IndicatorSpec>& specs);
};

}  // namespace featac
