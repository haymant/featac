#include "backtest/performance.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <numeric>
#include <sstream>

namespace featac {

static double mean(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    return std::accumulate(v.begin(), v.end(), 0.0) / v.size();
}

static double stddev(const std::vector<double>& v, double m) {
    if (v.size() < 2) return 0.0;
    double sq = 0.0;
    for (double x : v) sq += (x - m) * (x - m);
    return std::sqrt(sq / (v.size() - 1));
}

static double covariance(const std::vector<double>& a, const std::vector<double>& b,
                         double ma, double mb) {
    if (a.size() != b.size() || a.empty()) return 0.0;
    double cov = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        cov += (a[i] - ma) * (b[i] - mb);
    return cov / a.size();
}

static double correlation(const std::vector<double>& a, const std::vector<double>& b,
                          double ma, double mb, double sa, double sb) {
    if (sa == 0.0 || sb == 0.0) return 0.0;
    double cov = covariance(a, b, ma, mb);
    return cov / (sa * sb);
}

static int days_between(const std::string& from, const std::string& to) {
    // Approximate: count trading days (252 per year) from difference
    // For simplicity, use 252 * years
    return 252; // placeholder - refined below
}

PerformanceSummary Performance::compute(const Portfolio& portfolio) const {
    PerformanceSummary ps;
    const auto& navs = portfolio.daily_navs();
    if (navs.empty()) return ps;

    double start_nav = navs.front().nav;
    double end_nav   = navs.back().nav;
    double start_bm  = navs.front().benchmark_nav;
    double end_bm    = navs.back().benchmark_nav;

    // Core returns
    ps.total_return_pct = (start_nav > 0.0) ? ((end_nav - start_nav) / start_nav) * 100.0 : 0.0;
    ps.benchmark_return_pct = (start_bm > 0.0) ? ((end_bm - start_bm) / start_bm) * 100.0 : 0.0;
    ps.excess_return_pct = ps.total_return_pct - ps.benchmark_return_pct;

    // Daily returns and benchmark returns
    std::vector<double> daily_ret;
    std::vector<double> bench_ret;
    for (size_t i = 1; i < navs.size(); ++i) {
        daily_ret.push_back(navs[i].daily_return);
        double br = (navs[i].benchmark_nav > 0.0 && navs[i-1].benchmark_nav > 0.0)
            ? (navs[i].benchmark_nav - navs[i-1].benchmark_nav) / navs[i-1].benchmark_nav
            : 0.0;
        bench_ret.push_back(br);
    }

    // Number of calendar days (approx)
    size_t num_days = navs.size();
    double years = num_days / 252.0;

    // CAGR
    if (years > 0.0 && start_nav > 0.0) {
        ps.cagr_pct = (std::pow(end_nav / start_nav, 1.0 / years) - 1.0) * 100.0;
    }

    // Volatility, Sharpe, Sortino
    double m = mean(daily_ret);
    double sd = stddev(daily_ret, m);
    ps.volatility_ann = sd * std::sqrt(252.0) * 100.0;

    if (sd > 0.0) {
        ps.sharpe_ratio = (m / sd) * std::sqrt(252.0);
    }

    // Sortino: only negative returns
    std::vector<double> neg_ret;
    for (double r : daily_ret) if (r < 0) neg_ret.push_back(r);
    double neg_sd = stddev(neg_ret, mean(neg_ret));
    if (neg_sd > 0.0) {
        ps.sortino_ratio = (m / neg_sd) * std::sqrt(252.0);
    }

    // Max drawdown
    double peak = navs.front().nav;
    double max_dd = 0.0;
    for (const auto& dn : navs) {
        if (dn.nav > peak) peak = dn.nav;
        double dd = (peak > 0.0) ? (dn.nav - peak) / peak : 0.0;
        if (dd < max_dd) max_dd = dd;
    }
    ps.max_drawdown_pct = max_dd * 100.0;

    // Calmar
    if (ps.max_drawdown_pct != 0.0) {
        ps.calmar_ratio = std::abs(ps.cagr_pct / ps.max_drawdown_pct);
    }

    // Trade stats
    const auto& trades = portfolio.trades();
    ps.total_trades = static_cast<int>(trades.size());
    double gross_profit = 0.0, gross_loss = 0.0;
    double total_win_pct = 0.0, total_loss_pct = 0.0;
    double total_holding = 0.0;
    int holding_count = 0;

    for (const auto& tr : trades) {
        if (tr.action == "SELL") {
            double pnl_pct = (tr.value > 0.0) ? (tr.pnl / tr.value) * 100.0 : 0.0;
            if (tr.pnl > 0) {
                ++ps.winning_trades;
                gross_profit += tr.pnl;
                total_win_pct += pnl_pct;
            } else if (tr.pnl < 0) {
                ++ps.losing_trades;
                gross_loss += std::abs(tr.pnl);
                total_loss_pct += std::abs(pnl_pct);
            }
        }
    }

    int closed_trades = ps.winning_trades + ps.losing_trades;
    ps.win_rate_pct = (closed_trades > 0)
        ? (static_cast<double>(ps.winning_trades) / closed_trades) * 100.0
        : 0.0;

    ps.profit_factor = (gross_loss > 0.0) ? (gross_profit / gross_loss) : 0.0;
    ps.avg_win_pct = (ps.winning_trades > 0) ? total_win_pct / ps.winning_trades : 0.0;
    ps.avg_loss_pct = (ps.losing_trades > 0) ? total_loss_pct / ps.losing_trades : 0.0;

    // Risk metrics from daily returns
    if (!daily_ret.empty()) {
        auto sorted_ret = daily_ret;
        std::sort(sorted_ret.begin(), sorted_ret.end());
        size_t idx95 = static_cast<size_t>(sorted_ret.size() * 0.05);
        ps.var_95_pct = sorted_ret[idx95] * 100.0;
        double cvar_sum = 0.0;
        int cvar_count = 0;
        for (size_t i = 0; i <= idx95 && i < sorted_ret.size(); ++i) {
            cvar_sum += sorted_ret[i];
            ++cvar_count;
        }
        ps.cvar_95_pct = (cvar_count > 0) ? (cvar_sum / cvar_count) * 100.0 : 0.0;

        // Hit rate
        int pos_days = 0;
        for (double r : daily_ret) if (r > 0) ++pos_days;
        ps.hit_rate_pct = (static_cast<double>(pos_days) / daily_ret.size()) * 100.0;

        // Best/worst day
        ps.best_day_pct = (*std::max_element(daily_ret.begin(), daily_ret.end())) * 100.0;
        ps.worst_day_pct = (*std::min_element(daily_ret.begin(), daily_ret.end())) * 100.0;
    }

    // Recovery factor
    if (ps.max_drawdown_pct != 0.0) {
        ps.recovery_factor = std::abs(ps.total_return_pct / ps.max_drawdown_pct);
    }

    // Ulcer index
    if (!navs.empty()) {
        double peak2 = navs.front().nav;
        double sq_sum = 0.0;
        for (const auto& dn : navs) {
            if (dn.nav > peak2) peak2 = dn.nav;
            double dd_pct = (peak2 > 0.0) ? (dn.nav - peak2) / peak2 : 0.0;
            sq_sum += dd_pct * dd_pct;
        }
        ps.ulcer_index = std::sqrt(sq_sum / navs.size()) * 100.0;
    }

    // Benchmark-relative metrics
    if (daily_ret.size() == bench_ret.size() && !daily_ret.empty()) {
        double mb = mean(bench_ret);
        double sb = stddev(bench_ret, mb);
        ps.beta = (sb > 0.0) ? covariance(daily_ret, bench_ret, m, mb) / (sb * sb) : 0.0;
        ps.correlation = correlation(daily_ret, bench_ret, m, mb, sd, sb);

        // Alpha (annualized)
        double rf = 0.0; // assume 0% risk-free
        ps.alpha = ((m - rf) - ps.beta * (mb - rf)) * 252.0 * 100.0;

        // Tracking error
        std::vector<double> excess;
        for (size_t i = 0; i < daily_ret.size(); ++i)
            excess.push_back(daily_ret[i] - bench_ret[i]);
        double te_sd = stddev(excess, mean(excess));
        ps.tracking_error = te_sd * std::sqrt(252.0) * 100.0;

        // Information ratio
        if (te_sd > 0.0) {
            ps.information_ratio = (mean(excess) / te_sd) * std::sqrt(252.0);
        }
    }

    return ps;
}

std::string Performance::to_table(const PerformanceSummary& ps,
                                  const std::string& benchmark_name) const {
    std::ostringstream out;
    out << "| Metric | Portfolio | Benchmark (" << benchmark_name << ") |\n";
    out << "|--------|-----------|" << std::string(benchmark_name.size() + 4, '-') << "|\n";

    auto row = [&](const std::string& name, const std::string& port_val, const std::string& bm_val) {
        out << "| " << name << " | " << port_val << " | " << bm_val << " |\n";
    };

    auto pct = [](double v) {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(2) << (v >= 0 ? "+" : "") << v << "%";
        return ss.str();
    };

    auto num = [](double v, int prec) {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(prec) << v;
        return ss.str();
    };

    row("Total Return", pct(ps.total_return_pct), pct(ps.benchmark_return_pct));
    row("Excess Return", pct(ps.excess_return_pct), "—");
    row("CAGR", pct(ps.cagr_pct), "—");
    row("Volatility (ann.)", pct(ps.volatility_ann), "—");
    row("Sharpe Ratio", num(ps.sharpe_ratio, 2), "—");
    row("Sortino Ratio", num(ps.sortino_ratio, 2), "—");
    row("Max Drawdown", pct(ps.max_drawdown_pct), "—");
    row("Calmar Ratio", num(ps.calmar_ratio, 2), "—");
    row("Win Rate", pct(ps.win_rate_pct), "—");
    row("Profit Factor", num(ps.profit_factor, 2), "—");
    row("Total Trades", std::to_string(ps.total_trades), "—");
    row("Avg Win %", pct(ps.avg_win_pct), "—");
    row("Avg Loss %", pct(ps.avg_loss_pct), "—");
    row("Hit Rate (daily)", pct(ps.hit_rate_pct), "—");
    row("Best Day", pct(ps.best_day_pct), "—");
    row("Worst Day", pct(ps.worst_day_pct), "—");
    row("VaR (95%)", pct(ps.var_95_pct), "—");
    row("CVaR (95%)", pct(ps.cvar_95_pct), "—");
    row("Recovery Factor", num(ps.recovery_factor, 2), "—");
    row("Ulcer Index", pct(ps.ulcer_index), "—");
    row("Alpha (ann.)", pct(ps.alpha), "—");
    row("Beta", num(ps.beta, 3), "—");
    row("Correlation", num(ps.correlation, 3), "—");
    row("Tracking Error (ann.)", pct(ps.tracking_error), "—");
    row("Information Ratio", num(ps.information_ratio, 2), "—");

    return out.str();
}

std::string Performance::to_json(const PerformanceSummary& ps,
                                 const std::string& benchmark_name) const {
    std::ostringstream out;
    out << "{\n";
    auto f = [&](const std::string& k, double v, bool last = false) {
        out << "  \"" << k << "\": " << std::fixed << std::setprecision(4) << v;
        if (!last) out << ",";
        out << "\n";
    };
    auto fi = [&](const std::string& k, int v, bool last = false) {
        out << "  \"" << k << "\": " << v;
        if (!last) out << ",";
        out << "\n";
    };
    out << "  \"benchmark\": \"" << benchmark_name << "\",\n";
    f("total_return_pct", ps.total_return_pct);
    f("benchmark_return_pct", ps.benchmark_return_pct);
    f("excess_return_pct", ps.excess_return_pct);
    f("cagr_pct", ps.cagr_pct);
    f("volatility_ann", ps.volatility_ann);
    f("sharpe_ratio", ps.sharpe_ratio);
    f("sortino_ratio", ps.sortino_ratio);
    f("max_drawdown_pct", ps.max_drawdown_pct);
    f("calmar_ratio", ps.calmar_ratio);
    f("win_rate_pct", ps.win_rate_pct);
    f("profit_factor", ps.profit_factor);
    f("avg_win_pct", ps.avg_win_pct);
    f("avg_loss_pct", ps.avg_loss_pct);
    fi("total_trades", ps.total_trades);
    fi("winning_trades", ps.winning_trades);
    fi("losing_trades", ps.losing_trades);
    f("hit_rate_pct", ps.hit_rate_pct);
    f("best_day_pct", ps.best_day_pct);
    f("worst_day_pct", ps.worst_day_pct);
    f("var_95_pct", ps.var_95_pct);
    f("cvar_95_pct", ps.cvar_95_pct);
    f("recovery_factor", ps.recovery_factor);
    f("ulcer_index", ps.ulcer_index);
    f("alpha", ps.alpha);
    f("beta", ps.beta);
    f("correlation", ps.correlation);
    f("tracking_error", ps.tracking_error);
    f("information_ratio", ps.information_ratio, true);
    out << "}\n";
    return out.str();
}

} // namespace featac
