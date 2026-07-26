#include "backtest/portfolio.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numeric>

namespace featac {

namespace {
constexpr double kEpsilon = 1e-6;  // tolerance for floating-point cash comparisons
}  // namespace

Portfolio::Portfolio(double init_cash)
    : init_cash_(init_cash)
    , cash_(init_cash)
    , prev_nav_(init_cash)
{
}

void Portfolio::execute(const std::vector<Signal>& signals,
                        const std::unordered_map<std::string, double>& prices,
                        double commission_pct,
                        double slippage_pct)
{
    // Pass 1: Execute all SELL signals first to free up cash for buys.
    for (const auto& sig : signals) {
        if (sig.action != Signal::SELL) continue;
        auto price_it = prices.find(sig.symbol);
        if (price_it == prices.end()) continue;
        double price = price_it->second;
        if (price <= 0.0) continue;

        auto pos_it = positions_.find(sig.symbol);
        if (pos_it == positions_.end() || pos_it->second.shares == 0) continue;

        auto& pos = pos_it->second;
        int sell_shares = (sig.quantity > 0 && sig.quantity < pos.shares)
                          ? sig.quantity : pos.shares;

        double exec_price = price * (1.0 - slippage_pct);
        double proceeds = sell_shares * exec_price;
        double commission = proceeds * commission_pct;
        double net_proceeds = proceeds - commission;

        cash_ += net_proceeds;

        double cost_basis = pos.avg_cost * sell_shares;
        double pnl = proceeds - cost_basis;

        pos.shares -= sell_shares;
        if (pos.shares <= 0) {
            positions_.erase(pos_it);
        }

        TradeRecord tr;
        tr.date = "";
        tr.symbol = sig.symbol;
        tr.action = "SELL";
        tr.price = price;
        tr.shares = sell_shares;
        tr.value = proceeds;
        tr.commission = commission;
        tr.slippage = proceeds * slippage_pct;
        tr.pnl = pnl;
        trades_.push_back(tr);
    }

    // Pass 2: Count BUY signals and allocate cash equally.
    int buy_count = 0;
    for (const auto& sig : signals) {
        if (sig.action == Signal::BUY) ++buy_count;
    }
    double cash_per_buy = (buy_count > 0) ? (cash_ / buy_count) : 0.0;

    for (const auto& sig : signals) {
        if (sig.action != Signal::BUY) continue;
        auto price_it = prices.find(sig.symbol);
        if (price_it == prices.end()) continue;
        double price = price_it->second;
        if (price <= 0.0) continue;

        double alloc = (sig.quantity > 0)
            ? sig.quantity * price
            : cash_per_buy;
        double exec_price = price * (1.0 + slippage_pct);
        double commission = alloc * commission_pct;
        double total_cost = alloc + commission;

        if (total_cost > cash_ + kEpsilon) {
            alloc = cash_ * (alloc / total_cost);
            total_cost = alloc + alloc * commission_pct;
            if (total_cost > cash_ + kEpsilon) continue;
        }

        int shares = static_cast<int>(alloc / exec_price);
        if (shares <= 0) continue;
        double actual_cost = shares * exec_price;
        double actual_commission = actual_cost * commission_pct;
        double total = actual_cost + actual_commission;

        if (total > cash_ + kEpsilon) continue;

        cash_ -= total;

        auto& pos = positions_[sig.symbol];
        if (pos.shares == 0) {
            pos = {sig.symbol, shares, price, prev_nav_};
        } else {
            double prev_total = pos.avg_cost * pos.shares;
            pos.avg_cost = (prev_total + price * shares) / (pos.shares + shares);
            pos.shares += shares;
        }

        TradeRecord tr;
        tr.date = "";
        tr.symbol = sig.symbol;
        tr.action = "BUY";
        tr.price = price;
        tr.shares = shares;
        tr.value = actual_cost;
        tr.commission = actual_commission;
        tr.slippage = actual_cost * slippage_pct;
        trades_.push_back(tr);
    }
}

void Portfolio::mark_to_market(const std::unordered_map<std::string, double>& prices,
                               const std::string& date,
                               double benchmark_nav)
{
    double mv = 0.0;
    int pos_count = 0;
    for (auto& [symbol, pos] : positions_) {
        auto it = prices.find(symbol);
        if (it != prices.end() && it->second > 0.0) {
            mv += pos.shares * it->second;
            ++pos_count;
        }
    }
    market_value_ = mv;

    double cur_nav = cash_ + market_value_;
    double daily_ret = (prev_nav_ > 0.0) ? (cur_nav - prev_nav_) / prev_nav_ : 0.0;
    prev_nav_ = cur_nav;

    // Update dates on trades from this day
    for (auto& tr : trades_) {
        if (tr.date.empty()) tr.date = date;
    }

    DailyNav dn;
    dn.date = date;
    dn.cash = cash_;
    dn.market_value = market_value_;
    dn.nav = cur_nav;
    dn.daily_return = daily_ret;
    dn.benchmark_nav = benchmark_nav;
    dn.position_count = pos_count;
    daily_navs_.push_back(dn);
}

double Portfolio::total_return_pct() const {
    double total_in = init_cash_;
    return (total_in > 0.0) ? ((nav() - total_in) / total_in) * 100.0 : 0.0;
}

void Portfolio::clear() {
    cash_ = init_cash_;
    market_value_ = 0.0;
    prev_nav_ = init_cash_;
    positions_.clear();
    trades_.clear();
    daily_navs_.clear();
}

} // namespace featac
