#include "market/records.hpp"
#include <chrono>
#include <regex>
#include <set>

namespace cs {
using std::string;

bool valid_date(const std::string& d) {
    using namespace std::chrono;
    if (d.size() != 10 || d[4] != '-' || d[7] != '-') return false;
    for (size_t i = 0; i < 10; i++)
        if (i != 4 && i != 7 && (d[i] < '0' || d[i] > '9')) return false;
    return year_month_day{year{std::stoi(d.substr(0, 4))}, month{(unsigned)std::stoi(d.substr(5, 2))},
                          day{(unsigned)std::stoi(d.substr(8, 2))}}
        .ok();
}

bool published(const std::string& t) {
    if (!valid_date(t.substr(0, 10))) return false;
    if (t.size() == 10) return true;
    static const std::regex re(R"([0-9-]{10}[ T]([01][0-9]|2[0-3]):[0-5][0-9](:[0-5][0-9])?)");
    return std::regex_match(t, re);
}

// 只在比较时统一时间格式，保留原始证据和发布版本中的时间文本。
std::string publication_key(std::string pub) {
    if (pub.size() >= 16) pub[10] = ' ';
    if (pub.size() == 16) pub += ":00";
    return pub;
}

bool visible(const std::string& pub, const std::string& day) {
    if (pub.size() < 10) return false;
    int cmp = pub.compare(0, 10, day);
    if (cmp != 0) return cmp < 0;
    // 无确切时刻的公告在下一交易日才采用。
    return pub.size() >= 16 && (pub.substr(11, 5) < "15:00" ||
                                (pub.substr(11, 5) == "15:00" && (pub.size() == 16 || pub.substr(17, 2) == "00")));
}

string previous_year(const string& day) {
    const auto month_day = day.substr(4);
    return std::to_string(std::stoi(day.substr(0, 4)) - 1) + (month_day == "-02-29" ? "-02-28" : month_day);
}

namespace {
// 先选出同一业务记录的最新版本，再处理撤销，避免旧记录重新生效。
void keep_latest(const json*& current, const json& row) {
    if (!current || publication_key(current->at("pub")) < publication_key(row.at("pub"))) current = &row;
}

void remove_cancelled(RecordIndex& records) {
    std::erase_if(records, [](const auto& item) { return item.second->value("cancelled", false); });
}
} // namespace

DatedRecords dated_records(const json& rows, const char* date_field, const string& day) {
    DatedRecords result;
    for (const auto& row : rows) {
        const auto& date = row.at(date_field).get_ref<const string&>();
        if (date > day || !visible(row.at("pub"), day)) continue;
        auto& current = result.active[date];
        if (current) ++result.revisions;
        keep_latest(current, row);
    }
    remove_cancelled(result.active);
    return result;
}

RecordIndex dividend_versions(const json& rows, const string& day) {
    RecordIndex events;
    for (const auto& row : rows) {
        if (!visible(row.at("pub"), day)) continue;
        keep_latest(events[row.at("id").get_ref<const string&>()], row);
    }
    remove_cancelled(events);
    return events;
}

const json* effective_shares(const json& company, const string& day) {
    const auto changes = dated_records(company.at("shares"), "date", day);
    return changes.active.empty() ? nullptr : changes.active.rbegin()->second;
}

std::map<std::string, const json*> income_versions(const json& company, const std::string& day,
                                                   bool include_filings) {
    RecordIndex periods;
    for (const auto table : {"earnings", "filings"}) {
        if (!company.contains(table)) continue;
        for (const auto& f : company.at(table)) {
            bool reviewed = f.value("verified", false) || f.value("cancelled", false);
            if (!include_filings && std::string_view(table) == "filings" && !reviewed) continue;
            if (f.at("period") > day || !visible(f.at("pub"), day)) continue;
            auto& current = periods[f.at("period").get_ref<const std::string&>()];
            auto stamp = publication_key(f.at("pub"));
            if (!current || stamp > publication_key(current->at("pub")) ||
                (reviewed && stamp == publication_key(current->at("pub"))))
                current = &f;
        }
    }
    remove_cancelled(periods);
    return periods;
}

const json* dividend_review(const json& c, const std::string& day, const std::string& start) {
    if (!c.contains("dividend_reviews")) return nullptr;
    return dividend_review(c, day, start, dividend_versions(c.at("dividends"), day));
}

const json* dividend_review(const json& c, const string& day, const string& start, const RecordIndex& events) {
    if (!c.contains("dividend_reviews")) return nullptr;
    const json* review = nullptr;
    for (const auto& entry : c.at("dividend_reviews")) {
        if (entry.at("since") > start || entry.at("until") < day || !visible(entry.at("pub"), day)) continue;
        if (!review || publication_key(entry.at("pub")) > publication_key(review->at("pub"))) review = &entry;
    }
    if (!review || review->value("cancelled", false) || !review->value("verified", false)) return nullptr;
    const auto& ids = review->at("ids");
    auto expected = ids.get<std::set<std::string>>();
    if (expected.size() != ids.size() || review->at("zero") != expected.empty()) return nullptr;
    // 即使事件编号和日期不变，核验后修改派息金额也会使原核验失效。
    const auto checked = publication_key(review->at("pub"));
    for (const auto& [id, p] : events) {
        if (p->at("ex") < review->at("since") || p->at("ex") > review->at("until")) continue;
        const auto event_time = publication_key(p->at("pub"));
        const bool known = checked.size() == 10 ? event_time.substr(0, 10) <= checked
                                                : event_time <= checked && (event_time.size() > 10 ||
                                                                            event_time < checked.substr(0, 10));
        if (!expected.erase(id) || !p->value("verified", false) || !known) return nullptr;
    }
    return expected.empty() ? review : nullptr;
}

} // namespace cs
