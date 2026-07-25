#include "models/types.hpp"

#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>

namespace featac {

std::vector<std::string> split_csv(const std::string& value) {
    std::vector<std::string> parts;
    std::stringstream ss(value);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item.erase(item.begin(), std::find_if(item.begin(), item.end(),
            [](unsigned char ch) { return !std::isspace(ch); }));
        item.erase(std::find_if(item.rbegin(), item.rend(),
            [](unsigned char ch) { return !std::isspace(ch); }).base(), item.end());
        if (!item.empty()) {
            parts.push_back(item);
        }
    }
    return parts;
}

static std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::vector<IndicatorSpec> parse_indicator_list(const std::vector<std::string>& names) {
    std::vector<IndicatorSpec> specs;
    // Numbered indicators: TYPE followed by period
    static const std::regex numbered(
        R"((SMA|EMA|WMA|DEMA|TEMA|HMA|KAMA|RSI|CCI|ATR|ROC|CMO|TRIX|)"
        R"(WILLIAMSR|LINEARREG|STDDEV|BOLLINGER|MFI|AROON)(\d+))",
        std::regex::icase);
    static const std::regex bollinger_plain(R"(^BOLLINGER$)", std::regex::icase);

    for (const auto& raw : names) {
        IndicatorSpec spec;
        spec.name = upper(raw);
        std::smatch match;

        if (std::regex_match(spec.name, match, numbered)) {
            spec.type = upper(match[1].str());
            spec.period = std::stoi(match[2].str());
            if (spec.type == "BOLLINGER") {
                spec.stddev = 2.0;
            }
        } else if (std::regex_match(spec.name, bollinger_plain)) {
            spec.type = "BOLLINGER";
            spec.period = 20;
            spec.stddev = 2.0;
        } else if (spec.name == "MACD") {
            spec.type = "MACD";
            spec.period = 12;
            spec.period2 = 26;
            spec.signal = 9;
        } else if (spec.name == "STOCH") {
            spec.type = "STOCH";
            spec.period = 14;
            spec.period2 = 3;
            spec.signal = 3;
        } else if (spec.name == "STOCHRSI") {
            spec.type = "STOCHRSI";
            spec.period = 14;
            spec.period2 = 3;
        } else if (spec.name == "PPO") {
            spec.type = "PPO";
            spec.period = 12;
            spec.period2 = 26;
        } else if (spec.name == "ULTOSC") {
            spec.type = "ULTOSC";
            spec.period = 7;
            spec.period2 = 14;
            spec.signal = 28;
        } else if (spec.name == "SAR") {
            spec.type = "SAR";
        } else if (spec.name == "OBV") {
            spec.type = "OBV";
        } else if (spec.name == "AD") {
            spec.type = "AD";
        } else if (spec.name == "ADOSC") {
            spec.type = "ADOSC";
            spec.period = 3;
            spec.period2 = 10;
        } else {
            continue;
        }

        // Build cache key
        spec.params_key = spec.type;
        if (spec.type == "MACD") {
            spec.params_key += "_12_26_9";
        } else if (spec.type == "BOLLINGER") {
            spec.params_key += "_" + std::to_string(spec.period) + "_2";
        } else if (spec.type == "STOCH") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" +
                               std::to_string(spec.period2) + "_" + std::to_string(spec.signal);
        } else if (spec.type == "STOCHRSI") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" + std::to_string(spec.period2);
        } else if (spec.type == "PPO") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" + std::to_string(spec.period2);
        } else if (spec.type == "ULTOSC") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" +
                               std::to_string(spec.period2) + "_" + std::to_string(spec.signal);
        } else if (spec.type == "ADOSC") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" + std::to_string(spec.period2);
        } else if (spec.type == "SAR" || spec.type == "OBV" || spec.type == "AD") {
            // no additional params
        } else {
            spec.params_key += "_" + std::to_string(spec.period);
        }
        specs.push_back(spec);
    }
    return specs;
}

std::string detect_market(const std::string& symbol) {
    // Yahoo Finance suffix convention: SYMBOL.MARKET
    auto dot = symbol.rfind('.');
    if (dot != std::string::npos && dot + 1 < symbol.size()) {
        std::string suffix = symbol.substr(dot + 1);
        std::transform(suffix.begin(), suffix.end(), suffix.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        // Known market suffixes
        if (suffix == "HK") return "HK";
        if (suffix == "SS" || suffix == "SZ") return "CN";
        if (suffix == "T") return "JP";
        if (suffix == "TO") return "CA";
        if (suffix == "AX") return "AU";
        if (suffix == "L" || suffix == "LON") return "UK";
        if (suffix == "DE" || suffix == "F" || suffix == "BE" ||
            suffix == "HM" || suffix == "MU" || suffix == "SG") return "DE";
        if (suffix == "PA") return "FR";
        if (suffix == "MI") return "IT";
        if (suffix == "MC") return "ES";
        if (suffix == "CO") return "DK";
        if (suffix == "ST") return "SE";
        if (suffix == "OL") return "NO";
        // Fallback: treat the suffix as the market code directly
        return suffix;
    }
    return "US";
}

}  // namespace featac
