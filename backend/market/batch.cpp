#include "market/detail.hpp"
#include "market/quotes.hpp"
#include <algorithm>
#include <set>

namespace cs {
using namespace market_detail;
namespace {
using std::string;
using TradingDays = std::set<string>;

// 人工核验的每条记录都必须能追溯到清单中校验通过的原件。
void validate_evidence(const json& data, const std::map<string, string>& originals) {
    if (data.contains("evidence_files")) {
        require(data.at("evidence_files").is_object(), "原件索引无效");
        for (const auto& [path, hash] : data.at("evidence_files").items())
            require(hash.is_string() && path == "evidence-" + hash.get<std::string>() + ".bin" &&
                        originals.count(path) && hash.get_ref<const std::string&>() == originals.at(path),
                    "分红或财报原件未列入校验清单");
    }
    for (const auto& company : data.at("securities")) {
        for (auto key : {"shares", "filings", "dividends", "dividend_reviews"}) {
            if (!company.contains(key)) continue;
            for (const auto& r : company.at(key)) {
                if (!r.value("verified", false) && std::string_view(key) != "dividend_reviews") continue;
                auto path = text(r, "raw_path");
                require(r.value("verified", false) && !text(r, "locator").empty() &&
                            text(r, "source").starts_with("https://") && data.contains("evidence_files") &&
                            data.at("evidence_files").contains(path) && originals.count(path) &&
                            originals.at(path) == text(r, "raw_sha256"),
                        "人工核验记录缺少可追溯原件");
            }
        }
    }
}

bool main_board(const std::string& code) {
    return code.starts_with("600") || code.starts_with("601") || code.starts_with("603") || code.starts_with("605");
}

bool valid_code(const string& code) {
    return code.size() == 6 && (main_board(code) || code.starts_with("688")) &&
           code.find_first_not_of("0123456789") == string::npos;
}

// 可查询日期为交易日历、历史名录和实际报价日期的并集。
void collect_calendar(const json& data, const string& latest, TradingDays& all) {
    if (data.contains("calendar")) {
        const auto& calendar = data.at("calendar");
        require(!text(calendar, "source").empty() && calendar.contains("dates") && calendar.at("dates").is_array(),
                "交易日历缺少日期或来源");
        std::string prev;
        for (const auto& item : calendar.at("dates")) {
            require(item.is_string(), "交易日历格式无效");
            const auto& day = item.get_ref<const std::string&>();
            require(valid_date(day) && day <= latest && day > prev, "交易日历日期无效、倒序或重复");
            all.insert(day);
            prev = day;
        }
    }
    if (data.contains("rosters")) {
        require(data.at("rosters").is_object(), "在市名单快照格式无效");
        for (const auto& [day, roster] : data.at("rosters").items()) {
            require(valid_date(day) && day <= latest && !text(roster, "source").empty() &&
                        roster.contains("members") && roster.at("members").is_object() &&
                        !roster.at("members").empty(),
                    "在市名单缺少日期、证券或来源");
            for (const auto& [code, listed] : roster.at("members").items())
                require(valid_code(code) && listed.is_string() &&
                            valid_date(listed.get_ref<const std::string&>()) && listed <= day,
                        "在市名单证券身份无效");
            all.insert(day);
        }
    }
}

void validate_listing(const json& c, const string& latest, bool full) {
    require(!text(c, "name").empty() && valid_date(text(c, "listed")), "证券缺少名称或上市日期");
    if (c.contains("delisted") && !c.at("delisted").is_null())
        require(valid_date(text(c, "delisted")) && c.at("delisted") > c.at("listed"), "退市日期无效");
    if (c.contains("absence_observed") && !c.at("absence_observed").is_null())
        require(valid_date(text(c, "absence_observed")) && c.at("absence_observed") > c.at("listed") &&
                    c.at("absence_observed") <= latest,
                "首次观察缺席日期无效");
    if (c.contains("coverage_from"))
        require(valid_date(text(c, "coverage_from")) && c.at("coverage_from") <= latest, "证券覆盖起点无效");
    if (full) require(c.at("listed") <= latest, "全市场清单含尚未上市证券");
}

void validate_prices(const json& q) {
    require(q.at("close").is_null() || (q.at("close").is_number() && q.at("close") > 0), "收盘价错误");
    for (auto k : {"open", "high", "low", "volume", "amount"}) {
        if (!q.contains(k) || q.at(k).is_null()) continue;
        const bool quantity = std::string_view(k) == "volume" || std::string_view(k) == "amount";
        require(q.at(k).is_number() && (quantity ? q.at(k) >= 0 : q.at(k) > 0), "行情价格、成交量或成交额无效");
        if (!quantity) {
            require(priced_quote(q), "无成交行情不能补入开高低价");
            if (q.contains("high") && q.at("high").is_number())
                require(q.at("high") >= q.at(k) && q.at("high") >= q.at("close"), "最高价低于成交价");
            if (q.contains("low") && q.at("low").is_number())
                require(q.at("low") <= q.at(k) && q.at("low") <= q.at("close"), "最低价高于成交价");
        }
    }

    for (auto key : {"h_time", "fx_time"})
        if (!text(q, key).empty()) require(published(text(q, key)), "报价时点格式错误");
}

// 排序后再校验重复日期。查询和版本计算都使用同一份有序行情。
void normalize_quotes(json& c, const string& latest, bool full, TradingDays& all) {
    auto& quotes = c.at("quotes");
    const auto chronological = [](const json& a, const json& b) { return a.at("date") < b.at("date"); };
    if (!std::is_sorted(quotes.begin(), quotes.end(), chronological))
        std::sort(quotes.begin(), quotes.end(), chronological);
    std::string prev;
    for (auto& q : quotes) {
        auto d = text(q, "date");
        require(valid_date(d) && d <= latest && prev != d && (!full || active(c, d)), "行情重复或日期无效");
        validate_prices(q);
        all.insert(d);
        prev = d;
    }
}

void validate_revisions(const json& c) {
    for (auto key : {"shares", "dividends", "filings"}) {
        std::map<std::string, const json*> revisions;
        const std::string_view type = key;
        const auto date_field = type == "shares" ? "date" : type == "filings" ? "period" : "ex";
        for (const auto& r : c.at(key)) {
            const auto date = text(r, date_field);
            require(valid_date(date) && published(text(r, "pub")), "缺少有效披露时间或业务日期");
            if (type == "dividends") {
                require(!text(r, "id").empty() && r.at("year").is_number_integer(), "分红事件缺少编号或财年");
                if (r.contains("paid"))
                    require(valid_date(text(r, "paid")) && text(r, "paid") >= date, "派现发放日无效");
            }
            auto k = (type == "dividends" ? text(r, "id") : date) + "|" + publication_key(text(r, "pub"));
            auto& old = revisions[k];
            require(!old || *old == r, "同一记录的相同版本存在冲突");
            old = &r;
        }
    }
}

void validate_reviews(const json& c, const string& latest) {
    if (c.contains("dividend_reviews")) {
        require(c.at("dividend_reviews").is_array(), "分红核验记录格式错误");
        std::set<std::string> reviews;
        for (const auto& r : c.at("dividend_reviews")) {
            auto start = text(r, "since"), end = text(r, "until"), pub = text(r, "pub");
            require(published(pub) && valid_date(start) && valid_date(end) && start <= end && end <= latest &&
                        r.at("ids").is_array() && r.at("zero").is_boolean() &&
                        r.at("zero") == r.at("ids").empty() && (!r.at("ids").empty() || pub.substr(0, 10) >= end) &&
                        reviews.insert(start + "|" + end + "|" + publication_key(pub)).second,
                    "分红核验区间、零分红依据或版本无效");
            std::set<std::string> ids;
            for (const auto& id : r.at("ids"))
                require(id.is_string() && id != "" && ids.insert(id.get<std::string>()).second,
                        "分红核验编号无效或重复");
        }
    }
    for (auto key : {"dividend_since", "dividend_until", "dps_since", "dps_until"})
        if (!text(c, key).empty()) require(valid_date(text(c, key)), "分红覆盖区间错误");
}

void validate_statements(const json& c) {
    if (c.contains("financials")) {
        require(c.at("financials").is_array(), "年报列表格式错误");
        std::set<std::string> versions;
        for (auto& f : c.at("financials")) {
            auto date = text(f, "period"), pub = text(f, "pub");
            require(valid_date(date) && date.ends_with("-12-31") && published(pub) && pub >= date,
                    "年报期间或披露日期错误");
            require(versions.insert(date + "|" + publication_key(pub)).second, "年报版本重复");
        }
    }
    if (c.contains("earnings")) {
        require(c.at("earnings").is_array(), "累计利润表格式错误");
        std::set<std::string> versions;
        for (const auto& f : c.at("earnings")) {
            auto date = text(f, "period"), pub = text(f, "pub");
            require(valid_date(date) &&
                        (date.ends_with("-03-31") || date.ends_with("-06-30") || date.ends_with("-09-30") ||
                         date.ends_with("-12-31")) &&
                        published(pub) && pub >= date && versions.insert(date + "|" + publication_key(pub)).second,
                    "累计利润表报告期、版本或公告日期错误");
            for (auto k : {"revenue", "net_profit", "profit", "eps"})
                require(f.at(k).is_null() || f.at(k).is_number(), "累计利润表数字格式错误");
        }
    }
    if (c.contains("cash_notes")) {
        require(c.at("cash_notes").is_array(), "受限资金记录格式错误");
        std::set<std::string> versions;
        for (const auto& n : c.at("cash_notes")) {
            auto period = text(n, "period"), pub = text(n, "pub");
            require(valid_date(period) && period.ends_with("-12-31") && published(pub) && pub >= period &&
                        versions.insert(period + "|" + publication_key(pub)).second &&
                        n.at("restricted_cash").is_number() && n.at("restricted_cash") >= 0 &&
                        text(n, "source").starts_with("https://"),
                    "受限资金记录无效");
        }
    }
}

void validate_index(const json& c) {
    if (c.contains("index_days")) {
        require(c.at("index_days").is_object(), "指数快照无效");
        for (auto& [day, in] : c.at("index_days").items())
            require(valid_date(day) && in.is_boolean(), "指数快照日期或成员状态无效");
    }
    if (c.contains("index_ranges") && c.at("index_ranges").is_array())
        for (auto& range : c.at("index_ranges"))
            require(range.size() == 2 && valid_date(range.at(0)) &&
                        (range.at(1).is_null() || valid_date(range.at(1))),
                    "指数成分区间无效");
}

// 仅统计批次截止日仍在市的证券，历史退市股依然保留在行情中。
struct ExchangeCounts {
    std::size_t main = 0, star = 0, priced = 0;
};

void validate_exchange(const json& data, const string& latest, const ExchangeCounts& counts) {
    const auto [main, star, priced] = counts;
    const auto* current_roster = roster_for(data, latest);
    require(text(data, "roster_date") == latest && data.contains("roster_count") &&
                data.at("roster_count").is_number_integer() && data.at("roster_count") == main + star,
            "沪市 A 股清单日期或在市总数不符");
    require(main >= 1500 && star >= 500 && main + star > 2000, "沪市主板或科创板在市清单不完整");
    if (current_roster) require(current_roster->at("members").size() == main + star, "当前在市名单数量不符");
    require(priced > 0, "全市场当日无有效收盘价");
    if (data.contains("roster_history")) {
        const auto& history = data.at("roster_history");
        require(history.is_object(), "历次沪市 A 股清单格式错误");
        for (const auto& [day, count] : history.items()) {
            const auto* roster = roster_for(data, day);
            require(valid_date(day) && day <= latest && count.is_number_integer() && count > 0 &&
                        (day != latest || count == main + star) &&
                        (!roster || count == roster->at("members").size()),
                    "历史清单日期或总数异常");
        }
    }
}
} // namespace

json import_batch(const fs::path& dir) {
    auto manifest = json::parse(read_file(dir / "manifest.json"));
    require(manifest.value("complete", false) && manifest.at("files").is_array(), "批次未完成");
    if (manifest.contains("units")) {
        auto& u = manifest.at("units");
        require(u.at("amount") == "CNY" && u.at("shares") == "shares" && u.at("price") == "CNY/share",
                "原始单位与计算单位不符");
    }
    std::string batch;
    std::set<std::string> names;
    std::map<std::string, std::string> originals;
    for (auto& f : manifest.at("files")) {
        auto name = f.at("path").get<std::string>();
        fs::path rel(name);
        require(!name.empty() && !rel.has_root_path() && name.find("..") == std::string::npos &&
                    names.insert(name).second,
                "非法或重复文件名");
        auto bytes = read_file(dir / rel);
        require(sha256(bytes) == text(f, "sha256"), "文件校验失败，保留已有发布版本");
        if (name.starts_with("evidence-")) originals[name] = text(f, "sha256");
        if (name == "batch.json") batch = std::move(bytes);
    }
    require(!batch.empty(), "缺少 batch.json");
    auto data = json::parse(batch);
    validate_evidence(data, originals);
    if (text(data, "universe") == "sse_a") require(manifest.contains("codes"), "全市场批次缺少证券清单");
    if (manifest.contains("codes")) {
        std::set<std::string> received;
        for (auto& stock : data.at("securities")) received.insert(stock.at("code").get<std::string>());
        const auto& codes = manifest.at("codes");
        require(codes.is_array() && codes.size() == received.size() &&
                    received == codes.get<std::set<std::string>>(),
                "批次股票名单不完整或重复");
    }
    return data;
}

Market::Market(json batch, std::string ts, std::string kind)
    : data(std::move(batch)), updated(std::move(ts)), mode(std::move(kind)) {
    const auto latest = text(data, "as_of");
    const bool full = text(data, "universe") == "sse_a";
    require(data.value("complete", false) && valid_date(latest), "采集任务未完成或日期无效");
    auto& univ = data.at("securities");
    require(univ.is_array() && !univ.empty(), "股票范围为空");
    TradingDays all;
    collect_calendar(data, latest, all);
    ExchangeCounts counts;
    const auto* current_roster = roster_for(data, latest);
    for (std::size_t i = 0; i < univ.size(); ++i) {
        auto& c = univ.at(i);
        const auto code = text(c, "code");
        require(valid_code(code) && security_positions.emplace(code, i).second, "沪市 A 股代码无效或重复");
        validate_listing(c, latest, full);
        const bool current = active(c, latest);
        if (current) {
            if (full && current_roster) require(matches(c, *current_roster), "最新名录与证券代码或上市日期不符");
            if (main_board(code))
                ++counts.main;
            else
                ++counts.star;
        }
        for (auto key : {"quotes", "shares", "dividends", "filings"})
            require(c.at(key).is_array(), "记录列表格式错误");
        normalize_quotes(c, latest, full, all);
        if (current && quote_status(quote_on(c, latest)) == QuoteStatus::priced) ++counts.priced;
        validate_revisions(c);
        validate_reviews(c, latest);
        validate_statements(c);
        validate_index(c);
    }
    require(!all.empty() && *all.rbegin() == latest, "没有可用行情或批次日期与最新行情不符");
    if (full) validate_exchange(data, latest, counts);
    // 更新时间不参与版本计算，同一来源模式和批次内容可稳定重放。
    dates.assign(all.begin(), all.end());
    auto canonical = data.dump();
    canonical.insert(0, mode);
    version = sha256(canonical).substr(0, 24);
}

} // namespace cs
