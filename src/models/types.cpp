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
    // Numbered indicators: TYPE followed by period.
    // WARNING: longer alternatives MUST come before shorter ones
    // that share a prefix (e.g. ROCR100 before ROCR, CMOU before CMO),
    // otherwise "ROCR10010" would parse as type=ROCR period=10010.
    static const std::regex numbered(
        R"((SMA|EMA|WMA|DEMA|TEMA|TRIMA|KAMA|HMA|T3|VWMA|RSI|)"
        R"(CCI|ATR|NATR|ROCR100|ROCP|ROCR|ROC|CMOU|CMO|TRIX|)"
        R"(WILLR|WILLIAMSR|LINEARREG|STDDEV|BOLLINGER|ACCBANDS|)"
        R"(MFI|AROON|AROONOSC|ADX|ADXR|DX|IMI|MOM|)"
        R"(MINUS_DI|MINUS_DM|PLUS_DI|PLUS_DM|)"
        R"(MIDPOINT|MIDPRICE|CMF)(\d+))",
        std::regex::icase);
    static const std::regex bollinger_plain(R"(^BOLLINGER$)", std::regex::icase);

    for (const auto& raw : names) {
        IndicatorSpec spec;
        spec.name = upper(raw);
        std::smatch match;

        if (std::regex_match(spec.name, match, numbered)) {
            spec.type = upper(match[1].str());
            spec.period = std::stoi(match[2].str());
            if (spec.type == "BOLLINGER" || spec.type == "ACCBANDS") {
                spec.stddev = 2.0;
            }
        } else if (std::regex_match(spec.name, bollinger_plain)) {
            spec.type = "BOLLINGER";
            spec.period = 20;
            spec.stddev = 2.0;
        } else if (spec.name == "MACD" || spec.name == "MACDEXT") {
            spec.type = "MACD";
            spec.period = 12;
            spec.period2 = 26;
            spec.signal = 9;
        } else if (spec.name == "MACDFIX") {
            spec.type = "MACDFIX";
            spec.signal = 9;
        } else if (spec.name == "STOCH") {
            spec.type = "STOCH";
            spec.period = 14;
            spec.period2 = 3;
            spec.signal = 3;
        } else if (spec.name == "STOCHF") {
            spec.type = "STOCHF";
            spec.period = 14;
            spec.period2 = 3;
        } else if (spec.name == "STOCHRSI") {
            spec.type = "STOCHRSI";
            spec.period = 14;
            spec.period2 = 3;
        } else if (spec.name == "APO") {
            spec.type = "APO";
            spec.period = 12;
            spec.period2 = 26;
        } else if (spec.name == "PPO") {
            spec.type = "PPO";
            spec.period = 12;
            spec.period2 = 26;
        } else if (spec.name == "PVO") {
            spec.type = "PVO";
            spec.period = 12;
            spec.period2 = 26;
        } else if (spec.name == "ULTOSC") {
            spec.type = "ULTOSC";
            spec.period = 7;
            spec.period2 = 14;
            spec.signal = 28;
        } else if (spec.name == "SAR") {
            spec.type = "SAR";
        } else if (spec.name == "SAREXT") {
            spec.type = "SAREXT";
        } else if (spec.name == "OBV") {
            spec.type = "OBV";
        } else if (spec.name == "AD") {
            spec.type = "AD";
        } else if (spec.name == "ADOSC") {
            spec.type = "ADOSC";
            spec.period = 3;
            spec.period2 = 10;
        } else if (spec.name == "BOP") {
            spec.type = "BOP";
        } else if (spec.name == "TRANGE") {
            spec.type = "TRANGE";
        } else if (spec.name == "NVI") {
            spec.type = "NVI";
        } else if (spec.name == "PVI") {
            spec.type = "PVI";
        } else if (spec.name == "MAMA") {
            spec.type = "MAMA";
        } else if (spec.name == "HT_TRENDLINE") {
            spec.type = "HT_TRENDLINE";
        } else if (spec.name == "HT_DCPERIOD") {
            spec.type = "HT_DCPERIOD";
        } else if (spec.name == "HT_DCPHASE") {
            spec.type = "HT_DCPHASE";
        } else if (spec.name == "HT_PHASOR") {
            spec.type = "HT_PHASOR";
        } else if (spec.name == "HT_SINE") {
            spec.type = "HT_SINE";
        } else if (spec.name == "HT_TRENDMODE") {
            spec.type = "HT_TRENDMODE";
        } else if (spec.name == "MA") {
            spec.type = "MA";
            spec.period = 30;
        } else if (spec.name.size() >= 3 && spec.name.substr(0, 3) == "CDL") {
            spec.type = spec.name;
        } else {
            continue;
        }

        // Build cache key
        spec.params_key = spec.type;
        if (spec.type == "MACD" || spec.type == "MACDEXT") {
            spec.params_key += "_12_26_9";
        } else if (spec.type == "MACDFIX") {
            spec.params_key += "_9";
        } else if (spec.type == "BOLLINGER" || spec.type == "ACCBANDS") {
            spec.params_key += "_" + std::to_string(spec.period) + "_2";
        } else if (spec.type == "STOCH") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" +
                               std::to_string(spec.period2) + "_" + std::to_string(spec.signal);
        } else if (spec.type == "STOCHF") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" + std::to_string(spec.period2);
        } else if (spec.type == "STOCHRSI") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" + std::to_string(spec.period2);
        } else if (spec.type == "APO" || spec.type == "PPO" || spec.type == "PVO") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" + std::to_string(spec.period2);
        } else if (spec.type == "ULTOSC") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" +
                               std::to_string(spec.period2) + "_" + std::to_string(spec.signal);
        } else if (spec.type == "ADOSC") {
            spec.params_key += "_" + std::to_string(spec.period) + "_" + std::to_string(spec.period2);
        } else if (spec.type == "SAR" || spec.type == "SAREXT" || spec.type == "OBV" ||
                   spec.type == "AD" || spec.type == "BOP" || spec.type == "TRANGE" ||
                   spec.type == "NVI" || spec.type == "PVI" || spec.type == "MAMA" ||
                   spec.type == "HT_TRENDLINE" || spec.type == "HT_DCPERIOD" ||
                   spec.type == "HT_DCPHASE" || spec.type == "HT_PHASOR" ||
                   spec.type == "HT_SINE" || spec.type == "HT_TRENDMODE" ||
                   (spec.type.size() >= 3 && spec.type.substr(0, 3) == "CDL")) {
            // no additional params
        } else if (spec.type == "MA") {
            spec.params_key += "_" + std::to_string(spec.period);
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

// -----------------------------------------------------------------------
// Full-indicator list: three typical period variants per numbered type,
// plus one entry per named type.  Used when --indicators is omitted.
// -----------------------------------------------------------------------

static const std::vector<std::pair<std::string, std::vector<int>>> kNumVariants = {
    // Overlap Studies
    {"SMA",       {5, 20, 50}},
    {"EMA",       {5, 20, 50}},
    {"WMA",       {5, 20, 50}},
    {"DEMA",      {5, 20, 50}},
    {"TEMA",      {5, 20, 50}},
    {"TRIMA",     {5, 20, 50}},
    {"KAMA",      {5, 20, 50}},
    {"HMA",       {5, 20, 50}},
    {"T3",        {5, 20, 50}},
    {"LINEARREG", {5, 14, 20}},
    {"MIDPOINT",  {5, 14, 20}},
    {"MIDPRICE",  {5, 14, 20}},
    // Momentum
    {"RSI",       {7, 14, 21}},
    {"CCI",       {14, 20, 50}},
    {"ROC",       {5, 10, 20}},
    {"ROCP",      {5, 10, 20}},
    {"ROCR",      {5, 10, 20}},
    {"ROCR100",   {5, 10, 20}},
    {"CMO",       {7, 14, 21}},
    {"MOM",       {5, 10, 20}},
    {"TRIX",      {9, 14, 21}},
    {"WILLR",     {7, 14, 21}},
    {"ADX",       {7, 14, 21}},
    {"ADXR",      {7, 14, 21}},
    {"DX",        {7, 14, 21}},
    {"MINUS_DI",  {7, 14, 21}},
    {"MINUS_DM",  {7, 14, 21}},
    {"PLUS_DI",   {7, 14, 21}},
    {"PLUS_DM",   {7, 14, 21}},
    {"AROON",     {14, 20, 25}},
    {"AROONOSC",  {14, 20, 25}},
    {"MFI",       {7, 14, 21}},
    {"IMI",       {7, 14, 21}},
    // Volatility
    {"ATR",       {7, 14, 21}},
    {"NATR",      {7, 14, 21}},
    {"STDDEV",    {5, 10, 20}},
    {"BOLLINGER", {20}},
    {"ACCBANDS",  {20}},
    // Volume
    {"CMF",       {7, 14, 21}},
};

static const std::vector<std::string> kNamedIndicators = {
    "MACD", "MACDEXT", "MACDFIX",
    "STOCH", "STOCHF", "STOCHRSI",
    "APO", "PPO", "PVO", "ULTOSC",
    "SAR", "SAREXT", "OBV", "AD", "ADOSC",
    "BOP", "TRANGE", "NVI", "PVI",
    "MAMA",
    "HT_TRENDLINE", "HT_DCPERIOD", "HT_DCPHASE",
    "HT_PHASOR", "HT_SINE", "HT_TRENDMODE",
};

// -----------------------------------------------------------------------
// Indicator metadata table — used to populate the indicator_meta DuckDB
// table and for the --list CLI output.
// -----------------------------------------------------------------------

static const std::vector<IndicatorMeta> kIndicatorMetadata = {
    // ---- Overlap Studies ----
    {"SMA",    "Overlap Studies",  "Simple Moving Average"},
    {"EMA",    "Overlap Studies",  "Exponential Moving Average"},
    {"WMA",    "Overlap Studies",  "Weighted Moving Average"},
    {"DEMA",   "Overlap Studies",  "Double Exponential Moving Average"},
    {"TEMA",   "Overlap Studies",  "Triple Exponential Moving Average"},
    {"TRIMA",  "Overlap Studies",  "Triangular Moving Average"},
    {"KAMA",   "Overlap Studies",  "Kaufman Adaptive Moving Average"},
    {"HMA",    "Overlap Studies",  "Hull Moving Average"},
    {"T3",     "Overlap Studies",  "Triple Exponential Moving Average (T3)"},
    {"VWMA",   "Overlap Studies",  "Volume Weighted Moving Average (not in TA-Lib 0.6.4)"},
    {"LINEARREG","Overlap Studies","Linear Regression"},
    {"MIDPOINT","Overlap Studies", "MidPoint over period"},
    {"MIDPRICE","Overlap Studies", "Midpoint Price over period"},
    {"SAR",    "Overlap Studies",  "Parabolic SAR"},
    {"SAREXT", "Overlap Studies",  "Parabolic SAR - Extended"},
    {"MA",     "Overlap Studies",  "Moving Average (any MA type)"},
    {"HT_TRENDLINE","Overlap Studies","Hilbert Transform - Instantaneous Trendline"},
    {"MAMA",   "Overlap Studies",  "MESA Adaptive Moving Average"},
    // ---- Cycle Indicators ----
    {"HT_DCPERIOD","Cycle Indicators","Hilbert Transform - Dominant Cycle Period"},
    {"HT_DCPHASE","Cycle Indicators","Hilbert Transform - Dominant Cycle Phase"},
    {"HT_PHASOR","Cycle Indicators","Hilbert Transform - Phasor Components"},
    {"HT_SINE","Cycle Indicators","Hilbert Transform - SineWave"},
    {"HT_TRENDMODE","Cycle Indicators","Hilbert Transform - Trend vs Cycle Mode"},
    // ---- Momentum Indicators ----
    {"RSI",    "Momentum Indicators","Relative Strength Index"},
    {"CCI",    "Momentum Indicators","Commodity Channel Index"},
    {"ROC",    "Momentum Indicators","Rate of Change: (price/prevPrice-1)*100"},
    {"ROCP",   "Momentum Indicators","Rate of Change Percentage: (price-prevPrice)/prevPrice"},
    {"ROCR",   "Momentum Indicators","Rate of Change Ratio: price/prevPrice"},
    {"ROCR100","Momentum Indicators","Rate of Change Ratio 100: (price/prevPrice)*100"},
    {"CMO",    "Momentum Indicators","Chande Momentum Oscillator"},
    {"CMOU",   "Momentum Indicators","Chande Momentum Oscillator (Unsmoothed)"},
    {"MOM",    "Momentum Indicators","Momentum"},
    {"TRIX",   "Momentum Indicators","1-day ROC of a Triple Smooth EMA"},
    {"WILLR",  "Momentum Indicators","Williams' %R"},
    {"ADX",    "Momentum Indicators","Average Directional Movement Index"},
    {"ADXR",   "Momentum Indicators","Average Directional Movement Index Rating"},
    {"APO",    "Momentum Indicators","Absolute Price Oscillator"},
    {"AROON",  "Momentum Indicators","Aroon (up & down)"},
    {"AROONOSC","Momentum Indicators","Aroon Oscillator"},
    {"BOP",    "Momentum Indicators","Balance Of Power"},
    {"DX",     "Momentum Indicators","Directional Movement Index"},
    {"IMI",    "Momentum Indicators","Intraday Momentum Index"},
    {"MACD",   "Momentum Indicators","MACD Line, Signal, Histogram (12/26/9)"},
    {"MACDEXT","Momentum Indicators","MACD with controllable MA type"},
    {"MACDFIX","Momentum Indicators","MACD Fix 12/26"},
    {"MFI",    "Momentum Indicators","Money Flow Index"},
    {"MINUS_DI","Momentum Indicators","Minus Directional Indicator (-DI)"},
    {"MINUS_DM","Momentum Indicators","Minus Directional Movement (-DM)"},
    {"PLUS_DI","Momentum Indicators","Plus Directional Indicator (+DI)"},
    {"PLUS_DM","Momentum Indicators","Plus Directional Movement (+DM)"},
    {"PPO",    "Momentum Indicators","Percentage Price Oscillator"},
    {"STOCH",  "Momentum Indicators","Stochastic (%K, %D)"},
    {"STOCHF", "Momentum Indicators","Stochastic Fast (%K, %D)"},
    {"STOCHRSI","Momentum Indicators","Stochastic RSI"},
    {"ULTOSC", "Momentum Indicators","Ultimate Oscillator"},
    // ---- Volatility Indicators ----
    {"ATR",    "Volatility Indicators","Average True Range"},
    {"NATR",   "Volatility Indicators","Normalized Average True Range"},
    {"TRANGE", "Volatility Indicators","True Range"},
    {"STDDEV", "Volatility Indicators","Standard Deviation"},
    {"BOLLINGER","Volatility Indicators","Bollinger Bands (upper, mid, lower)"},
    {"ACCBANDS","Volatility Indicators","Acceleration Bands (upper, mid, lower)"},
    // ---- Volume Indicators ----
    {"AD",     "Volume Indicators","Chaikin A/D Line"},
    {"ADOSC",  "Volume Indicators","Chaikin A/D Oscillator"},
    {"CMF",    "Volume Indicators","Chaikin Money Flow"},
    {"NVI",    "Volume Indicators","Negative Volume Index"},
    {"OBV",    "Volume Indicators","On Balance Volume"},
    {"PVI",    "Volume Indicators","Positive Volume Index"},
    {"PVO",    "Volume Indicators","Percentage Volume Oscillator"},
    // ---- Pattern Recognition ----
    {"CDL2CROWS","Pattern Recognition","Two Crows"},
    {"CDL3BLACKCROWS","Pattern Recognition","Three Black Crows"},
    {"CDL3INSIDE","Pattern Recognition","Three Inside Up/Down"},
    {"CDL3LINESTRIKE","Pattern Recognition","Three-Line Strike"},
    {"CDL3OUTSIDE","Pattern Recognition","Three Outside Up/Down"},
    {"CDL3STARSINSOUTH","Pattern Recognition","Three Stars In The South"},
    {"CDL3WHITESOLDIERS","Pattern Recognition","Three Advancing White Soldiers"},
    {"CDLABANDONEDBABY","Pattern Recognition","Abandoned Baby"},
    {"CDLADVANCEBLOCK","Pattern Recognition","Advance Block"},
    {"CDLBELTHOLD","Pattern Recognition","Belt-hold"},
    {"CDLBREAKAWAY","Pattern Recognition","Breakaway"},
    {"CDLCLOSINGMARUBOZU","Pattern Recognition","Closing Marubozu"},
    {"CDLCONCEALBABYSWALL","Pattern Recognition","Concealing Baby Swallow"},
    {"CDLCOUNTERATTACK","Pattern Recognition","Counterattack"},
    {"CDLDARKCLOUDCOVER","Pattern Recognition","Dark Cloud Cover"},
    {"CDLDOJI","Pattern Recognition","Doji"},
    {"CDLDOJISTAR","Pattern Recognition","Doji Star"},
    {"CDLDRAGONFLYDOJI","Pattern Recognition","Dragonfly Doji"},
    {"CDLENGULFING","Pattern Recognition","Engulfing Pattern"},
    {"CDLEVENINGDOJISTAR","Pattern Recognition","Evening Doji Star"},
    {"CDLEVENINGSTAR","Pattern Recognition","Evening Star"},
    {"CDLGAPSIDESIDEWHITE","Pattern Recognition","Up/Down-gap side-by-side white lines"},
    {"CDLGRAVESTONEDOJI","Pattern Recognition","Gravestone Doji"},
    {"CDLHAMMER","Pattern Recognition","Hammer"},
    {"CDLHANGINGMAN","Pattern Recognition","Hanging Man"},
    {"CDLHARAMI","Pattern Recognition","Harami Pattern"},
    {"CDLHARAMICROSS","Pattern Recognition","Harami Cross Pattern"},
    {"CDLHIGHWAVE","Pattern Recognition","High-Wave Candle"},
    {"CDLHIKKAKE","Pattern Recognition","Hikkake Pattern"},
    {"CDLHIKKAKEMOD","Pattern Recognition","Modified Hikkake Pattern"},
    {"CDLHOMINGPIGEON","Pattern Recognition","Homing Pigeon"},
    {"CDLIDENTICAL3CROWS","Pattern Recognition","Identical Three Crows"},
    {"CDLINNECK","Pattern Recognition","In-Neck Pattern"},
    {"CDLINVERTEDHAMMER","Pattern Recognition","Inverted Hammer"},
    {"CDLKICKING","Pattern Recognition","Kicking"},
    {"CDLKICKINGBYLENGTH","Pattern Recognition","Kicking - bull/bear by longer marubozu"},
    {"CDLLADDERBOTTOM","Pattern Recognition","Ladder Bottom"},
    {"CDLLONGLEGGEDDOJI","Pattern Recognition","Long Legged Doji"},
    {"CDLLONGLINE","Pattern Recognition","Long Line Candle"},
    {"CDLMARUBOZU","Pattern Recognition","Marubozu"},
    {"CDLMATCHINGLOW","Pattern Recognition","Matching Low"},
    {"CDLMATHOLD","Pattern Recognition","Mat Hold"},
    {"CDLMORNINGDOJISTAR","Pattern Recognition","Morning Doji Star"},
    {"CDLMORNINGSTAR","Pattern Recognition","Morning Star"},
    {"CDLONNECK","Pattern Recognition","On-Neck Pattern"},
    {"CDLPIERCING","Pattern Recognition","Piercing Pattern"},
    {"CDLRICKSHAWMAN","Pattern Recognition","Rickshaw Man"},
    {"CDLRISEFALL3METHODS","Pattern Recognition","Rising/Falling Three Methods"},
    {"CDLSEPARATINGLINES","Pattern Recognition","Separating Lines"},
    {"CDLSHOOTINGSTAR","Pattern Recognition","Shooting Star"},
    {"CDLSHORTLINE","Pattern Recognition","Short Line Candle"},
    {"CDLSPINNINGTOP","Pattern Recognition","Spinning Top"},
    {"CDLSTALLEDPATTERN","Pattern Recognition","Stalled Pattern"},
    {"CDLSTICKSANDWICH","Pattern Recognition","Stick Sandwich"},
    {"CDLTAKURI","Pattern Recognition","Takuri (very long lower shadow)"},
    {"CDLTASUKIGAP","Pattern Recognition","Tasuki Gap"},
    {"CDLTHRUSTING","Pattern Recognition","Thrusting Pattern"},
    {"CDLTRISTAR","Pattern Recognition","Tristar Pattern"},
    {"CDLUNIQUE3RIVER","Pattern Recognition","Unique 3 River"},
    {"CDLUPSIDEGAP2CROWS","Pattern Recognition","Upside Gap Two Crows"},
    {"CDLXSIDEGAP3METHODS","Pattern Recognition","Upside/Downside Gap Three Methods"},
};

// -----------------------------------------------------------------------
// Full-indicator list: three typical period variants per numbered type,
// plus named indicator entries and all CDL patterns.
// -----------------------------------------------------------------------

std::vector<std::string> default_all_indicators() {
    std::vector<std::string> out;
    for (const auto& [base, periods] : kNumVariants) {
        for (int p : periods) {
            out.push_back(base + std::to_string(p));
        }
    }
    out.insert(out.end(), kNamedIndicators.begin(), kNamedIndicators.end());
    for (const auto& m : kIndicatorMetadata) {
        if (m.name.size() >= 3 && m.name.substr(0, 3) == "CDL") {
            out.push_back(m.name);
        }
    }
    return out;
}

const std::vector<IndicatorMeta>& get_indicator_metadata() {
    return kIndicatorMetadata;
}

}  // namespace featac
