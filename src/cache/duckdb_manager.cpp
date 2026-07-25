#include "cache/duckdb_manager.hpp"

#include "util/logging.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <stdexcept>

namespace featac {
namespace fs = std::filesystem;

DuckDBManager::DuckDBManager() : db_(std::make_unique<duckdb::DuckDB>(":memory:")),
                                  conn_(std::make_unique<duckdb::Connection>(*db_)) {
    const char* env = std::getenv("FEATAC_DATA_DIR");
    if (env && env[0] != '\0') {
        data_dir_ = env;
        persist_ = true;
        fs::create_directories(data_dir_ + "/historical");
        fs::create_directories(data_dir_ + "/indicators");
        LOG_INFO("Persisting cache to Parquet files in: " + data_dir_);
    } else {
        LOG_DEBUG("Using in-memory DuckDB (set FEATAC_DATA_DIR for Parquet persistence)");
    }
    init_schema();
    if (persist_) {
        load_from_parquet();
    }
}

void DuckDBManager::init_schema() {
    conn_->Query(R"(
        CREATE TABLE IF NOT EXISTS historical_data (
            symbol VARCHAR NOT NULL,
            timestamp TIMESTAMP NOT NULL,
            open DOUBLE,
            high DOUBLE,
            low DOUBLE,
            close DOUBLE,
            volume BIGINT,
            adjusted_close DOUBLE,
            interval VARCHAR NOT NULL,
            PRIMARY KEY (symbol, timestamp, interval)
        )
    )");

    conn_->Query(R"(
        CREATE TABLE IF NOT EXISTS indicators (
            symbol VARCHAR NOT NULL,
            timestamp TIMESTAMP NOT NULL,
            indicator_name VARCHAR NOT NULL,
            value DOUBLE,
            parameters VARCHAR,
            interval VARCHAR NOT NULL,
            PRIMARY KEY (symbol, timestamp, indicator_name, interval)
        )
    )");

    // Tracks the user-requested date ranges that have been fetched/computed.
    // This decouples caching decisions from actual market data rows,
    // so holiday boundaries don't trigger unnecessary re-fetches.
    conn_->Query(R"(
        CREATE TABLE IF NOT EXISTS cache_tracking (
            cache_key VARCHAR NOT NULL,
            from_date DATE NOT NULL,
            to_date DATE NOT NULL,
            PRIMARY KEY (cache_key, from_date, to_date)
        )
    )");
}

void DuckDBManager::load_from_parquet() {
    // Load per-symbol historical Parquet files into the in-memory table.
    const std::string hist_dir = data_dir_ + "/historical";
    if (fs::exists(hist_dir)) {
        for (const auto& entry : fs::directory_iterator(hist_dir)) {
            if (entry.path().extension() == ".parquet") {
                const auto path = entry.path().string();
                conn_->Query("INSERT INTO historical_data SELECT * FROM read_parquet('" + path + "')");
                LOG_DEBUG("Loaded historical Parquet: " + path);
            }
        }
    }

    // Load per-symbol indicator Parquet files.
    const std::string ind_dir = data_dir_ + "/indicators";
    if (fs::exists(ind_dir)) {
        for (const auto& entry : fs::directory_iterator(ind_dir)) {
            if (entry.path().extension() == ".parquet") {
                const auto path = entry.path().string();
                conn_->Query("INSERT INTO indicators SELECT * FROM read_parquet('" + path + "')");
                LOG_DEBUG("Loaded indicators Parquet: " + path);
            }
        }
    }

    // Load cache tracking (single file).
    const std::string cache_file = data_dir_ + "/cache_tracking.parquet";
    if (fs::exists(cache_file)) {
        conn_->Query("INSERT INTO cache_tracking SELECT * FROM read_parquet('" + cache_file + "')");
        LOG_DEBUG("Loaded cache_tracking Parquet");
    }
}

// ---------------------------------------------------------------------------
// Persist helpers — export a per-symbol subset to a single Parquet file.
// DuckDB's COPY TO refuses to overwrite, so we remove the file first.
// ---------------------------------------------------------------------------

void DuckDBManager::persist_historical(const std::string& symbol) {
    const std::string path = data_dir_ + "/historical/" + symbol + ".parquet";
    std::remove(path.c_str());
    conn_->Query(
        "COPY (SELECT * FROM historical_data WHERE symbol='" + symbol + "') TO '"
        + path + "' (FORMAT PARQUET)");
}

void DuckDBManager::persist_indicators(const std::string& symbol) {
    const std::string path = data_dir_ + "/indicators/" + symbol + ".parquet";
    std::remove(path.c_str());
    conn_->Query(
        "COPY (SELECT * FROM indicators WHERE symbol='" + symbol + "') TO '"
        + path + "' (FORMAT PARQUET)");
}

void DuckDBManager::persist_cache_tracking() {
    const std::string path = data_dir_ + "/cache_tracking.parquet";
    std::remove(path.c_str());
    conn_->Query("COPY cache_tracking TO '" + path + "' (FORMAT PARQUET)");
}

bool DuckDBManager::has_historical_data(const std::string& symbol,
                                        const std::string& interval,
                                        const std::string& from,
                                        const std::string& to) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string key = symbol + "|" + interval + "|history";
    auto result = conn_->Query(
        "SELECT COUNT(*) FROM cache_tracking WHERE cache_key = '" + key + "'"
        " AND from_date <= DATE('" + from + "') AND to_date >= DATE('" + to + "')");
    return !result->HasError() && result->RowCount() > 0
        && result->GetValue(0, 0).GetValue<int64_t>() > 0;
}

