#include "market/detail.hpp"
#include "market/records.hpp"
#include <algorithm>
#include <optional>
#include <regex>

namespace cs {
using namespace market_detail;

const json* Market::find_security(const std::string& code) const {
    const auto it = security_positions.find(code);
    return it == security_positions.end() ? nullptr : &data.at("securities").at(it->second);
}

bool Market::member(const json& c, const std::string& day) const {
    const auto* roster = roster_for(data, day);
    return active(c, day) && (!roster || matches(c, *roster));
}
json Market::member_dates(const std::string& code) const {
    auto available = json::array();
    const auto* company = find_security(code);
    if (!company) return available;
    for (const auto& day : dates)
        if (member(*company, day)) available.push_back(day);
    return available;
}
// 上市日期不能单独证明当时已有行情覆盖。已覆盖区间内的停牌日仍应出现在筛选中。
static bool covered(const json& c, const std::string& day, const std::string& latest, const json* roster) {
    if (!active(c, day)) return false;
    if (roster) return matches(c, *roster);
    if (day == latest) return true;
    if (c.contains("coverage_from") && c.at("coverage_from") <= day) return true;
    const auto& quotes = c.at("quotes");
    return !quotes.empty() && quotes.front().at("date") <= day;
}
bool Market::in_screen(const json& c, const std::string& day) const {
    return covered(c, day, dates.back(), roster_for(data, day));
}

namespace {
json head(const Market& m, const std::string& day) {
    require(std::binary_search(m.dates.begin(), m.dates.end(), day), "无该交易日记录");
    const auto* roster = roster_for(m.data, day);
    bool known = false;
    if (m.data.contains("calendar")) {
        const auto& dates = m.data.at("calendar").at("dates");
        known = std::binary_search(dates.begin(), dates.end(), day);
    }
    return {{"dates", m.dates},
            {"date", day},
            {"cutoff_at", day + " 15:00:00"},
            {"release_id", m.version},
            {"calendar_known", known},
            {"calendar_source", known ? text(m.data.at("calendar"), "source") : ""},
            {"roster_source", roster ? text(*roster, "source") : ""},
            {"labels_historical", day == m.dates.back()},
            {"mode", m.mode},
            {"updated_at", m.updated},
            {"source", text(m.data, "source")}};
}

// 当日快照优先于成分区间。没有任何依据时单独统计，避免将未知误判为非成分股。
std::optional<bool> index_member(const json& company, const std::string& day) {
    if (company.contains("index_days") && company.at("index_days").contains(day))
        return company.at("index_days").at(day).get<bool>();
    const auto ranges = company.find("index_ranges");
    if (ranges == company.end() || !ranges->is_array()) return std::nullopt;
    return std::any_of(ranges->begin(), ranges->end(), [&](const json& range) {
        return range.at(0) <= day && (range.at(1).is_null() || range.at(1) > day);
    });
}

// 历史序列只保存图表和分位所需的字段，所选日的完整计算结果另附。
json history_point(const std::string& day, const ValuationPair& values) {
    const auto& v = values.rolling;
    const auto& fy = values.annual;
    return {{"date", day},
            {"close", v.at("close")},
            {"quote_status", v.at("quote_status")},
            {"pe", v.at("pe")},
            {"pb", v.at("pb")},
            {"yield", v.at("yield")},
            {"dps_yield", v.at("dps_yield")},
            {"dps_total", v.at("dps_total")},
            {"annual",
             {{"pe", fy.at("pe")},
              {"pb", fy.at("pb")},
              {"yield", fy.at("yield")},
              {"close", v.at("close")},
              {"dps_yield", fy.at("dps_yield")},
              {"dps_total", fy.at("dps_total")}}}};
}

json detail_records(const RecordIndex& records, const char* stamp, const std::string& day) {
    auto rows = json::array();
    for (const auto& [_, record] : records)
        if (record->at(stamp) <= day) rows.push_back(*record);
    std::stable_sort(rows.begin(), rows.end(),
                     [stamp](const json& a, const json& b) { return a.at(stamp) > b.at(stamp); });
    return rows;
}

void attach_valuation(json& out, const char* basis, json value) {
    out["evidence"][basis] = std::move(value.at("evidence"));
    value.erase("evidence");
    out[basis] = std::move(value);
}
} // namespace

json Market::screens(const std::string& date, bool annual, bool whole, bool index) const {
    auto day = date.empty() ? dates.back() : date;
    json result = head(*this, day), rows = json::array();
    const bool full = text(data, "universe") == "sse_a";
    const auto* roster = roster_for(data, day);
    // V1.0 批次只有最新名录，历史数量不能用于确认个股身份。
    bool confirmed = full && (roster || (!data.contains("rosters") && day == dates.back()));
    json counts = json::object();
    constexpr const char* metrics[] = {"pe", "pb", "yield", "dps_yield"};
    for (auto key : metrics) counts[key] = {{"valid", 0}, {"na", 0}, {"missing", 0}};
    std::size_t unknown = 0, tracked = 0, priced = 0;
    for (auto& c : data.at("securities")) {
        if (!covered(c, day, dates.back(), roster)) continue;
        ++tracked;
        if (index) {
            const auto membership = index_member(c, day);
            if (!membership) {
                ++unknown;
                continue;
            }
            if (!*membership) continue;
        }
        auto r = valuation(c, day, annual, whole);
        if (r.at("close").is_number()) ++priced;
        for (auto key : metrics) {
            const auto& status = r.at("status").at(key);
            auto& n = counts[key][status == "valid" ? "valid" : status == "missing" ? "missing" : "na"];
            n = n.get<int>() + 1;
        }
        r.erase("evidence");
        r["finance"] = financial_summary(c, day);
        rows.push_back(std::move(r));
    }
    if (roster && tracked != roster->at("members").size()) confirmed = false;
    result["status_counts"] = std::move(counts);
    result["universe_kind"] = full ? "sse_a" : "sample";
    result["roster_date"] = roster ? day : full ? text(data, "roster_date") : "";
    result["roster_count"] = roster ? json(roster->at("members").size())
                             : full ? data.at("roster_count")
                                    : json(tracked);
    result["coverage_complete"] = confirmed && !unknown;
    result["quote_count"] = priced;
    result["rows"] = std::move(rows);
    auto caution = text(data, "warning");
    if (full && !confirmed) caution += " 该日缺少完整在市名单，仅列已覆盖证券，历史筛选可能存在幸存者偏差。";
    if (day != dates.back()) caution += " 历史简称与行业未核实，当前标签仅供导航。";
    if (unknown) caution += " 上证综指历史名单缺失，" + std::to_string(unknown) + " 家无法确认成分资格。";
    result["warning"] = caution;
    result["unknown_membership"] = unknown;
    return result;
}
json Market::history(const std::string& code, const std::string& date, bool whole) const {
    auto day = date.empty() ? dates.back() : date;
    json out = head(*this, day);
    const auto* company = find_security(code);
    require(company, "样本中没有该证券");
    const auto& c = *company;
    require(member(c, day), "所选日期不在证券上市区间或当日名录内");
    out["code"] = code;
    out["name"] = c.at("name");
    out["industry"] = text(c, "industry");
    json hist = json::array(), companyDays = json::array();
    for (auto& d : dates) {
        if (d != day && !in_screen(c, d)) continue;
        companyDays.push_back(d);
        if (d > day) continue;
        auto values = valuations_on(c, d, whole);
        hist.push_back(history_point(d, values));
        if (d == day) {
            attach_valuation(out, "rolling", std::move(values.rolling));
            attach_valuation(out, "annual", std::move(values.annual));
        }
    }
    out["dates"] = std::move(companyDays);
    out["percentiles"] = percentiles(hist, day);
    out["history"] = std::move(hist);
    out["financials"] = financial_history(c, day);
    out["filings"] = detail_records(dated_records(c.at("filings"), "period", day).active, "period", day);
    out["dividends"] = detail_records(dividend_versions(c.at("dividends"), day), "ex", day);
    return out;
}
json Market::evidence(const std::string& id) const {
    static const std::regex re(R"(([0-9]{6})_([0-9-]{10})_(annual|rolling)_(a|whole)_(pe|pb|yield))");
    std::smatch m;
    require(std::regex_match(id, m, re), "结果编号无效");
    const auto* company = find_security(m[1].str());
    require(company, "无此指标");
    auto r = head(*this, m[2]);
    require(member(*company, m[2]), "所选日期不在证券上市区间或当日名录内");
    r["metric"] = valuation(*company, m[2], m[3] == "annual", m[4] == "whole").at("evidence").at(m[5].str());
    return r;
}
} // namespace cs
