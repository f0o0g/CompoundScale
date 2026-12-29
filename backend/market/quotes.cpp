#include "market/quotes.hpp"
#include <algorithm>
#include <stdexcept>

namespace cs {

const json* quote_on(const json& company, const std::string& day) {
    const auto& quotes = company.at("quotes");
    if (quotes.empty() || quotes.back().at("date") < day) return nullptr;
    // 刷新、持仓和默认筛选通常都查询最新交易日。
    if (quotes.back().at("date") == day) return &quotes.back();
    const auto it =
        std::lower_bound(quotes.begin(), quotes.end(), day, [](const json& row, const std::string& date) {
            return row.at("date").get_ref<const std::string&>() < date;
        });
    return it != quotes.end() && it->at("date") == day ? &*it : nullptr;
}

QuoteStatus quote_status(const json* quote) {
    if (!quote) return QuoteStatus::missing;
    const auto status = quote->find("status");
    if (status != quote->end()) {
        if (*status == "suspended") return QuoteStatus::suspended;
        if (*status == "untraded") return QuoteStatus::untraded;
    }
    const auto price = quote->find("close");
    return price != quote->end() && price->is_number() && *price > 0 ? QuoteStatus::priced : QuoteStatus::missing;
}

bool priced_quote(const json& quote) { return quote_status(&quote) == QuoteStatus::priced; }

const char* quote_status_name(QuoteStatus status) {
    switch (status) {
        case QuoteStatus::priced:
            return "priced";
        case QuoteStatus::suspended:
            return "suspended";
        case QuoteStatus::untraded:
            return "untraded";
        case QuoteStatus::missing:
            return "missing";
    }
    throw std::invalid_argument("未知行情状态");
}

void QuoteCounts::add(QuoteStatus status) {
    switch (status) {
        case QuoteStatus::priced:
            ++priced;
            break;
        case QuoteStatus::suspended:
            ++suspended;
            break;
        case QuoteStatus::untraded:
            ++untraded;
            break;
        case QuoteStatus::missing:
            ++missing;
            break;
    }
}

std::size_t QuoteCounts::total() const { return priced + suspended + untraded + missing; }

json QuoteCounts::report() const {
    return {{"priced", priced}, {"suspended", suspended}, {"untraded", untraded}, {"missing", missing}};
}

} // namespace cs
