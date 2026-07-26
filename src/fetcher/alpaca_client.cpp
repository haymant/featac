#include "fetcher/alpaca_client.hpp"

#include "util/logging.hpp"

#include <cstdlib>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace featac {

using json = nlohmann::json;

AlpacaClient::AlpacaClient()
    : client_(std::make_unique<httplib::Client>("https://data.alpaca.markets")) {
    client_->set_connection_timeout(10);
    client_->set_read_timeout(30);
}

std::string AlpacaClient::map_interval(const std::string& interval) const {
    if (interval == "1d") return "1Day";
    if (interval == "1h") return "1Hour";
    if (interval == "15m") return "15Min";
    if (interval == "5m") return "5Min";
    if (interval == "1m") return "1Min";
    return "1Day";
}

std::vector<OHLCVBar> AlpacaClient::fetch(const std::string& symbol,
                                          const std::string& interval,
                                          const std::string& from,
                                          const std::string& to) {
    const char* key_id = std::getenv("ALPACA_API_KEY_ID");
    const char* secret_key = std::getenv("ALPACA_API_SECRET_KEY");
    if (!key_id || !key_id[0] || !secret_key || !secret_key[0]) {
        throw std::runtime_error("Alpaca: set ALPACA_API_KEY_ID and ALPACA_API_SECRET_KEY");
    }

    httplib::Headers headers = {
        {"APCA-API-KEY-ID", key_id},
        {"APCA-API-SECRET-KEY", secret_key},
        {"Accept", "application/json"}
    };

    std::string tf = map_interval(interval);
    std::string path = "/v2/stocks/" + symbol + "/bars?timeframe=" + tf
                       + "&start=" + from + "&end=" + to + "&limit=10000&adjustment=all";

    LOG_DEBUG("Alpaca GET " + path);

    auto res = client_->Get(path.c_str(), headers);
    if (!res) {
        throw std::runtime_error("Alpaca: request failed (no response)");
    }
    if (res->status != 200) {
        throw std::runtime_error("Alpaca: HTTP " + std::to_string(res->status)
                                 + " " + res->body);
    }

    auto data = json::parse(res->body);
    std::vector<OHLCVBar> bars;

    if (data.contains("bars") && data["bars"].is_array()) {
        for (const auto& item : data["bars"]) {
            OHLCVBar bar;
            std::string ts = item["t"].get<std::string>();
            bar.date = ts.substr(0, 10);
            bar.open = item["o"].get<double>();
            bar.high = item["h"].get<double>();
            bar.low = item["l"].get<double>();
            bar.close = item["c"].get<double>();
            bar.volume = item["v"].get<int64_t>();
            bar.adjusted_close = bar.close;
            bars.push_back(std::move(bar));
        }
    }

    LOG_INFO("Fetched " + std::to_string(bars.size()) + " bars from Alpaca for " + symbol);
    return bars;
}

}  // namespace featac