std::vector<OHLCVBar> DuckDBManager::get_historical_data(
    const std::string& symbol, const std::string& interval,
    const std::string& from, const std::string& to) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ostringstream sql;
    sql << "SELECT CAST(timestamp AS VARCHAR), open, high, low, close, volume, adjusted_close "
        << "FROM historical_data WHERE symbol = '" << symbol
        << "' AND interval = '" << interval
        << "' AND timestamp >= '" << from << "' AND timestamp <= '" << to << " 23:59:59'"
        << " ORDER BY timestamp ASC";

    auto result = conn_->Query(sql.str());
    std::vector<OHLCVBar> bars;
    if (result->HasError()) return bars;

    for (idx_t i = 0; i < result->RowCount(); ++i) {
        OHLCVBar bar;
        const auto ts_str = result->GetValue(0, i).ToString();
        bar.date = ts_str.substr(0, 10);
        bar.open = result->GetValue(1, i).GetValue<double>();
        bar.high = result->GetValue(2, i).GetValue<double>();
        bar.low = result->GetValue(3, i).GetValue<double>();
        bar.close = result->GetValue(4, i).GetValue<double>();
        bar.volume = result->GetValue(5, i).GetValue<int64_t>();
        bar.adjusted_close = result->GetValue(6, i).GetValue<double>();
        bars.push_back(bar);
    }
    return bars;
}

void DuckDBManager::store_historical_data(const std::string& symbol,
                                          const std::string& interval,
                                          const std::vector<OHLCVBar>& bars) {
    std::lock_guard<std::mutex> lock(mutex_);
    conn_->Query("BEGIN TRANSACTION");
    for (const auto& bar : bars) {
        std::ostringstream sql;
        sql << "INSERT OR REPLACE INTO historical_data "
            << "(symbol, timestamp, open, high, low, close, volume, adjusted_close, interval) VALUES ('"
            << symbol << "', '" << bar.date << " 00:00:00', "
            << bar.open << ", " << bar.high << ", " << bar.low << ", "
            << bar.close << ", " << bar.volume << ", "
            << bar.adjusted_close << ", '" << interval << "')";
        auto result = conn_->Query(sql.str());
        if (result->HasError()) {
            conn_->Query("ROLLBACK");
            throw std::runtime_error(result->GetError());
        }
    }
    conn_->Query("COMMIT");
    LOG_DEBUG("Stored " + std::to_string(bars.size()) + " bars for " + symbol);
    if (persist_) persist_historical(symbol);
}

