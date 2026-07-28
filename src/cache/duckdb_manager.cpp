#include "cache/duckdb_manager.hpp"

#include "util/logging.hpp"

#include <algorithm>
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
        fs::create_directories(data_dir_);
        LOG_INFO("Persisting cache to Parquet files in: " + data_dir_);
    } else {
        LOG_DEBUG("Using in-memory DuckDB (set FEATAC_DATA_DIR for Parquet persistence)");
    }
    init_schema();
    if (persist_) {
        load_metadata_from_parquet();
        load_data_from_parquet();
    }
}

void DuckDBManager::init_schema() {
    conn_->Query(R"(
        CREATE TABLE IF NOT EXISTS symbols (
            name VARCHAR PRIMARY KEY,
            market VARCHAR NOT NULL,
            last_fetch_date DATE
        )
    )");
    // Add the column if it doesn't exist (migration for existing DBs).
    conn_->Query("ALTER TABLE symbols ADD COLUMN IF NOT EXISTS last_fetch_date DATE");

    conn_->Query(R"(
        CREATE TABLE IF NOT EXISTS calendar (
            market VARCHAR NOT NULL,
            interval VARCHAR NOT NULL,
            timestamp DATE NOT NULL,
            PRIMARY KEY (market, interval, timestamp)
        )
    )");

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

    // Features catalog — materialised list of all available feature column names.
    conn_->Query(R"(
        CREATE TABLE IF NOT EXISTS features (
            name VARCHAR PRIMARY KEY
        )
    )");

    // Populate indicator metadata table (static catalog, always fresh).
    conn_->Query("DROP TABLE IF EXISTS indicator_meta");
    conn_->Query(R"(
        CREATE TABLE indicator_meta (
            name VARCHAR PRIMARY KEY,
            category VARCHAR NOT NULL,
            description VARCHAR NOT NULL
        )
    )");
    for (const auto& m : get_indicator_metadata()) {
        conn_->Query("INSERT OR REPLACE INTO indicator_meta VALUES ('"
                     + m.name + "', '" + m.category + "', '" + m.description + "')");
    }
}

// ---------------------------------------------------------------------------
// Symbol registration
// ---------------------------------------------------------------------------

