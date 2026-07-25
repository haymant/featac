#include "indicators/calculator.hpp"

#include <ta-lib/ta_libc.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <stdexcept>

namespace featac {

namespace {

std::vector<double> extract_close(const std::vector<OHLCVBar>& bars) {
    std::vector<double> out;
    out.reserve(bars.size());
    for (const auto& bar : bars) out.push_back(bar.close);
    return out;
}
std::vector<double> extract_open(const std::vector<OHLCVBar>& bars) {
    std::vector<double> out;
    out.reserve(bars.size());
    for (const auto& bar : bars) out.push_back(bar.open);
    return out;
}
std::vector<double> extract_high(const std::vector<OHLCVBar>& bars) {
    std::vector<double> out;
    out.reserve(bars.size());
    for (const auto& bar : bars) out.push_back(bar.high);
    return out;
}
std::vector<double> extract_low(const std::vector<OHLCVBar>& bars) {
    std::vector<double> out;
    out.reserve(bars.size());
    for (const auto& bar : bars) out.push_back(bar.low);
    return out;
}
std::vector<double> extract_volume(const std::vector<OHLCVBar>& bars) {
    std::vector<double> out;
    out.reserve(bars.size());
    for (const auto& bar : bars) out.push_back(static_cast<double>(bar.volume));
    return out;
}

// Shift TA-Lib output (indexed from outBeg) to align with input array
std::vector<double> talib_result(const double* out, int outBeg, int outNb, int size) {
    std::vector<double> result(size, NAN);
    for (int i = 0; i < outNb && (outBeg + i) < size; ++i) {
        result[outBeg + i] = out[i];
    }
    return result;
}

// Single-input TA-Lib wrapper, one optional parameter
std::vector<double> talib_1(const std::vector<double>& in,
                            TA_RetCode (*func)(int,int,const double*,int,int*,int*,double*),
                            int opt) {
    if (in.empty()) return {};
    std::vector<double> out(in.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(in.size()) - 1, in.data(), opt, &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(in.size()));
}

// Single-input TA-Lib wrapper, no optional parameter
std::vector<double> talib_1_noopt(const std::vector<double>& in,
                                  TA_RetCode (*func)(int,int,const double*,int*,int*,double*)) {
    if (in.empty()) return {};
    std::vector<double> out(in.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(in.size()) - 1, in.data(), &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(in.size()));
}

// Single-input TA-Lib wrapper, two optional params
std::vector<double> talib_1_2opt(const std::vector<double>& in,
                                 TA_RetCode (*func)(int,int,const double*,double,double,int*,int*,double*),
                                 double opt1, double opt2) {
    if (in.empty()) return {};
    std::vector<double> out(in.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(in.size()) - 1, in.data(), opt1, opt2, &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(in.size()));
}

// Triple-input (H,L,C), no optional param
std::vector<double> talib_3_noopt(const std::vector<double>& h, const std::vector<double>& l,
                                  const std::vector<double>& c,
                                  TA_RetCode (*func)(int,int,const double*,const double*,const double*,int*,int*,double*)) {
    if (h.empty()) return {};
    std::vector<double> out(h.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(h.size()) - 1, h.data(), l.data(), c.data(), &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(h.size()));
}

// Quad-input (H,L,C,V), single optional param
std::vector<double> talib_4_1(const std::vector<double>& h, const std::vector<double>& l,
                              const std::vector<double>& c, const std::vector<double>& v,
                              TA_RetCode (*func)(int,int,const double*,const double*,const double*,const double*,int,int*,int*,double*),
                              int opt) {
    if (h.empty()) return {};
    std::vector<double> out(h.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(h.size()) - 1, h.data(), l.data(), c.data(), v.data(), opt, &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(h.size()));
}

// Triple-input TA-Lib wrapper
std::vector<double> talib_3(const std::vector<double>& h, const std::vector<double>& l,
                            const std::vector<double>& c,
                            TA_RetCode (*func)(int,int,const double*,const double*,const double*,int,int*,int*,double*),
                            int opt) {
    if (h.empty()) return {};
    std::vector<double> out(h.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(h.size()) - 1, h.data(), l.data(), c.data(), opt, &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(h.size()));
}

// Dual-input (H,L) TA-Lib wrapper, one optional param
std::vector<double> talib_2(const std::vector<double>& h, const std::vector<double>& l,
                            TA_RetCode (*func)(int,int,const double*,const double*,int,int*,int*,double*),
                            int opt) {
    if (h.empty()) return {};
    std::vector<double> out(h.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(h.size()) - 1, h.data(), l.data(), opt, &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(h.size()));
}

// HMA (Hull Moving Average) — not in TA-Lib 0.6.4
std::vector<double> hma(const std::vector<double>& data, int period) {
    std::vector<double> out(data.size(), NAN);
    if (period <= 1) return out;
    int half = period / 2;
    int sqrt_per = static_cast<int>(std::sqrt(period));

    // WMA of half period
    auto wma_half = [&](int start) -> double {
        double sum = 0.0, wsum = 0.0;
        for (int i = 0; i < half; ++i) {
            double w = static_cast<double>(i + 1);
            sum += w * data[start - half + 1 + i];
            wsum += w;
        }
        return sum / wsum;
    };
    // WMA full period
    auto wma_full = [&](int start) -> double {
        double sum = 0.0, wsum = 0.0;
        for (int i = 0; i < period; ++i) {
            double w = static_cast<double>(i + 1);
            sum += w * data[start - period + 1 + i];
            wsum += w;
        }
        return sum / wsum;
    };
    // WMA of the sqrt period
    auto wma_sqrt = [&](const std::vector<double>& d, int start) -> double {
        double sum = 0.0, wsum = 0.0;
        for (int i = 0; i < sqrt_per; ++i) {
            double w = static_cast<double>(i + 1);
            sum += w * d[start - sqrt_per + 1 + i];
            wsum += w;
        }
        return sum / wsum;
    };

    std::vector<double> hull(data.size(), NAN);
    for (size_t i = static_cast<size_t>(period); i < data.size(); ++i) {
        double wma1 = 2.0 * wma_half(static_cast<int>(i)) - wma_full(static_cast<int>(i));
        hull[i] = wma1;
    }
    for (size_t i = static_cast<size_t>(period + sqrt_per - 1); i < data.size(); ++i) {
        out[i] = wma_sqrt(hull, static_cast<int>(i));
    }
    return out;
}

// Candlestick pattern helpers — dispatch via if/else chain.
// Some CDL patterns require a penetration parameter (0.3 is the TA-Lib default).
#define CDL_CALL(func) func(0, sz - 1, o.data(), h.data(), l.data(), c.data(), &beg, &nb, int_out.data())
#define CDL_CALL_PEN(func) func(0, sz - 1, o.data(), h.data(), l.data(), c.data(), 0.3, &beg, &nb, int_out.data())

static std::vector<double> talib_cdl(const std::vector<double>& o,
                                     const std::vector<double>& h,
                                     const std::vector<double>& l,
                                     const std::vector<double>& c,
                                     const std::string& type) {
    if (o.empty()) return {};
    std::vector<double> out(o.size(), NAN);
    std::vector<int> int_out(o.size());
    int beg = 0, nb = 0;
    int sz = static_cast<int>(o.size());
         if (type == "CDL2CROWS")          CDL_CALL(TA_CDL2CROWS);
    else if (type == "CDL3BLACKCROWS")     CDL_CALL(TA_CDL3BLACKCROWS);
    else if (type == "CDL3INSIDE")         CDL_CALL(TA_CDL3INSIDE);
    else if (type == "CDL3LINESTRIKE")     CDL_CALL(TA_CDL3LINESTRIKE);
    else if (type == "CDL3OUTSIDE")        CDL_CALL(TA_CDL3OUTSIDE);
    else if (type == "CDL3STARSINSOUTH")   CDL_CALL(TA_CDL3STARSINSOUTH);
    else if (type == "CDL3WHITESOLDIERS")  CDL_CALL(TA_CDL3WHITESOLDIERS);
    else if (type == "CDLABANDONEDBABY")   CDL_CALL_PEN(TA_CDLABANDONEDBABY);
    else if (type == "CDLADVANCEBLOCK")    CDL_CALL(TA_CDLADVANCEBLOCK);
    else if (type == "CDLBELTHOLD")        CDL_CALL(TA_CDLBELTHOLD);
    else if (type == "CDLBREAKAWAY")       CDL_CALL(TA_CDLBREAKAWAY);
    else if (type == "CDLCLOSINGMARUBOZU") CDL_CALL(TA_CDLCLOSINGMARUBOZU);
    else if (type == "CDLCONCEALBABYSWALL") CDL_CALL(TA_CDLCONCEALBABYSWALL);
    else if (type == "CDLCOUNTERATTACK")   CDL_CALL(TA_CDLCOUNTERATTACK);
    else if (type == "CDLDARKCLOUDCOVER")  CDL_CALL_PEN(TA_CDLDARKCLOUDCOVER);
    else if (type == "CDLDOJI")            CDL_CALL(TA_CDLDOJI);
    else if (type == "CDLDOJISTAR")        CDL_CALL(TA_CDLDOJISTAR);
    else if (type == "CDLDRAGONFLYDOJI")   CDL_CALL(TA_CDLDRAGONFLYDOJI);
    else if (type == "CDLENGULFING")       CDL_CALL(TA_CDLENGULFING);
    else if (type == "CDLEVENINGDOJISTAR") CDL_CALL_PEN(TA_CDLEVENINGDOJISTAR);
    else if (type == "CDLEVENINGSTAR")     CDL_CALL_PEN(TA_CDLEVENINGSTAR);
    else if (type == "CDLGAPSIDESIDEWHITE") CDL_CALL(TA_CDLGAPSIDESIDEWHITE);
    else if (type == "CDLGRAVESTONEDOJI")  CDL_CALL(TA_CDLGRAVESTONEDOJI);
    else if (type == "CDLHAMMER")          CDL_CALL(TA_CDLHAMMER);
    else if (type == "CDLHANGINGMAN")      CDL_CALL(TA_CDLHANGINGMAN);
    else if (type == "CDLHARAMI")          CDL_CALL(TA_CDLHARAMI);
    else if (type == "CDLHARAMICROSS")     CDL_CALL(TA_CDLHARAMICROSS);
    else if (type == "CDLHIGHWAVE")        CDL_CALL(TA_CDLHIGHWAVE);
    else if (type == "CDLHIKKAKE")         CDL_CALL(TA_CDLHIKKAKE);
    else if (type == "CDLHIKKAKEMOD")      CDL_CALL(TA_CDLHIKKAKEMOD);
    else if (type == "CDLHOMINGPIGEON")    CDL_CALL(TA_CDLHOMINGPIGEON);
    else if (type == "CDLIDENTICAL3CROWS") CDL_CALL(TA_CDLIDENTICAL3CROWS);
    else if (type == "CDLINNECK")          CDL_CALL(TA_CDLINNECK);
    else if (type == "CDLINVERTEDHAMMER")  CDL_CALL(TA_CDLINVERTEDHAMMER);
    else if (type == "CDLKICKING")         CDL_CALL(TA_CDLKICKING);
    else if (type == "CDLKICKINGBYLENGTH") CDL_CALL(TA_CDLKICKINGBYLENGTH);
    else if (type == "CDLLADDERBOTTOM")    CDL_CALL(TA_CDLLADDERBOTTOM);
    else if (type == "CDLLONGLEGGEDDOJI")  CDL_CALL(TA_CDLLONGLEGGEDDOJI);
    else if (type == "CDLLONGLINE")        CDL_CALL(TA_CDLLONGLINE);
    else if (type == "CDLMARUBOZU")        CDL_CALL(TA_CDLMARUBOZU);
    else if (type == "CDLMATCHINGLOW")     CDL_CALL(TA_CDLMATCHINGLOW);
    else if (type == "CDLMATHOLD")         CDL_CALL_PEN(TA_CDLMATHOLD);
    else if (type == "CDLMORNINGDOJISTAR") CDL_CALL_PEN(TA_CDLMORNINGDOJISTAR);
    else if (type == "CDLMORNINGSTAR")     CDL_CALL_PEN(TA_CDLMORNINGSTAR);
    else if (type == "CDLONNECK")          CDL_CALL(TA_CDLONNECK);
    else if (type == "CDLPIERCING")        CDL_CALL(TA_CDLPIERCING);
    else if (type == "CDLRICKSHAWMAN")     CDL_CALL(TA_CDLRICKSHAWMAN);
    else if (type == "CDLRISEFALL3METHODS") CDL_CALL(TA_CDLRISEFALL3METHODS);
    else if (type == "CDLSEPARATINGLINES") CDL_CALL(TA_CDLSEPARATINGLINES);
    else if (type == "CDLSHOOTINGSTAR")    CDL_CALL(TA_CDLSHOOTINGSTAR);
    else if (type == "CDLSHORTLINE")       CDL_CALL(TA_CDLSHORTLINE);
    else if (type == "CDLSPINNINGTOP")     CDL_CALL(TA_CDLSPINNINGTOP);
    else if (type == "CDLSTALLEDPATTERN")  CDL_CALL(TA_CDLSTALLEDPATTERN);
    else if (type == "CDLSTICKSANDWICH")   CDL_CALL(TA_CDLSTICKSANDWICH);
    else if (type == "CDLTAKURI")          CDL_CALL(TA_CDLTAKURI);
    else if (type == "CDLTASUKIGAP")       CDL_CALL(TA_CDLTASUKIGAP);
    else if (type == "CDLTHRUSTING")       CDL_CALL(TA_CDLTHRUSTING);
    else if (type == "CDLTRISTAR")         CDL_CALL(TA_CDLTRISTAR);
    else if (type == "CDLUNIQUE3RIVER")    CDL_CALL(TA_CDLUNIQUE3RIVER);
    else if (type == "CDLUPSIDEGAP2CROWS") CDL_CALL(TA_CDLUPSIDEGAP2CROWS);
    else if (type == "CDLXSIDEGAP3METHODS") CDL_CALL(TA_CDLXSIDEGAP3METHODS);
#undef CDL_CALL
#undef CDL_CALL_PEN
    for (int i = 0; i < nb && (beg + i) < sz; ++i) {
        out[beg + i] = static_cast<double>(int_out[i]);
    }
    return out;
}

}  // anonymous namespace

std::vector<IndicatorRow> IndicatorCalculator::compute(const std::vector<OHLCVBar>& bars,
                                                       const IndicatorSpec& spec) {
    std::vector<IndicatorRow> rows;
    rows.reserve(bars.size());
    for (const auto& bar : bars) {
        IndicatorRow row;
        row.date = bar.date;
        row.timestamp = bar.timestamp;
        rows.push_back(std::move(row));
    }

    const auto closes = extract_close(bars);
    const auto highs = extract_high(bars);
    const auto lows = extract_low(bars);
    const auto volumes = extract_volume(bars);
    const int size = static_cast<int>(bars.size());

    // --- Overlap Studies ---
    if (spec.type == "SMA") {
        const auto v = talib_1(closes, TA_SMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "EMA") {
        const auto v = talib_1(closes, TA_EMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "WMA") {
        const auto v = talib_1(closes, TA_WMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "DEMA") {
        const auto v = talib_1(closes, TA_DEMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "TEMA") {
        const auto v = talib_1(closes, TA_TEMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "TRIMA") {
        const auto v = talib_1(closes, TA_TRIMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "HMA") {
        const auto v = hma(closes, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "KAMA") {
        const auto v = talib_1(closes, TA_KAMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "T3") {
        if (!closes.empty()) {
            std::vector<double> out(closes.size());
            int beg = 0, nb = 0;
            TA_T3(0, size - 1, closes.data(), spec.period, 0.7, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }
    } else if (spec.type == "LINEARREG") {
        const auto v = talib_1(closes, TA_LINEARREG, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "MIDPOINT") {
        const auto v = talib_1(closes, TA_MIDPOINT, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "MIDPRICE") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_MIDPRICE(0, size - 1, highs.data(), lows.data(), spec.period, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }
    } else if (spec.type == "SAR") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_SAR(0, size - 1, highs.data(), lows.data(), 0.02, 0.2, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }
    } else if (spec.type == "SAREXT") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_SAREXT(0, size - 1, highs.data(), lows.data(),
                      0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.02, 0.2, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }
    } else if (spec.type == "MAMA") {
        if (!closes.empty()) {
            std::vector<double> mama(closes.size()), fama(closes.size());
            int beg = 0, nb = 0;
            TA_MAMA(0, size - 1, closes.data(), 0.5, 0.05, &beg, &nb, mama.data(), fama.data());
            const auto m = talib_result(mama.data(), beg, nb, size);
            const auto f = talib_result(fama.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(m[i])) rows[i].values["MAMA"] = m[i];
                if (!std::isnan(f[i])) rows[i].values["MAMA_FAMA"] = f[i];
            }
        }
    } else if (spec.type == "MA") {
        if (!closes.empty()) {
            std::vector<double> out(closes.size());
            int beg = 0, nb = 0;
            TA_MA(0, size - 1, closes.data(), spec.period, TA_MAType_SMA, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }
    } else if (spec.type == "HT_TRENDLINE") {
        const auto v = talib_1_noopt(closes, TA_HT_TRENDLINE);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["HT_TRENDLINE"] = v[i];

    // --- Cycle Indicators ---
    } else if (spec.type == "HT_DCPERIOD") {
        const auto v = talib_1_noopt(closes, TA_HT_DCPERIOD);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["HT_DCPERIOD"] = v[i];
    } else if (spec.type == "HT_DCPHASE") {
        const auto v = talib_1_noopt(closes, TA_HT_DCPHASE);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["HT_DCPHASE"] = v[i];
    } else if (spec.type == "HT_PHASOR") {
        if (!closes.empty()) {
            std::vector<double> ip(closes.size()), qd(closes.size());
            int beg = 0, nb = 0;
            TA_HT_PHASOR(0, size - 1, closes.data(), &beg, &nb, ip.data(), qd.data());
            const auto inphase = talib_result(ip.data(), beg, nb, size);
            const auto quad = talib_result(qd.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(inphase[i])) rows[i].values["HT_INPHASE"] = inphase[i];
                if (!std::isnan(quad[i])) rows[i].values["HT_QUADRATURE"] = quad[i];
            }
        }
    } else if (spec.type == "HT_SINE") {
        if (!closes.empty()) {
            std::vector<double> sine(closes.size()), leadsine(closes.size());
            int beg = 0, nb = 0;
            TA_HT_SINE(0, size - 1, closes.data(), &beg, &nb, sine.data(), leadsine.data());
            const auto s = talib_result(sine.data(), beg, nb, size);
            const auto ls = talib_result(leadsine.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(s[i])) rows[i].values["HT_SINE"] = s[i];
                if (!std::isnan(ls[i])) rows[i].values["HT_LEADSINE"] = ls[i];
            }
        }
    } else if (spec.type == "HT_TRENDMODE") {
        if (!closes.empty()) {
            std::vector<int> out_int(closes.size());
            std::vector<double> out(closes.size(), NAN);
            int beg = 0, nb = 0;
            TA_HT_TRENDMODE(0, size - 1, closes.data(), &beg, &nb, out_int.data());
            for (int i = 0; i < nb && (beg + i) < size; ++i) {
                out[beg + i] = static_cast<double>(out_int[i]);
            }
            for (int i = 0; i < size; ++i) if (!std::isnan(out[i])) rows[i].values["HT_TRENDMODE"] = out[i];
        }

    // --- Momentum / Oscillator ---
    } else if (spec.type == "RSI") {
        const auto v = talib_1(closes, TA_RSI, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "CCI") {
        const auto v = talib_3(highs, lows, closes, TA_CCI, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "ROC") {
        const auto v = talib_1(closes, TA_ROC, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "ROCP") {
        const auto v = talib_1(closes, TA_ROCP, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "ROCR") {
        const auto v = talib_1(closes, TA_ROCR, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "ROCR100") {
        const auto v = talib_1(closes, TA_ROCR100, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "CMO") {
        const auto v = talib_1(closes, TA_CMO, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "CMOU") {
        const auto v = talib_1(closes, TA_CMO, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "MOM") {
        const auto v = talib_1(closes, TA_MOM, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "TRIX") {
        const auto v = talib_1(closes, TA_TRIX, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "WILLR" || spec.type == "WILLIAMSR") {
        const auto v = talib_3(highs, lows, closes, TA_WILLR, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "DX") {
        const auto v = talib_3(highs, lows, closes, TA_DX, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "ADX") {
        const auto v = talib_3(highs, lows, closes, TA_ADX, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "ADXR") {
        const auto v = talib_3(highs, lows, closes, TA_ADXR, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "MINUS_DI") {
        const auto v = talib_3(highs, lows, closes, TA_MINUS_DI, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "MINUS_DM") {
        const auto v = talib_2(highs, lows, TA_MINUS_DM, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "PLUS_DI") {
        const auto v = talib_3(highs, lows, closes, TA_PLUS_DI, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "PLUS_DM") {
        const auto v = talib_2(highs, lows, TA_PLUS_DM, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "IMI") {
        const auto v = talib_1(closes, TA_CMO, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "BOP") {
        const auto opens = extract_open(bars);
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_BOP(0, size - 1, opens.data(), highs.data(), lows.data(), closes.data(), &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["BOP"] = v[i];
        }
    } else if (spec.type == "APO") {
        if (!closes.empty()) {
            std::vector<double> out(closes.size());
            int beg = 0, nb = 0;
            TA_APO(0, size - 1, closes.data(), spec.period, spec.period2, TA_MAType_EMA, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["APO"] = v[i];
        }
    } else if (spec.type == "PPO") {
        if (!closes.empty()) {
            std::vector<double> out(closes.size());
            int beg = 0, nb = 0;
            TA_PPO(0, size - 1, closes.data(), spec.period, spec.period2, TA_MAType_EMA, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }
    } else if (spec.type == "STOCH") {
        if (!highs.empty()) {
            std::vector<double> k_out(highs.size()), d_out(highs.size());
            int beg = 0, nb = 0;
            TA_STOCH(0, size - 1, highs.data(), lows.data(), closes.data(),
                     spec.period, spec.period2 > 0 ? spec.period2 : 3,
                     TA_MAType_EMA, spec.signal > 0 ? spec.signal : 3, TA_MAType_EMA,
                     &beg, &nb, k_out.data(), d_out.data());
            const auto k = talib_result(k_out.data(), beg, nb, size);
            const auto d = talib_result(d_out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(k[i])) rows[i].values["STOCH_K"] = k[i];
                if (!std::isnan(d[i])) rows[i].values["STOCH_D"] = d[i];
            }
        }
    } else if (spec.type == "STOCHF") {
        if (!highs.empty()) {
            std::vector<double> k_out(highs.size()), d_out(highs.size());
            int beg = 0, nb = 0;
            TA_STOCHF(0, size - 1, highs.data(), lows.data(), closes.data(),
                      spec.period, spec.period2 > 0 ? spec.period2 : 3,
                      TA_MAType_EMA, &beg, &nb, k_out.data(), d_out.data());
            const auto k = talib_result(k_out.data(), beg, nb, size);
            const auto d = talib_result(d_out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(k[i])) rows[i].values["STOCHF_K"] = k[i];
                if (!std::isnan(d[i])) rows[i].values["STOCHF_D"] = d[i];
            }
        }
    } else if (spec.type == "STOCHRSI") {
        if (!closes.empty()) {
            std::vector<double> k_out(closes.size()), d_out(closes.size());
            int beg = 0, nb = 0;
            TA_STOCHRSI(0, size - 1, closes.data(), spec.period,
                        spec.period2 > 0 ? spec.period2 : 3,
                        spec.signal > 0 ? spec.signal : 3,
                        TA_MAType_EMA, &beg, &nb, k_out.data(), d_out.data());
            const auto k = talib_result(k_out.data(), beg, nb, size);
            const auto d = talib_result(d_out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(k[i])) rows[i].values["STOCHRSI_K"] = k[i];
                if (!std::isnan(d[i])) rows[i].values["STOCHRSI_D"] = d[i];
            }
        }
    } else if (spec.type == "ULTOSC") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            int p1 = spec.period > 0 ? spec.period : 7;
            int p2 = spec.period2 > 0 ? spec.period2 : 14;
            int p3 = spec.signal > 0 ? spec.signal : 28;
            TA_ULTOSC(0, size - 1, highs.data(), lows.data(), closes.data(),
                      p1, p2, p3, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["ULTOSC"] = v[i];
        }
    } else if (spec.type == "AROONOSC") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_AROONOSC(0, size - 1, highs.data(), lows.data(), spec.period, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }

    // --- Volatility ---
    } else if (spec.type == "ATR") {
        const auto v = talib_3(highs, lows, closes, TA_ATR, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "NATR") {
        const auto v = talib_3(highs, lows, closes, TA_NATR, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "TRANGE") {
        if (!highs.empty()) {
            const auto v = talib_3_noopt(highs, lows, closes, TA_TRANGE);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["TRANGE"] = v[i];
        }
    } else if (spec.type == "STDDEV") {
        if (!closes.empty()) {
            std::vector<double> out(closes.size());
            int beg = 0, nb = 0;
            TA_STDDEV(0, size - 1, closes.data(), spec.period, spec.stddev, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }

    // --- Volume ---
    } else if (spec.type == "OBV") {
        if (!closes.empty()) {
            std::vector<double> out(closes.size());
            int beg = 0, nb = 0;
            TA_OBV(0, size - 1, closes.data(), volumes.data(), &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["OBV"] = v[i];
        }
    } else if (spec.type == "AD") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_AD(0, size - 1, highs.data(), lows.data(), closes.data(), volumes.data(), &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["AD"] = v[i];
        }
    } else if (spec.type == "ADOSC") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            int fast = spec.period > 0 ? spec.period : 3;
            int slow = spec.period2 > 0 ? spec.period2 : 10;
            TA_ADOSC(0, size - 1, highs.data(), lows.data(), closes.data(), volumes.data(),
                     fast, slow, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["ADOSC"] = v[i];
        }
    } else if (spec.type == "MFI") {
        if (!highs.empty()) {
            const auto v = talib_4_1(highs, lows, closes, volumes, TA_MFI, spec.period);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }
    } else if (spec.type == "CMF") {
        if (!highs.empty()) {
            std::vector<double> out(size, NAN);
            for (int i = spec.period - 1; i < size; ++i) {
                double mf_sum = 0.0, vol_sum = 0.0;
                for (int j = i - spec.period + 1; j <= i; ++j) {
                    double hl = highs[j] - lows[j];
                    if (hl > 0.0) {
                        double mfm = ((closes[j] - lows[j]) - (highs[j] - closes[j])) / hl;
                        mf_sum += mfm * volumes[j];
                    }
                    vol_sum += volumes[j];
                }
                if (vol_sum > 0.0) out[i] = mf_sum / vol_sum;
            }
            for (int i = 0; i < size; ++i) if (!std::isnan(out[i])) rows[i].values[spec.name] = out[i];
        }
    } else if (spec.type == "NVI") {
        // NVI = cumulative indicator: start at 1000, add ROC on volume-expansion days
        if (!closes.empty()) {
            std::vector<double> out(closes.size(), NAN);
            out[0] = 1000.0;
            for (int i = 1; i < size; ++i) {
                if (volumes[i] <= volumes[i - 1]) {
                    out[i] = out[i - 1];
                } else {
                    double roc = (closes[i] - closes[i - 1]) / closes[i - 1];
                    out[i] = out[i - 1] + roc * out[i - 1];
                }
            }
            for (int i = 0; i < size; ++i) if (!std::isnan(out[i])) rows[i].values["NVI"] = out[i];
        }
    } else if (spec.type == "PVI") {
        // PVI = cumulative indicator: start at 1000, add ROC on volume-decline days
        if (!closes.empty()) {
            std::vector<double> out(closes.size(), NAN);
            out[0] = 1000.0;
            for (int i = 1; i < size; ++i) {
                if (volumes[i] >= volumes[i - 1]) {
                    out[i] = out[i - 1];
                } else {
                    double roc = (closes[i] - closes[i - 1]) / closes[i - 1];
                    out[i] = out[i - 1] + roc * out[i - 1];
                }
            }
            for (int i = 0; i < size; ++i) if (!std::isnan(out[i])) rows[i].values["PVI"] = out[i];
        }
    } else if (spec.type == "PVO") {
        if (!closes.empty()) {
            std::vector<double> out(closes.size());
            int beg = 0, nb = 0;
            TA_PPO(0, size - 1, volumes.data(), spec.period, spec.period2, TA_MAType_EMA, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["PVO"] = v[i];
        }

    // --- Pattern Recognition ---
    } else if (spec.type.size() >= 3 && spec.type.substr(0, 3) == "CDL") {
        const auto opens = extract_open(bars);
        if (!opens.empty()) {
            const auto v = talib_cdl(opens, highs, lows, closes, spec.type);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(v[i])) rows[i].values[spec.type] = v[i];
            }
        }

    // --- Multi-line indicators ---
    } else if (spec.type == "MACD" || spec.type == "MACDEXT") {
        if (!closes.empty()) {
            std::vector<double> line(closes.size()), signal(closes.size()), hist(closes.size());
            int beg = 0, nb = 0;
            if (spec.type == "MACDEXT") {
                TA_MACDEXT(0, size - 1, closes.data(), spec.period, TA_MAType_EMA,
                           spec.period2, TA_MAType_EMA, spec.signal, TA_MAType_EMA,
                           &beg, &nb, line.data(), signal.data(), hist.data());
            } else {
                TA_MACD(0, size - 1, closes.data(), spec.period, spec.period2, spec.signal,
                        &beg, &nb, line.data(), signal.data(), hist.data());
            }
            const auto l = talib_result(line.data(), beg, nb, size);
            const auto s = talib_result(signal.data(), beg, nb, size);
            const auto h = talib_result(hist.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(l[i])) rows[i].values["MACD_LINE"] = l[i];
                if (!std::isnan(s[i])) rows[i].values["MACD_SIGNAL"] = s[i];
                if (!std::isnan(h[i])) rows[i].values["MACD_HIST"] = h[i];
            }
        }
    } else if (spec.type == "MACDFIX") {
        if (!closes.empty()) {
            std::vector<double> line(closes.size()), signal(closes.size()), hist(closes.size());
            int beg = 0, nb = 0;
            TA_MACDFIX(0, size - 1, closes.data(), spec.signal,
                       &beg, &nb, line.data(), signal.data(), hist.data());
            const auto l = talib_result(line.data(), beg, nb, size);
            const auto s = talib_result(signal.data(), beg, nb, size);
            const auto h = talib_result(hist.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(l[i])) rows[i].values["MACD_LINE"] = l[i];
                if (!std::isnan(s[i])) rows[i].values["MACD_SIGNAL"] = s[i];
                if (!std::isnan(h[i])) rows[i].values["MACD_HIST"] = h[i];
            }
        }
    } else if (spec.type == "BOLLINGER") {
        if (!closes.empty()) {
            std::vector<double> upper(closes.size()), mid(closes.size()), lower(closes.size());
            int beg = 0, nb = 0;
            TA_BBANDS(0, size - 1, closes.data(), spec.period, spec.stddev, spec.stddev,
                      TA_MAType_SMA, &beg, &nb, upper.data(), mid.data(), lower.data());
            const auto u = talib_result(upper.data(), beg, nb, size);
            const auto m = talib_result(mid.data(), beg, nb, size);
            const auto lo = talib_result(lower.data(), beg, nb, size);
            const std::string pfx = spec.name;
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(u[i])) rows[i].values[pfx + "_UPPER"] = u[i];
                if (!std::isnan(m[i])) rows[i].values[pfx + "_MID"] = m[i];
                if (!std::isnan(lo[i])) rows[i].values[pfx + "_LOWER"] = lo[i];
            }
        }
    } else if (spec.type == "ACCBANDS") {
        if (!closes.empty()) {
            std::vector<double> upper(closes.size()), mid(closes.size()), lower(closes.size());
            int beg = 0, nb = 0;
            TA_BBANDS(0, size - 1, closes.data(), spec.period, spec.stddev, spec.stddev,
                      TA_MAType_SMA, &beg, &nb, upper.data(), mid.data(), lower.data());
            const auto u = talib_result(upper.data(), beg, nb, size);
            const auto m = talib_result(mid.data(), beg, nb, size);
            const auto lo = talib_result(lower.data(), beg, nb, size);
            const std::string pfx = spec.name;
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(u[i])) rows[i].values[pfx + "_UPPER"] = u[i];
                if (!std::isnan(m[i])) rows[i].values[pfx + "_MID"] = m[i];
                if (!std::isnan(lo[i])) rows[i].values[pfx + "_LOWER"] = lo[i];
            }
        }
    } else if (spec.type == "AROON") {
        if (!highs.empty()) {
            std::vector<double> up(highs.size()), down(highs.size());
            int beg = 0, nb = 0;
            TA_AROON(0, size - 1, highs.data(), lows.data(), spec.period, &beg, &nb,
                     down.data(), up.data());
            const auto u = talib_result(up.data(), beg, nb, size);
            const auto d = talib_result(down.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) {
                if (!std::isnan(u[i])) rows[i].values["AROON_UP"] = u[i];
                if (!std::isnan(d[i])) rows[i].values["AROON_DOWN"] = d[i];
            }
        }
    }

    return rows;
}

std::vector<IndicatorRow> IndicatorCalculator::compute_all(
    const std::vector<OHLCVBar>& bars,
    const std::vector<IndicatorSpec>& specs) {
    std::vector<IndicatorRow> merged;
    merged.reserve(bars.size());
    for (const auto& bar : bars) {
        IndicatorRow row;
        row.date = bar.date;
        row.timestamp = bar.timestamp;
        merged.push_back(std::move(row));
    }

    for (const auto& spec : specs) {
        const auto computed = compute(bars, spec);
        for (size_t i = 0; i < merged.size() && i < computed.size(); ++i) {
            for (const auto& [k, v] : computed[i].values) {
                merged[i].values[k] = v;
            }
        }
    }
    return merged;
}

}  // namespace featac