void DuckDBManager::mark_history_cached(const std::string& symbol,
                                         const std::string& interval,
                                         const std::string& from,
                                         const std::string& to) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string key = symbol + "|" + interval + "|history";
    conn_->Query("INSERT OR REPLACE INTO cache_tracking (cache_key, from_date, to_date) VALUES ('"
                + key + "', DATE('" + from + "'), DATE('" + to + "'))");
    if (persist_) persist_cache_tracking();
}

bool DuckDBManager::has_indicator(const std::string& symbol,
                                  const std::string& interval,
                                  const std::string& from,
                                  const std::string& to,
                                  const IndicatorSpec& spec) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string key = symbol + "|" + interval + "|" + spec.name + "|" + spec.params_key;
    auto result = conn_->Query(
        "SELECT COUNT(*) FROM cache_tracking WHERE cache_key = '" + key + "'"
        " AND from_date <= DATE('" + from + "') AND to_date >= DATE('" + to + "')");
    return !result->HasError() && result->RowCount() > 0
        && result->GetValue(0, 0).GetValue<int64_t>() > 0;
}

void DuckDBManager::mark_indicator_cached(const std::string& symbol,
                                          const std::string& interval,
                                          const IndicatorSpec& spec,
                                          const std::string& from,
                                          const std::string& to) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string key = symbol + "|" + interval + "|" + spec.name + "|" + spec.params_key;
    conn_->Query("INSERT OR REPLACE INTO cache_tracking (cache_key, from_date, to_date) VALUES ('"
                + key + "', DATE('" + from + "'), DATE('" + to + "'))");
    if (persist_) persist_cache_tracking();
}

void DuckDBManager::store_indicators(const std::string& symbol,
                                     const std::string& interval,
                                     const IndicatorSpec& spec,
                                     const std::vector<IndicatorRow>& rows) {
    std::lock_guard<std::mutex> lock(mutex_);
    conn_->Query("BEGIN TRANSACTION");
    for (const auto& row : rows) {
        for (const auto& [name, value] : row.values) {
            std::ostringstream sql;
            sql << "INSERT OR REPLACE INTO indicators "
                << "(symbol, timestamp, indicator_name, value, parameters, interval) VALUES ('"
                << symbol << "', '" << row.date << " 00:00:00', '"
                << name << "', " << value << ", '"
                << spec.params_key << "', '" << interval << "')";
            auto result = conn_->Query(sql.str());
            if (result->HasError()) {
                conn_->Query("ROLLBACK");
                throw std::runtime_error(result->GetError());
            }
        }
    }
    conn_->Query("COMMIT");
    if (persist_) persist_indicators(symbol);
}