void DuckDBManager::register_symbol(const std::string& symbol,
                                    const std::string& market,
                                    bool persist_parquet) {
    // Normalise market to uppercase for consistent directory names.
    std::string m = market.empty() ? "US" : market;
    std::transform(m.begin(), m.end(), m.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    conn_->Query("INSERT OR REPLACE INTO symbols (name, market, last_fetch_date) VALUES ('"
                 + symbol + "', '" + m + "', "
                 + "(SELECT last_fetch_date FROM symbols WHERE name='" + symbol + "'))");
    if (persist_ && persist_parquet) {
        fs::create_directories(data_dir_ + "/" + m + "/historical");
        fs::create_directories(data_dir_ + "/" + m + "/indicators");
        persist_symbols();
    }
}

std::string DuckDBManager::get_market(const std::string& symbol) const {
    auto result = conn_->Query("SELECT market FROM symbols WHERE name='" + symbol + "'");
    if (!result->HasError() && result->RowCount() > 0) {
        return result->GetValue(0, 0).ToString();
    }
    return "US";
}

// ---------------------------------------------------------------------------
// Calendar
// ---------------------------------------------------------------------------

void DuckDBManager::upsert_calendar(const std::string& market,
                                    const std::string& interval,
                                    const std::vector<std::string>& timestamps) {
    conn_->Query("BEGIN TRANSACTION");
    for (const auto& ts : timestamps) {
        conn_->Query("INSERT OR REPLACE INTO calendar (market, interval, timestamp) VALUES ('"
                     + market + "', '" + interval + "', DATE('" + ts + "'))");
    }
    conn_->Query("COMMIT");
    if (persist_) persist_calendar();
}

// ---------------------------------------------------------------------------
// Symbol management
// ---------------------------------------------------------------------------

void DuckDBManager::delete_symbol(const std::string& symbol) {
    conn_->Query("DELETE FROM historical_data WHERE symbol='" + symbol + "'");
    conn_->Query("DELETE FROM indicators WHERE symbol='" + symbol + "'");
    conn_->Query("DELETE FROM cache_tracking WHERE cache_key LIKE '" + symbol + "|%'");
    conn_->Query("DELETE FROM symbols WHERE name='" + symbol + "'");
    if (persist_) {
        // Remove on-disk Parquet files so they aren't re-loaded on restart.
        auto market = get_market(symbol);
        std::remove((fs::path(data_dir_) / market / "historical" / (symbol + ".parquet")).c_str());
        std::remove((fs::path(data_dir_) / market / "indicators" / (symbol + ".parquet")).c_str());
        persist_cache_tracking();
        persist_symbols();
    }
}

std::string DuckDBManager::list_all_symbols() const {
    auto result = conn_->Query(
        "SELECT name, market, last_fetch_date FROM symbols ORDER BY market, name");
    if (result->HasError()) return "";

    std::ostringstream md;
    md << "| Symbol | Market | Last Fetch |\n"
       << "|--------|--------|------------|\n";
    for (idx_t i = 0; i < result->RowCount(); ++i) {
        md << "| `" << result->GetValue(0, i).ToString() << "` | "
           << result->GetValue(1, i).ToString() << " | ";
        auto lfd = result->GetValue(2, i);
        if (!lfd.IsNull())
            md << lfd.ToString().substr(0, 10);
        md << " |\n";
    }
    return md.str();
}

std::vector<std::string> DuckDBManager::get_all_symbols() const {
    auto result = conn_->Query("SELECT name FROM symbols ORDER BY name");
    std::vector<std::string> syms;
    if (!result->HasError()) {
        for (idx_t i = 0; i < result->RowCount(); ++i)
            syms.push_back(result->GetValue(0, i).ToString());
    }
    return syms;
}

std::string DuckDBManager::get_last_fetch_date(const std::string& symbol) const {
    auto result = conn_->Query(
        "SELECT last_fetch_date FROM symbols WHERE name='" + symbol + "'");
    if (!result->HasError() && result->RowCount() > 0) {
        auto val = result->GetValue(0, 0);
        if (!val.IsNull()) {
            return val.ToString().substr(0, 10);
        }
    }
    return "";
}

// ---------------------------------------------------------------------------
// Parquet load on startup
// ---------------------------------------------------------------------------

void DuckDBManager::load_metadata_from_parquet() {
    if (!fs::exists(data_dir_)) return;

    // Load cache tracking (single file at root).
    const std::string cache_file = data_dir_ + "/cache_tracking.parquet";
    if (fs::exists(cache_file)) {
        conn_->Query("INSERT INTO cache_tracking SELECT * FROM read_parquet('" + cache_file + "')");
        LOG_DEBUG("Loaded cache_tracking Parquet");
    }

    // Load calendar (single file at root).
    const std::string cal_file = data_dir_ + "/calendar.parquet";
    if (fs::exists(cal_file)) {
        conn_->Query("INSERT INTO calendar SELECT * FROM read_parquet('" + cal_file + "')");
        LOG_DEBUG("Loaded calendar Parquet");
    }

    // Load features catalog (single file at root).
    load_features_from_parquet();

    // Load symbols (single file at root). Handle schema migration:
    // old Parquet has (name, market), current schema adds last_fetch_date.
    const std::string sym_file = data_dir_ + "/symbols.parquet";
    if (fs::exists(sym_file)) {
        auto col_count = conn_->Query(
            "SELECT COUNT(*) FROM parquet_schema('" + sym_file + "')"
            " WHERE name != '__index_level_0__'");
        bool old_format = col_count->RowCount() > 0
            && col_count->GetValue(0, 0).GetValue<int64_t>() == 2;
        if (old_format) {
            conn_->Query("INSERT INTO symbols (name, market) SELECT name, market FROM read_parquet('" + sym_file + "')");
        } else {
            conn_->Query("INSERT INTO symbols SELECT * FROM read_parquet('" + sym_file + "')");
        }
        LOG_DEBUG("Loaded symbols Parquet");
    }
}

void DuckDBManager::load_data_from_parquet() {
    if (!fs::exists(data_dir_)) return;

    // Scan {data_dir}/{market}/historical/*.parquet and indicator counterparts.
    for (const auto& market_entry : fs::directory_iterator(data_dir_)) {
        if (!market_entry.is_directory()) continue;
        const std::string market = market_entry.path().filename().string();

        // Historical
        const fs::path hist_dir = market_entry.path() / "historical";
        if (fs::exists(hist_dir)) {
            for (const auto& entry : fs::directory_iterator(hist_dir)) {
                if (entry.path().extension() != ".parquet") continue;
                const auto path = entry.path().string();
                const auto sym = entry.path().stem().string();
                register_symbol(sym, market, false);
                conn_->Query("INSERT INTO historical_data SELECT * FROM read_parquet('" + path + "')");
                LOG_DEBUG("Loaded historical Parquet: " + path);
            }
        }

        // Indicators
        const fs::path ind_dir = market_entry.path() / "indicators";
        if (fs::exists(ind_dir)) {
            for (const auto& entry : fs::directory_iterator(ind_dir)) {
                if (entry.path().extension() != ".parquet") continue;
                const auto path = entry.path().string();
                const auto sym = entry.path().stem().string();
                register_symbol(sym, market, false);
                conn_->Query("INSERT INTO indicators SELECT * FROM read_parquet('" + path + "')");
                LOG_DEBUG("Loaded indicators Parquet: " + path);
            }
        }
    }

    // Load features catalog (single file at root).
    load_features_from_parquet();

    // Load cache tracking (single file at root).
    const std::string cache_file = data_dir_ + "/cache_tracking.parquet";
    if (fs::exists(cache_file)) {
        conn_->Query("INSERT INTO cache_tracking SELECT * FROM read_parquet('" + cache_file + "')");
        LOG_DEBUG("Loaded cache_tracking Parquet");
    }

    // Load calendar (single file at root).
    const std::string cal_file = data_dir_ + "/calendar.parquet";
    if (fs::exists(cal_file)) {
        conn_->Query("INSERT INTO calendar SELECT * FROM read_parquet('" + cal_file + "')");
        LOG_DEBUG("Loaded calendar Parquet");
    }

    // Load symbols (single file at root). Handle schema migration.
    const std::string sym_file = data_dir_ + "/symbols.parquet";
    if (fs::exists(sym_file)) {
        auto col_count = conn_->Query(
            "SELECT COUNT(*) FROM parquet_schema('" + sym_file + "')"
            " WHERE name != '__index_level_0__'");
        bool old_format = col_count->RowCount() > 0
            && col_count->GetValue(0, 0).GetValue<int64_t>() == 2;
        if (old_format) {
            conn_->Query("INSERT INTO symbols (name, market) SELECT name, market FROM read_parquet('" + sym_file + "')");
        } else {
            conn_->Query("INSERT INTO symbols SELECT * FROM read_parquet('" + sym_file + "')");
        }
        LOG_DEBUG("Loaded symbols Parquet");
    }

    // Persist the symbol table once after bulk load so all symbols are saved.
    if (persist_) persist_symbols();
}

// ---------------------------------------------------------------------------
// Persist helpers — export to {data_dir}/{market}/{type}/{symbol}.parquet.
// DuckDB's COPY TO refuses to overwrite, so we remove the file first.
// ---------------------------------------------------------------------------

void DuckDBManager::persist_historical(const std::string& symbol) {
    const auto market = get_market(symbol);
    const fs::path dir = fs::path(data_dir_) / market / "historical";
    fs::create_directories(dir);
    const std::string path = dir / (symbol + ".parquet");
    std::remove(path.c_str());
    conn_->Query(
        "COPY (SELECT * FROM historical_data WHERE symbol='" + symbol + "') TO '"
        + path + "' (FORMAT PARQUET)");
}

void DuckDBManager::persist_indicators(const std::string& symbol) {
    const auto market = get_market(symbol);
    const fs::path dir = fs::path(data_dir_) / market / "indicators";
    fs::create_directories(dir);
    const std::string path = dir / (symbol + ".parquet");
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

void DuckDBManager::persist_calendar() {
    const std::string path = data_dir_ + "/calendar.parquet";
    std::remove(path.c_str());
    conn_->Query("COPY calendar TO '" + path + "' (FORMAT PARQUET)");
}

void DuckDBManager::persist_symbols() {
    const std::string path = data_dir_ + "/symbols.parquet";
    std::remove(path.c_str());
    conn_->Query("COPY symbols TO '" + path + "' (FORMAT PARQUET)");
}

// Lazily load a single symbol's Parquet data on first access.
void DuckDBManager::load_symbol_data(const std::string& symbol) const {
    if (!persist_) return;
    if (data_loaded_) return;  // already bulk-loaded
    auto market = get_market(symbol);

    const fs::path hist = fs::path(data_dir_) / market / "historical" / (symbol + ".parquet");
    if (fs::exists(hist)) {
        conn_->Query("INSERT INTO historical_data SELECT * FROM read_parquet('" + hist.string() + "')");
    }
    const fs::path ind = fs::path(data_dir_) / market / "indicators" / (symbol + ".parquet");
    if (fs::exists(ind)) {
        conn_->Query("INSERT INTO indicators SELECT * FROM read_parquet('" + ind.string() + "')");
    }
}

bool DuckDBManager::has_historical_data(const std::string& symbol,
                                        const std::string& interval,
                                        const std::string& from,
                                        const std::string& to) const {
    std::lock_guard<std::mutex> lock(mutex_);
    load_symbol_data(symbol);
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
    load_symbol_data(symbol);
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
    // Update last_fetch_date and persist.
    if (!bars.empty()) {
        conn_->Query("UPDATE symbols SET last_fetch_date = DATE('" + bars.back().date
                     + "') WHERE name='" + symbol + "'");
    }
    if (persist_) {
        persist_historical(symbol);
        persist_symbols();
    }
    // Update calendar with the bar timestamps.
    std::vector<std::string> dates;
    dates.reserve(bars.size());
    for (const auto& b : bars) dates.push_back(b.date);
    upsert_calendar(get_market(symbol), interval, dates);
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
    load_symbol_data(symbol);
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
    // Update calendar.
    std::vector<std::string> dates;
    dates.reserve(rows.size());
    for (const auto& row : rows) dates.push_back(row.date);
    upsert_calendar(get_market(symbol), interval, dates);
}

void DuckDBManager::store_all_indicators(const std::string& symbol,
                                         const std::string& interval,
                                         const std::vector<IndicatorSpec>& specs,
                                         const std::vector<IndicatorRow>& merged) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Build a lookup: indicator_name -> params_key for each spec
    std::map<std::string, std::string> name_to_params;
    for (const auto& spec : specs) {
        // Multi-output indicators store values under derived names
        if (spec.type == "MACD" || spec.type == "MACDEXT" || spec.type == "MACDFIX") {
            name_to_params["MACD_LINE"] = spec.params_key;
            name_to_params["MACD_SIGNAL"] = spec.params_key;
            name_to_params["MACD_HIST"] = spec.params_key;
        } else if (spec.type == "STOCH") {
            name_to_params["STOCH_K"] = spec.params_key;
            name_to_params["STOCH_D"] = spec.params_key;
        } else if (spec.type == "STOCHF") {
            name_to_params["STOCHF_K"] = spec.params_key;
            name_to_params["STOCHF_D"] = spec.params_key;
        } else if (spec.type == "STOCHRSI") {
            name_to_params["STOCHRSI_K"] = spec.params_key;
            name_to_params["STOCHRSI_D"] = spec.params_key;
        } else if (spec.type == "BOLLINGER" || spec.type == "ACCBANDS") {
            name_to_params[spec.name + "_UPPER"] = spec.params_key;
            name_to_params[spec.name + "_MID"] = spec.params_key;
            name_to_params[spec.name + "_LOWER"] = spec.params_key;
        } else if (spec.type == "AROON") {
            name_to_params["AROON_UP"] = spec.params_key;
            name_to_params["AROON_DOWN"] = spec.params_key;
        } else if (spec.type == "MAMA") {
            name_to_params["MAMA"] = spec.params_key;
            name_to_params["MAMA_FAMA"] = spec.params_key;
        } else if (spec.type == "HT_PHASOR") {
            name_to_params["HT_INPHASE"] = spec.params_key;
            name_to_params["HT_QUADRATURE"] = spec.params_key;
        } else if (spec.type == "HT_SINE") {
            name_to_params["HT_SINE"] = spec.params_key;
            name_to_params["HT_LEADSINE"] = spec.params_key;
        } else {
            name_to_params[spec.name] = spec.params_key;
        }
    }

    // Use DuckDB Appender for high-speed bulk insert — bypasses SQL entirely.
    // Delete only the indicator rows we are about to recompute so that
    // previously cached indicators for other specs on the same symbol survive.
    std::string del_names;
    for (const auto& [name, _] : name_to_params) {
        if (!del_names.empty()) del_names += ",";
        del_names += "'" + name + "'";
    }
    conn_->Query("BEGIN TRANSACTION");
    conn_->Query("DELETE FROM indicators WHERE symbol = '" + symbol
                + "' AND interval = '" + interval + "'"
                + " AND indicator_name IN (" + del_names + ")");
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
    // Update calendar with the bar timestamps from the merged rows.
    std::vector<std::string> dates;
    dates.reserve(merged.size());
    for (const auto& row : merged) dates.push_back(row.date);
    upsert_calendar(get_market(symbol), interval, dates);
}

std::vector<IndicatorRow> DuckDBManager::get_indicators_with_ohlcv(
    const std::string& symbol, const std::string& interval,
    const std::string& from, const std::string& to,
    const std::vector<IndicatorSpec>& specs) const {
    std::lock_guard<std::mutex> lock(mutex_);
    load_symbol_data(symbol);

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

std::string DuckDBManager::list_indicators() const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto result = conn_->Query(
        "SELECT name, category, description FROM indicator_meta ORDER BY category, name");
    if (result->HasError()) return "";

    std::ostringstream md;
    md << "| Indicator | Category | Description |\n"
       << "|-----------|----------|-------------|\n";
    for (idx_t i = 0; i < result->RowCount(); ++i) {
        md << "| `" << result->GetValue(0, i).ToString() << "` | "
           << result->GetValue(1, i).ToString() << " | "
           << result->GetValue(2, i).ToString() << " |\n";
    }
    return md.str();
}

// ---------------------------------------------------------------------------
// Features catalog — materialised list of all available feature column names.
// ---------------------------------------------------------------------------

void DuckDBManager::sync_features() {
    conn_->Query("DELETE FROM features");
    // Build the feature list step by step for DuckDB compatibility.
    conn_->Query("DELETE FROM features");

    conn_->Query(
        "INSERT OR IGNORE INTO features (name) SELECT DISTINCT indicator_name FROM indicators ORDER BY indicator_name");
    conn_->Query(R"(
        INSERT OR IGNORE INTO features (name) VALUES
            ('open'), ('high'), ('low'), ('close'), ('volume'), ('adjusted_close')
    )");
    LOG_DEBUG("Features catalog synced");
    LOG_DEBUG("Features catalog synced");
    if (persist_) persist_features();
}

void DuckDBManager::persist_features() {
    const std::string path = data_dir_ + "/features.parquet";
    std::remove(path.c_str());
    conn_->Query("COPY (SELECT name FROM features ORDER BY name) TO '" + path + "' (FORMAT PARQUET)");
    LOG_DEBUG("Features persisted to " + path);
}

void DuckDBManager::load_features_from_parquet() {
    const std::string path = data_dir_ + "/features.parquet";
    if (fs::exists(path)) {
        conn_->Query("INSERT INTO features SELECT * FROM read_parquet('" + path + "')");
        LOG_DEBUG("Loaded features Parquet");
    }
}

std::string DuckDBManager::list_features() const {
    auto result = conn_->Query("SELECT name FROM features ORDER BY name");
    if (result->HasError()) return "(no features table \n run `features --sync` first)\n";

    std::ostringstream md;
    md << "| # | Feature Name |\n|---|--------------|\n";
    for (idx_t i = 0; i < result->RowCount(); ++i) {
        md << "| " << (i + 1) << " | `" << result->GetValue(0, i).ToString() << "` |\n";
    }
    return md.str();
}

}  // namespace featac
