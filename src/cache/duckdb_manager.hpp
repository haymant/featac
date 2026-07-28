#pragma once

#include "models/types.hpp"

#include <duckdb.hpp>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace featac {

class DuckDBManager {
public:
    DuckDBManager();
    ~DuckDBManager() = default;

    /// Register a symbol with its market (inserts into symbols table, creates
    /// persist directories). Market defaults to "US" if empty.
    /// Set persist_parquet=false during bulk load to avoid redundant writes.
    void register_symbol(const std::string& symbol, const std::string& market,
                         bool persist_parquet = true);

    /// Look up the market a symbol was registered with. Returns "US" if unknown.
    std::string get_market(const std::string& symbol) const;

    /// Delete a symbol and all associated data (historical, indicators, cache).
    void delete_symbol(const std::string& symbol);

    /// Return all registered symbols as a markdown table.
    std::string list_all_symbols() const;

    /// Return all symbol names. Used by --refresh.
    std::vector<std::string> get_all_symbols() const;

    /// Return the last fetch date for a symbol, or empty string.
    std::string get_last_fetch_date(const std::string& symbol) const;

    /// Upsert calendar entries for a given market/interval/timestamps.
    void upsert_calendar(const std::string& market, const std::string& interval,
                         const std::vector<std::string>& timestamps);

    bool has_historical_data(const std::string& symbol, const std::string& interval,
                             const std::string& from, const std::string& to) const;

    std::vector<OHLCVBar> get_historical_data(const std::string& symbol,
                                              const std::string& interval,
                                              const std::string& from,
                                              const std::string& to) const;

    void store_historical_data(const std::string& symbol, const std::string& interval,
                               const std::vector<OHLCVBar>& bars);

    /// Mark a historical data range as cached (records the user-requested range, not the market data range).
    void mark_history_cached(const std::string& symbol, const std::string& interval,
                             const std::string& from, const std::string& to);

    /// Returns true if the indicator spec has been computed for the entire [from, to] range.
    bool has_indicator(const std::string& symbol, const std::string& interval,
                       const std::string& from, const std::string& to,
                       const IndicatorSpec& spec) const;

    /// Mark an indicator as computed for the given range.
    void mark_indicator_cached(const std::string& symbol, const std::string& interval,
                               const IndicatorSpec& spec,
                               const std::string& from, const std::string& to);

    void store_indicators(const std::string& symbol, const std::string& interval,
                          const IndicatorSpec& spec,
                          const std::vector<IndicatorRow>& rows);

    /// Store all indicator values for multiple specs in a single batch INSERT.
    void store_all_indicators(const std::string& symbol, const std::string& interval,
                              const std::vector<IndicatorSpec>& specs,
                              const std::vector<IndicatorRow>& merged);

    std::vector<IndicatorRow> get_indicators_with_ohlcv(
        const std::string& symbol, const std::string& interval,
        const std::string& from, const std::string& to,
        const std::vector<IndicatorSpec>& specs) const;

    /// Return indicator metadata table formatted as markdown.
    std::string list_indicators() const;

    /// Sync the features table from indicators table + OHLCV fields.
    void sync_features();

    /// Persist features table to Parquet.
    void persist_features();

    /// Load features from Parquet on startup.
    void load_features_from_parquet();

    /// Return feature names as a markdown table.
    std::string list_features() const;

private:
    mutable std::mutex mutex_;
    std::unique_ptr<duckdb::DuckDB> db_;
    mutable std::unique_ptr<duckdb::Connection> conn_;
    std::string data_dir_;
    bool persist_ = false;
    mutable bool data_loaded_ = false;

    void init_schema();
    void load_metadata_from_parquet();
    void load_data_from_parquet();
    void load_symbol_data(const std::string& symbol) const;
    void ensure_data_loaded() const;

    /// Persist helpers — export per-symbol data to {market}/{type}/{symbol}.parquet.
    void persist_historical(const std::string& symbol);
    void persist_indicators(const std::string& symbol);
    void persist_cache_tracking();
    void persist_calendar();
    void persist_symbols();
};

}  // namespace featac
