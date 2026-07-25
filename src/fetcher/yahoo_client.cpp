#include "fetcher/yahoo_client.hpp"

#include "util/logging.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <ctime>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace featac {

namespace {

size_t write_callback(void* contents, size_t size, size_t nmemb, void* userp) {
    const size_t total = size * nmemb;
    static_cast<std::string*>(userp)->append(static_cast<char*>(contents), total);
    return total;
}

int64_t date_to_epoch(const std::string& date) {
    std::tm tm = {};
    std::istringstream ss(date);
    ss >> std::get_time(&tm, "%Y-%m-%d");
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
#if defined(_WIN32)
    return static_cast<int64_t>(_mkgmtime(&tm));
#else
    return static_cast<int64_t>(timegm(&tm));
#endif
}

std::string epoch_to_date(int64_t epoch) {
    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm = *std::gmtime(&t);
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%d");
    return oss.str();
}

std::string yahoo_interval(const std::string& interval) {
    if (interval == "1h") return "1h";
    if (interval == "15m") return "15m";
    if (interval == "5m") return "5m";
    return "1d";
}

}  // namespace

std::vector<OHLCVBar> YahooClient::fetch(const std::string& symbol,
                                         const std::string& interval,
                                         const std::string& from,
                                         const std::string& to) const {
    const int64_t period1 = date_to_epoch(from);
    const int64_t period2 = date_to_epoch(to) + 86400;

    std::ostringstream url;
    url << "https://query1.finance.yahoo.com/v8/finance/chart/" << symbol
        << "?period1=" << period1 << "&period2=" << period2
        << "&interval=" << yahoo_interval(interval)
        << "&includeAdjustedClose=true";

    std::string response;
    CURL* curl = curl_easy_init();
    if (!curl) {
        throw std::runtime_error("Failed to initialize CURL");
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.str().c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "featac/1.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);

    const CURLcode res = curl_easy_perform(curl);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        throw std::runtime_error(std::string("Yahoo fetch failed: ") + curl_easy_strerror(res));
    }

    auto json = nlohmann::json::parse(response, nullptr, false);
    if (json.is_discarded()) {
        throw std::runtime_error("Invalid JSON from Yahoo Finance");
    }

    const auto& chart = json["chart"];
    if (chart.contains("error") && !chart["error"].is_null()) {
        throw std::runtime_error(chart["error"]["description"].get<std::string>());
    }

    const auto& result = chart["result"][0];
    const auto& timestamps = result["timestamp"];
    const auto& quote = result["indicators"]["quote"][0];
    const auto& adj = result["indicators"]["adjclose"][0]["adjclose"];

    std::vector<OHLCVBar> bars;
    for (size_t i = 0; i < timestamps.size(); ++i) {
        if (quote["open"][i].is_null() || quote["close"][i].is_null()) {
            continue;
        }
        OHLCVBar bar;
        bar.timestamp = timestamps[i].get<int64_t>();
        bar.date = epoch_to_date(bar.timestamp);
        bar.open = quote["open"][i].get<double>();
        bar.high = quote["high"][i].get<double>();
        bar.low = quote["low"][i].get<double>();
        bar.close = quote["close"][i].get<double>();
        bar.volume = quote["volume"][i].is_null() ? 0 : quote["volume"][i].get<int64_t>();
        bar.adjusted_close = adj[i].is_null() ? bar.close : adj[i].get<double>();
        bars.push_back(bar);
    }

    LOG_INFO("Fetched " + std::to_string(bars.size()) + " bars from Yahoo for " + symbol);
    return bars;
}

}  // namespace featac