void DuckDBManager::store_all_indicators(const std::string& symbol,
                                         const std::string& interval,
                                         const std::vector<IndicatorSpec>& specs,
                                         const std::vector<IndicatorRow>& merged) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Build a lookup: indicator_name -> params_key for each spec
    std::map<std::string, std::string> name_to_params;
    for (const auto& spec : specs) {
        // Multi-output indicators store values under derived names (e.g. MACD_LINE)
        // so also store under the base name for matching
        if (spec.type == "MACD") {
            name_to_params["MACD_LINE"] = spec.params_key;
            name_to_params["MACD_SIGNAL"] = spec.params_key;
            name_to_params["MACD_HIST"] = spec.params_key;
        } else if (spec.type == "STOCH") {
            name_to_params["STOCH_K"] = spec.params_key;
            name_to_params["STOCH_D"] = spec.params_key;
        } else if (spec.type == "STOCHRSI") {
            name_to_params["STOCHRSI_K"] = spec.params_key;
            name_to_params["STOCHRSI_D"] = spec.params_key;
        } else if (spec.type == "BOLLINGER") {
            name_to_params[spec.name + "_UPPER"] = spec.params_key;
            name_to_params[spec.name + "_MID"] = spec.params_key;
            name_to_params[spec.name + "_LOWER"] = spec.params_key;
        } else if (spec.type == "AROON") {
            name_to_params["AROON_UP"] = spec.params_key;
            name_to_params["AROON_DOWN"] = spec.params_key;
        } else {
            name_to_params[spec.name] = spec.params_key;
        }
    }

    // Use DuckDB Appender for high-speed bulk insert — bypasses SQL entirely.
    // Delete existing rows for this symbol/interval first (Appender can't do
    // INSERT OR REPLACE). For the typical first-time-compute path the table is
    // empty, so the DELETE is a no-op.
    conn_->Query("BEGIN TRANSACTION");
    conn_->Query("DELETE FROM indicators WHERE symbol = '" + symbol
                + "' AND interval = '" + interval + "'");
    duckdb::Appender appender(*conn_, "main", "indicators");
    for (const auto& row : merged) {
        for (const auto& [name, value] : row.values) {
            auto it = name_to_params.find(name);
            if (it == name_to_params.end()) continue;
            appender.BeginRow();
            appender.Append<duckdb::string_t>(duckdb::string_t(symbol));
            appender.Append<duckdb::timestamp_t>(duckdb::Timestamp::FromString(row.date + " 00:00:00", false));
            appender.Append<duckdb::string_t>(duckdb::string_t(name));
            appender.Append<double>(value);
            appender.Append<duckdb::string_t>(duckdb::string_t(it->second));
            appender.Append<duckdb::string_t>(duckdb::string_t(interval));
            appender.EndRow();
        }
    }
    appender.Close();
    conn_->Query("COMMIT");
    if (persist_) persist_indicators(symbol);
}

std::vector<IndicatorRow> DuckDBManager::get_indicators_with_ohlcv(
    const std::string& symbol, const std::string& interval,
    const std::string& from, const std::string& to,
    const std::vector<IndicatorSpec>& specs) const {
    std::lock_guard<std::mutex> lock(mutex_);

    std::ostringstream hist_sql;
    hist_sql << "SELECT CAST(timestamp AS VARCHAR), open, high, low, close, volume, adjusted_close "
             << "FROM historical_data WHERE symbol = '" << symbol
             << "' AND interval = '" << interval
             << "' AND timestamp >= '" << from << "' AND timestamp <= '" << to << " 23:59:59'"
             << " ORDER BY timestamp ASC";

    auto hist_result = conn_->Query(hist_sql.str());
    std::vector<IndicatorRow> rows;
    if (hist_result->HasError()) return rows;

    for (idx_t i = 0; i < hist_result->RowCount(); ++i) {
        IndicatorRow row;
        row.date = hist_result->GetValue(0, i).ToString().substr(0, 10);
        row.values["open"] = hist_result->GetValue(1, i).GetValue<double>();
        row.values["high"] = hist_result->GetValue(2, i).GetValue<double>();
        row.values["low"] = hist_result->GetValue(3, i).GetValue<double>();
        row.values["close"] = hist_result->GetValue(4, i).GetValue<double>();
        row.values["volume"] = static_cast<double>(hist_result->GetValue(5, i).GetValue<int64_t>());
        row.values["adjusted_close"] = hist_result->GetValue(6, i).GetValue<double>();
        rows.push_back(std::move(row));
    }

    for (const auto& spec : specs) {
        std::ostringstream sql;
        sql << "SELECT CAST(timestamp AS VARCHAR), indicator_name, value FROM indicators "
            << "WHERE symbol = '" << symbol << "' AND interval = '" << interval
            << "' AND parameters = '" << spec.params_key << "'"
            << " AND timestamp >= '" << from << "' AND timestamp <= '" << to << " 23:59:59'"
            << " ORDER BY timestamp ASC";
        auto result = conn_->Query(sql.str());
        if (result->HasError()) continue;

        for (idx_t i = 0; i < result->RowCount(); ++i) {
            const auto ts = result->GetValue(0, i).ToString().substr(0, 10);
            const auto name = result->GetValue(1, i).ToString();
            const auto value = result->GetValue(2, i).GetValue<double>();
            for (auto& row : rows) {
                if (row.date == ts) {
                    row.values[name] = value;
                    break;
                }
            }
        }
    }
    return rows;
}

}  // namespace featac
