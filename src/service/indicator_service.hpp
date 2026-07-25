#pragma once

#include "cache/duckdb_manager.hpp"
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

    std::string list_indicators() const {
        return cache_->list_indicators();
    }

    std::vector<SymbolResponse> get_indicators(
        const std::vector<std::string>& symbols,
        const std::string& from,
        const std::string& to,
        const std::string& interval,
        const std::vector<std::string>& indicator_names);

    std::vector<SymbolResponse> get_history(
        const std::vector<std::string>& symbols,
        const std::string& from,
        const std::string& to,
        const std::string& interval);

private:
    std::shared_ptr<DuckDBManager> cache_;
    YahooClient yahoo_;

    std::vector<OHLCVBar> ensure_history(const std::string& symbol,
                                         const std::string& interval,
                                         const std::string& from,
                                         const std::string& to);

    void ensure_indicators(const std::string& symbol,
                           const std::string& interval,
                           const std::string& from,
                           const std::string& to,
                           const std::vector<OHLCVBar>& bars,
                           const std::vector<IndicatorSpec>& specs);
};

}  // namespace featac
