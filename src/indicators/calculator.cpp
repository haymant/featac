#include "indicators/calculator.hpp"

#include <ta-lib/ta_libc.h>

#include <algorithm>
#include <cmath>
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

// Single-input TA-Lib wrapper
std::vector<double> talib_1(const std::vector<double>& in,
                            TA_RetCode (*func)(int,int,const double*,int,int*,int*,double*),
                            int opt) {
    if (in.empty()) return {};
    std::vector<double> out(in.size());
    int beg = 0, nb = 0;
    func(0, static_cast<int>(in.size()) - 1, in.data(), opt, &beg, &nb, out.data());
    return talib_result(out.data(), beg, nb, static_cast<int>(in.size()));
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

    // --- Trend indicators ---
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
    } else if (spec.type == "HMA") {
        const auto v = hma(closes, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "KAMA") {
        const auto v = talib_1(closes, TA_KAMA, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "LINEARREG") {
        const auto v = talib_1(closes, TA_LINEARREG, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "SAR") {
        if (!highs.empty()) {
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_SAR(0, size - 1, highs.data(), lows.data(), 0.02, 0.2, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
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
    } else if (spec.type == "CMO") {
        const auto v = talib_1(closes, TA_CMO, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "TRIX") {
        const auto v = talib_1(closes, TA_TRIX, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
    } else if (spec.type == "WILLIAMSR") {
        const auto v = talib_3(highs, lows, closes, TA_WILLR, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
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
            // Default periods: 7, 14, 28
            int p1 = spec.period > 0 ? spec.period : 7;
            int p2 = spec.period2 > 0 ? spec.period2 : 14;
            int p3 = spec.signal > 0 ? spec.signal : 28;
            TA_ULTOSC(0, size - 1, highs.data(), lows.data(), closes.data(),
                      p1, p2, p3, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values["ULTOSC"] = v[i];
        }

    // --- Volatility ---
    } else if (spec.type == "ATR") {
        const auto v = talib_3(highs, lows, closes, TA_ATR, spec.period);
        for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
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
            std::vector<double> out(highs.size());
            int beg = 0, nb = 0;
            TA_MFI(0, size - 1, highs.data(), lows.data(), closes.data(), volumes.data(),
                   spec.period, &beg, &nb, out.data());
            const auto v = talib_result(out.data(), beg, nb, size);
            for (int i = 0; i < size; ++i) if (!std::isnan(v[i])) rows[i].values[spec.name] = v[i];
        }

    // --- Multi-line indicators ---
    } else if (spec.type == "MACD") {
        if (!closes.empty()) {
            std::vector<double> line(closes.size()), signal(closes.size()), hist(closes.size());
            int beg = 0, nb = 0;
            TA_MACD(0, size - 1, closes.data(), spec.period, spec.period2, spec.signal,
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
