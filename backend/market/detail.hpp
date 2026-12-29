#pragma once
#include "market.hpp"
#include <stdexcept>

namespace cs::market_detail {

inline void require(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}
inline std::string text(const json& rec, const char* key) {
    auto it = rec.find(key);
    return it != rec.end() && it->is_string() ? it->get<std::string>() : "";
}

inline bool in_listing(const json& c, const std::string& date) {
    const auto end = text(c, "delisted");
    return c.at("listed") <= date && (end.empty() || end > date);
}
// 首次缺席用于排除当日证券，不能据此推定退市日期。
inline bool active(const json& c, const std::string& date) {
    const auto absent = text(c, "absence_observed");
    return in_listing(c, date) && (absent.empty() || date < absent);
}
inline const json* roster_for(const json& data, const std::string& day) {
    const auto it = data.find("rosters");
    if (it == data.end()) return nullptr;
    const auto snapshot = it->find(day);
    return snapshot == it->end() ? nullptr : &snapshot.value();
}
// 同一代码可能对应不同上市批次，必须同时匹配上市日。
inline bool matches(const json& c, const json& roster) {
    const auto& members = roster.at("members");
    auto it = members.find(c.at("code").get_ref<const std::string&>());
    return it != members.end() && *it == c.at("listed");
}

} // namespace cs::market_detail
