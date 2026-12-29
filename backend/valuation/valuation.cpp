#include "market.hpp"
#include "market/quotes.hpp"
#include "market/records.hpp"
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace cs {
namespace {
using std::string;

// 金额统一按分累计，缺失值与已确认的零金额分开表示。
using Money = std::int64_t;
using Amount = std::optional<Money>;
using Num = std::optional<long double>;
std::string str(const json& j, const char* k) {
    auto i = j.find(k);
    return i != j.end() && i->is_string() ? i->get<std::string>() : "";
}
Num num(const json& j, const char* k) {
    auto i = j.find(k);
    if (i == j.end() || !i->is_number()) return {};
    auto n = i->get<long double>();
    if (!std::isfinite(n) || std::abs(n) > 1e16L) throw std::invalid_argument("数值越界");
    return n;
}
Money fen(long double n) {
    if (!std::isfinite(n) || std::abs(n) > 1e16L) throw std::invalid_argument("金额越界");
    return std::llround(n * 100);
}
Amount money(const json& j, const char* key) {
    auto x = num(j, key);
    if (!x) return {};
    return fen(*x);
}

void cite(json& refs, const json& record, std::string label) {
    auto pub = str(record, "pub"), source = str(record, "source");
    if (!pub.empty()) label += " · 公开 " + pub;
    refs.push_back(label);
    if (!source.empty()) refs.push_back(source);
    if (!str(record, "pub_evidence").empty()) refs.push_back(str(record, "pub_evidence"));
}

// A 股视角下，估值市值按总股本折算，股息率分母只计 A 股市值。
struct Capitalization {
    QuoteStatus status;
    Num price;
    Amount market, dividend_market;
    bool has_h = false;
    string error;
    json sources = json::array();
};

const char* price_error(QuoteStatus status) {
    if (status == QuoteStatus::suspended) return "停牌无当日价格";
    if (status == QuoteStatus::untraded) return "无成交无当日价格";
    return "缺少当日收盘价";
}

// 公司整体视角只接受沪市收盘时点可知的 H 股价格和汇率，分股类取整到分。
void add_h_shares(Capitalization& cap, const json& quote, const string& day, long double a, long double h) {
    const auto hp = num(quote, "h_price"), fx = num(quote, "fx");
    const auto time = str(quote, "h_time");
    const bool sync = time.substr(0, 10) == day && time.size() >= 16 && visible(time, day) &&
                      (time.substr(11, 5) == "15:00" || quote.value("h_session_closed", false));
    if (!sync || !hp || *hp <= 0) {
        cap.error = "缺少沪市收盘时点 H 股报价";
        return;
    }
    const auto fx_time = str(quote, "fx_time");
    if (!fx || *fx <= 0 || (!fx_time.empty() && !visible(fx_time, day))) {
        cap.error = "缺少可核实的汇率";
        return;
    }
    cap.market = cap.dividend_market = fen(a * cap.price.value()) + fen(h * (*hp) * (*fx));
    cap.sources.push_back(time + " H 股 " + quote.at("h_price").dump() + " 港元，汇率 " + quote.at("fx").dump());
}

Capitalization capitalization(const json& company, const string& day, bool whole) {
    const auto* quote = quote_on(company, day);
    const auto* shares = effective_shares(company, day);
    Capitalization cap;
    cap.status = quote_status(quote);
    if (cap.status == QuoteStatus::priced) cap.price = num(*quote, "close");
    const auto h = shares ? num(*shares, "h") : Num{};
    cap.has_h = h.value_or(0) > 0;
    if (!cap.price) {
        cap.error = price_error(cap.status);
        return cap;
    }
    const auto total = shares ? num(*shares, "total").value_or(0) : 0;
    if (total <= 0) {
        cap.error = "缺少有效股本";
        return cap;
    }
    auto a = num(*shares, "a");
    if (!a && !company.value("has_h", false) && !cap.has_h) a = total;
    cite(cap.sources, *quote, day + " A 股收盘价 " + quote->at("close").dump() + " 元");
    if (str(*quote, "source").empty() && !str(company, "quote_source").empty())
        cap.sources.push_back(str(company, "quote_source"));
    cite(cap.sources, *shares, str(*shares, "date") + " 生效，总股本 " + shares->at("total").dump() + " 股");

    if (!whole) {
        cap.market = fen(total * (*cap.price));
        if (a && *a > 0) cap.dividend_market = fen(*a * (*cap.price));
    } else if (company.value("has_h", false) && !h) {
        cap.error = "缺少 H 股股本";
    } else if (!a || *a <= 0 || *a + h.value_or(0) != total) {
        cap.error = "各股类股数与总股本不符";
    } else if (!cap.has_h) {
        cap.market = cap.dividend_market = fen(total * (*cap.price));
    } else {
        add_h_shares(cap, *quote, day, *a, *h);
    }
    return cap;
}

// 同一收盘时点只解析一次报价、股本、财报修订及分红事件，供两种估值口径共享。
struct ClosingData {
    Capitalization capital;
    RecordIndex reports, dividends;

    ClosingData(const json& company, const string& day, bool whole)
        : capital(capitalization(company, day, whole)),
          reports(dated_records(company.at("filings"), "period", day).active),
          dividends(dividend_versions(company.at("dividends"), day)) {}
};

struct Fundamentals {
    string period;
    Amount profit, equity;
    json profit_sources = json::array(), equity_sources = json::array();
};

// 滚动利润为本期累计加上年全年减上年同期。缺少同期数据时 PB 仍可单独计算。
Fundamentals fundamentals(const RecordIndex& reports, bool annual) {
    auto current = reports.rbegin();
    if (annual)
        while (current != reports.rend() && !current->first.ends_with("-12-31")) ++current;
    if (current == reports.rend()) return {};

    Fundamentals result;
    const auto& report = *current->second;
    result.period = current->first;
    result.equity = money(report, "equity");
    result.profit = money(report, "profit");
    cite(result.equity_sources, report, result.period + " 归母普通股净资产");
    cite(result.profit_sources, report, result.period + " 年初至今归母净利润");
    if (result.period.ends_with("-12-31") || !result.profit) return result;

    const auto prev = previous_year(result.period), last = prev.substr(0, 4) + "-12-31";
    const auto previous = reports.contains(prev) ? money(*reports.at(prev), "profit") : Amount{};
    const auto full_year = reports.contains(last) ? money(*reports.at(last), "profit") : Amount{};
    if (previous && full_year) {
        *result.profit += *full_year - *previous;
        cite(result.profit_sources, *reports.at(last), last + " 加上年全年归母净利润");
        cite(result.profit_sources, *reports.at(prev), prev + " 减上年同期归母净利润");
    } else
        result.profit.reset();
    return result;
}

struct Distributions {
    Amount cash;
    long double per_share = 0;
    string cash_error, dps_error;
    json sources = json::array();
};

// 优先采用直接披露的总额。只有参与分配的股数可用于从每股金额反推总额。
Amount a_share_cash(const json& d) {
    if (auto cash = money(d, "cash_a")) return cash;
    if (auto ten = num(d, "per_ten")) {
        if (auto base = num(d, "base_a")) return fen(*ten * (*base) / 10);
    }
    if (auto dps = num(d, "dps_a")) {
        if (auto base = num(d, "base_a")) return fen(*dps * (*base));
    }
    return {};
}

void sum_cash(Distributions& result, const RecordIndex& events, bool include_h, const json& company,
              const json* review) {
    Money sum = 0;
    for (const auto& [id, ptr] : events) {
        const auto& d = *ptr;
        const auto pay = a_share_cash(d);
        const auto extra = include_h ? money(d, "cash_h_cny") : Amount(0);
        if (!pay || !extra || *pay < 0 || *extra < 0) {
            result.cash_error = "分红金额缺失";
            return;
        }
        if (*pay > INT64_MAX - sum || *extra > INT64_MAX - sum - *pay) throw std::invalid_argument("分红金额越界");
        sum += *pay + *extra;
        cite(result.sources, d, str(d, "ex") + " 除息 · " + id);
        if (!str(d, "base_source").empty()) result.sources.push_back(str(d, "base_source"));
    }
    result.cash = sum;
    if (review)
        cite(result.sources, *review, "已核对分红区间 " + str(*review, "since") + " 至 " + str(*review, "until"));
    else
        result.sources.push_back("已核对分红区间 " + str(company, "dividend_since") + " 至 " +
                                 str(company, "dividend_until"));
}

// 每股派息独立核验，分母始终为未复权 A 股收盘价。未找到实施记录不推断为零。
void sum_per_share(Distributions& result, const RecordIndex& events) {
    if (events.empty()) result.dps_error = "未查到实施派息，未确认为零";
    for (const auto& [_, record] : events) {
        const auto ten = num(*record, "per_ten");
        const auto amount = ten ? Num{*ten / 10} : num(*record, "dps_a");
        if (!amount || *amount <= 0) {
            result.dps_error = "缺少有效的税前每股派息金额";
            return;
        }
        result.per_share += *amount;
    }
}

Distributions distributions(const json& c, const string& day, const ClosingData& data, const string& period,
                            bool annual, bool whole) {
    Distributions result;
    const auto& cap = data.capital;
    if (!cap.price) result.dps_error = price_error(cap.status);
    if (annual && period.empty()) {
        result.cash_error = "缺少年报";
        if (result.dps_error.empty()) result.dps_error = "缺少年报";
        return result;
    }

    const auto start = annual ? period.substr(0, 4) + "-01-01" : previous_year(day);
    const auto* review = dividend_review(c, day, start, data.dividends);
    if (!review) {
        auto covered = [&](const char* since, const char* until) {
            const auto begin = str(c, since);
            return !begin.empty() && begin <= start && str(c, until) >= day;
        };
        if (!covered("dividend_since", "dividend_until")) result.cash_error = "分红记录覆盖不足";
        if (c.contains("dividend_reviews"))
            for (const auto& r : c.at("dividend_reviews")) {
                if (r.at("since") <= start && r.at("until") >= day && visible(r.at("pub"), day))
                    result.cash_error = "分红记录已变更，需重新核对";
            }
        if (result.dps_error.empty() && !covered("dps_since", "dps_until"))
            result.dps_error = "每股派息记录覆盖不足";
    }
    if (!result.cash_error.empty() && !result.dps_error.empty()) return result;

    // 年报按利润归属年统计，滚动口径按除息日落在 (上年同日, 当日] 内统计。
    const int year = annual ? std::stoi(period.substr(0, 4)) : 0;
    RecordIndex events;
    for (const auto& [id, d] : data.dividends) {
        const auto ex = str(*d, "ex");
        if (ex.empty() || ex > day) continue;
        if (annual ? d->value("year", 0) == year : ex > start) events.emplace(id, d);
    }
    if (result.cash_error.empty()) sum_cash(result, events, whole && cap.has_h, c, review);
    if (result.dps_error.empty()) sum_per_share(result, events);
    return result;
}

// 指标值、缺失原因和证据由同一处生成，保证筛选列表与单项复算的语义一致。
struct MetricWriter {
    json& row;
    const Capitalization& capital;
    string id_prefix;

    void add(const string& key, Amount n, Amount d, const string& formula, string why, json refs) const {
        std::string status = "valid";
        if (!capital.error.empty()) why = capital.error;
        if (!why.empty() || !n || !d) {
            status = "missing";
            if (why.empty()) why = "数据缺失";
        } else if (*d <= 0) {
            if (key == "pe") {
                why = *d < 0 ? "亏损" : "利润为零";
                status = *d < 0 ? "loss" : "zero_profit";
            } else if (key == "pb") {
                why = "净资产非正";
                status = "nonpositive_equity";
            } else {
                why = "无有效市值";
                status = "missing";
            }
        }
        row[key] = status == "valid" ? json(double(*n) / double(*d) * (key == "yield" ? 100 : 1)) : json(nullptr);
        row["reason"][key] = why;
        row["status"][key] = status;
        for (const auto& r : capital.sources) refs.push_back(r);
        const auto id = id_prefix + key;
        row["metric_ids"][key] = id;
        row["evidence"][key] = {{"formula", formula},
                                {"numerator", n ? json(*n / 100.0) : json(nullptr)},
                                {"denominator", d ? json(*d / 100.0) : json(nullptr)},
                                {"sources", std::move(refs)},
                                {"reason", why},
                                {"unit", key == "yield" ? "%" : "倍"},
                                {"formula_version", "v0.1"},
                                {"id", id},
                                {"value", row[key]}};
    }
};

json calculate(const json& company, const string& day, const ClosingData& data, bool annual, bool whole) {
    const auto& cap = data.capital;
    auto report = fundamentals(data.reports, annual);
    auto dividends = distributions(company, day, data, report.period, annual, whole);
    json row = {{"code", company.at("code")},
                {"name", company.at("name")},
                {"industry", str(company, "industry")},
                {"date", day},
                {"period", report.period},
                {"close", cap.price ? json(*cap.price) : json(nullptr)},
                {"quote_status", quote_status_name(cap.status)}};

    const bool dps_valid = dividends.dps_error.empty();
    row["dps_reason"] = dividends.dps_error;
    row["dps_total"] = dps_valid ? json(dividends.per_share) : json(nullptr);
    row["dps_yield"] = dps_valid ? json(100 * dividends.per_share / cap.price.value()) : json(nullptr);
    row["status"]["dps_yield"] = dps_valid ? "valid" : "missing";

    const auto prefix = str(company, "code") + "_" + day + "_" + (annual ? "annual" : "rolling") + "_" +
                        (whole ? "whole" : "a") + "_";
    const MetricWriter metrics{row, cap, prefix};
    metrics.add("pe", cap.market, report.profit, annual ? "市值 ÷ 年报归母净利润" : "市值 ÷ 最近四季归母净利润",
                !report.profit ? (annual ? "缺少归母净利润" : "连续四季利润不足") : "",
                std::move(report.profit_sources));
    metrics.add("pb", cap.market, report.equity, "市值 ÷ 归母普通股净资产",
                !report.equity ? "缺少归母普通股净资产" : "", std::move(report.equity_sources));
    metrics.add("yield", dividends.cash, cap.dividend_market,
                whole ? "各股类已实施税前分红 ÷ 公司市值 × 100%" : "A 股已实施税前分红 ÷ A 股市值 × 100%",
                dividends.cash_error.empty() && !cap.dividend_market ? "缺少 A 股股数" : dividends.cash_error,
                std::move(dividends.sources));
    return row;
}
} // namespace

json valuation(const json& company, const std::string& day, bool annual, bool whole) {
    const ClosingData data(company, day, whole);
    return calculate(company, day, data, annual, whole);
}

ValuationPair valuations_on(const json& company, const std::string& day, bool whole) {
    const ClosingData data(company, day, whole);
    return {calculate(company, day, data, false, whole), calculate(company, day, data, true, whole)};
}
} // namespace cs
