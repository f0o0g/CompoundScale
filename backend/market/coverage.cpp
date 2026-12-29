#include "market/detail.hpp"
#include "market/quotes.hpp"
#include "market/records.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>

namespace cs {
namespace {
using market_detail::text;
using std::string;

// 各类披露按业务标识计数，修订次数另列，缺少分红总额的事件进入待核清单。
void disclosures(json& row, const json& company, const string& end) {
    for (const auto table : {"filings", "shares"}) {
        const bool filings = std::string_view(table) == "filings";
        const auto records = dated_records(company.at(table), filings ? "period" : "date", end);
        row[filings ? "filing_revisions" : "share_revisions"] = records.revisions;
        row[table] = records.active.size();
        row[filings ? "first_filing" : "first_share"] = records.active.empty() ? "" : records.active.begin()->first;
    }
    const auto latest = dividend_versions(company.at("dividends"), end);
    size_t count = 0;
    auto& tasks = row["pending_dividends"] = json::array();
    for (const auto& [id, r] : latest) {
        if (r->at("ex") > end) continue;
        ++count;
        auto positive = [&](const char* k) { return r->contains(k) && r->at(k).is_number() && r->at(k) > 0; };
        if (!positive("cash_a") && !(positive("base_a") && (positive("per_ten") || positive("dps_a")))) {
            tasks.push_back({{"id", id},
                             {"ex", r->at("ex")},
                             {"year", r->at("year")},
                             {"pub", r->at("pub")},
                             {"source", text(*r, "source")},
                             {"reason", positive("base_a") ? "缺税前派息金额" : "缺总额及参与分配股数"}});
        }
    }
    row["dividends"] = count;
    row["unverified"] = tasks.size();
    auto v = valuation(company, end, false, false);
    row["strict_reason"] = v.at("reason").at("yield");
    row["strict_yield"] = v.at("yield");
}

// 并行遍历有序日历和实际报价，只把在市且已核实的交易日计入缺口。
// 连续缺口合并为区间，方便按区间发起补采。
void quote_coverage(json& row, const Market& market, const json& c, const std::set<string>& calendar,
                    const string& start, const string& end) {
    const auto& quotes = c.at("quotes");
    auto qi = std::lower_bound(quotes.begin(), quotes.end(), start,
                               [](const json& q, const string& d) { return q.at("date") < d; });
    string first, last, origin = text(c, "quote_source");
    size_t expected = 0, unknown = 0;
    QuoteCounts counts;
    auto gaps = json::array();
    bool gap = false;
    auto dayIt = calendar.begin();
    while (dayIt != calendar.end() || (qi != quotes.end() && qi->at("date") <= end)) {
        const bool quote = qi != quotes.end() && (dayIt == calendar.end() || qi->at("date") <= *dayIt);
        const auto day = quote ? qi->at("date").get<string>() : *dayIt;
        const bool known = dayIt != calendar.end() && *dayIt == day;
        if (known) ++dayIt;
        const json* q = quote ? &*qi++ : nullptr;
        if (!market.member(c, day)) {
            gap = false;
            continue;
        }
        if (known) ++expected;
        const auto status = quote_status(q);
        // 名录外和日历外的缺价不算缺口，日历外的实际成交仍保留在统计中。
        if (known || status != QuoteStatus::missing) counts.add(status);
        if (status == QuoteStatus::priced) {
            if (first.empty()) first = day;
            last = day;
            if (origin.empty()) origin = text(*q, "source");
            if (!known) ++unknown;
        } else if (known && status == QuoteStatus::missing) {
            if (!gap) gaps.push_back({{"start", day}, {"end", day}, {"count", 0}});
            auto& g = gaps.back();
            g["end"] = day;
            g["count"] = g.at("count").get<size_t>() + 1;
            gap = true;
            continue;
        }
        gap = false;
    }
    row.update(counts.report());
    row.update({{"first", first},
                {"last", last},
                {"expected", expected},
                {"outside_calendar", unknown},
                {"source", origin.empty() ? text(market.data, "source") : origin}});
    row["gaps"] = std::move(gaps);
}
} // namespace

json Market::coverage(string start, string end) const {
    if (end.empty()) end = dates.back();
    if (!valid_date(end) || end > dates.back() || end < "1990-01-01")
        throw std::invalid_argument("截止日须有效且不晚于最新收盘日");
    if (start.empty()) start = std::max(previous_year(end), string("1990-01-01"));
    if (!valid_date(start) || start < "1990-01-01" || start > end) throw std::invalid_argument("历史核对区间无效");
    std::set<string> calendar;
    string source;
    if (data.contains("calendar")) {
        const auto& cal = data.at("calendar");
        source = cal.at("source").get<string>();
        for (const auto& day : cal.at("dates"))
            if (day >= start && day <= end) calendar.insert(day.get<string>());
    }
    size_t roster_days = 0;
    auto roster_gaps = json::array();
    for (const auto& day : calendar) {
        if (data.contains("rosters") && data.at("rosters").contains(day)) continue;
        if (!data.contains("rosters") && day == dates.back() && data.value("universe", "") == "sse_a") continue;
        roster_gaps.push_back(day);
    }
    if (data.contains("rosters")) {
        for (const auto& [day, _] : data.at("rosters").items())
            if (day >= start && day <= end) ++roster_days;
    } else if (data.value("universe", "") == "sse_a" && end == dates.back()) {
        roster_days = 1; // 旧批次只保存了最新交易日的完整名录。
    }
    json rows = json::array();
    for (const auto& c : data.at("securities")) {
        auto delisted = text(c, "delisted"), absent = text(c, "absence_observed");
        if (delisted == absent) delisted.clear();
        if (c.at("listed") > end || (!delisted.empty() && delisted <= start) ||
            (!absent.empty() && absent <= start))
            continue;
        json row = {{"code", c.at("code")},
                    {"name", c.at("name")},
                    {"listed", c.at("listed")},
                    {"delisted", delisted},
                    {"absence_observed", absent},
                    {"dps_since", text(c, "dps_since")},
                    {"dps_until", text(c, "dps_until")},
                    {"fail_reason", text(c, "history_error")}};
        quote_coverage(row, *this, c, calendar, start, end);
        disclosures(row, c, end);
        rows.push_back(std::move(row));
    }
    json report = {{"release_id", version},
                   {"start", start},
                   {"end", end},
                   {"as_of", dates.back()},
                   {"calendar_source", source},
                   {"days", calendar.size()},
                   {"roster_days", roster_days}};
    report["roster_gaps"] = std::move(roster_gaps);
    report["rows"] = std::move(rows);
    return report;
}
} // namespace cs
