#pragma once
#include "market.hpp"
#include <map>

namespace cs {
// Calendar dates and timestamps use the Shanghai civil clock (UTC+8).
// A missing day is unverified. It must never be inferred from a weekday.
class TradingCalendar {
    std::map<std::string,bool> days_;
    std::string local_start_,local_end_,local_source_,warning_;
public:
    explicit TradingCalendar(const fs::path& home);
    json sessions(const std::string& first,const std::string& last) const;
    json plan(const std::string& now,const std::string& last_market_date) const;
};
}
