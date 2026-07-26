#include "api/server.hpp"

#include "util/logging.hpp"

#include <httplib.h>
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

nlohmann::json response_to_json(const SymbolResponse& resp) {
    nlohmann::json j;
    j["symbol"] = resp.symbol;
    j["interval"] = resp.interval;
    j["from"] = resp.from;
    j["to"] = resp.to;
    j["data"] = nlohmann::json::array();
    for (const auto& row : resp.data) {
        j["data"].push_back(row_to_json(row));
    }
    return j;
}

std::string get_param(const httplib::Request& req, const std::string& key,
                      const std::string& default_val = "") {
    if (req.has_param(key)) return req.get_param_value(key);
    return default_val;
}

}  // namespace

ApiServer::ApiServer(std::shared_ptr<IndicatorService> service,
                     const ServiceConfig& config)
    : service_(std::move(service)), config_(config) {}

void ApiServer::run() {
    httplib::Server svr;

    svr.Get("/health", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(R"({"status":"ok"})", "application/json");
    });

    svr.Get("/api/indicators", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto symbols = split_csv(get_param(req, "symbols"));
            const auto from = get_param(req, "from");
            const auto to = get_param(req, "to");
            const auto interval = get_param(req, "interval", "1d");
            std::string market = get_param(req, "market");

            if (symbols.empty() || from.empty() || to.empty()) {
                res.status = 400;
                res.set_content(R"({"error":"symbols, from, and to are required"})",
                                "application/json");
                return;
            }

            for (const auto& sym : symbols) {
                service_->register_symbol(sym, market.empty() ? detect_market(sym) : market);
            }

            const auto source = get_param(req, "source", "yf");
            auto indicators = split_csv(get_param(req, "indicators"));
            if (indicators.empty()) {
                indicators = default_all_indicators();
            }

            const auto results = service_->get_indicators(symbols, from, to, interval, indicators, source);
            nlohmann::json out = nlohmann::json::array();
            for (const auto& r : results) {
                out.push_back(response_to_json(r));
            }

            if (results.size() == 1) {
                res.set_content(response_to_json(results[0]).dump(2), "application/json");
            } else {
                res.set_content(out.dump(2), "application/json");
            }
        } catch (const std::exception& ex) {
            LOG_ERROR(ex.what());
            res.status = 500;
            nlohmann::json err;
            err["error"] = ex.what();
            res.set_content(err.dump(), "application/json");
        }
    });

    svr.Get("/api/history", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto symbols = split_csv(get_param(req, "symbols"));
            const auto from = get_param(req, "from");
            const auto to = get_param(req, "to");
            const auto interval = get_param(req, "interval", "1d");
            std::string market = get_param(req, "market");

            if (symbols.empty() || from.empty() || to.empty()) {
                res.status = 400;
                res.set_content(R"({"error":"symbols, from, and to are required"})",
                                "application/json");
                return;
            }

            for (const auto& sym : symbols) {
                service_->register_symbol(sym, market.empty() ? detect_market(sym) : market);
            }

            const auto source = get_param(req, "source", "yf");
            const auto results = service_->get_history(symbols, from, to, interval, source);
            if (results.size() == 1) {
                res.set_content(response_to_json(results[0]).dump(2), "application/json");
            } else {
                nlohmann::json out = nlohmann::json::array();
                for (const auto& r : results) {
                    out.push_back(response_to_json(r));
                }
                res.set_content(out.dump(2), "application/json");
            }
        } catch (const std::exception& ex) {
            LOG_ERROR(ex.what());
            res.status = 500;
            nlohmann::json err;
            err["error"] = ex.what();
            res.set_content(err.dump(), "application/json");
        }
    });

    svr.Post("/api/indicators/batch", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            const auto body = nlohmann::json::parse(req.body);
            const auto symbols = body.at("symbols").get<std::vector<std::string>>();
            const auto from = body.at("from").get<std::string>();
            const auto to = body.at("to").get<std::string>();
            const auto interval = body.value("interval", "1d");
            const std::string market = body.value("market", "");

            for (const auto& sym : symbols) {
                service_->register_symbol(sym, market.empty() ? detect_market(sym) : market);
            }

            const auto source = body.value("source", "yf");

            std::vector<std::string> indicators;
            if (body.contains("indicators")) {
                indicators = body["indicators"].get<std::vector<std::string>>();
            } else {
                indicators = default_all_indicators();
            }

            const auto results = service_->get_indicators(symbols, from, to, interval, indicators, source);
            nlohmann::json out = nlohmann::json::array();
            for (const auto& r : results) {
                out.push_back(response_to_json(r));
            }
            res.set_content(out.dump(2), "application/json");
        } catch (const std::exception& ex) {
            LOG_ERROR(ex.what());
            res.status = 500;
            nlohmann::json err;
            err["error"] = ex.what();
            res.set_content(err.dump(), "application/json");
        }
    });

    LOG_INFO("Starting API server on " + config_.host + ":" + std::to_string(config_.port));
    svr.listen(config_.host.c_str(), config_.port);
}

}  // namespace featac
