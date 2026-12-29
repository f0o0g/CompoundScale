#pragma once
#include "market.hpp"

namespace cs {

/// 停牌和无成交都是已知的交易状态，只有 missing 需要继续补采。
enum class QuoteStatus { priced, suspended, untraded, missing };

/// 在按日期升序排列的行情中精确匹配交易日。返回值借用原记录，缺日时返回空指针。
const json* quote_on(const json& company, const std::string& day);

/// 先判断交易状态，再判断收盘价，避免将停牌记录中残留的价格当成当日成交价。
QuoteStatus quote_status(const json* quote);
const char* quote_status_name(QuoteStatus status);

/// 统计一组证券交易日的行情覆盖情况，调用方决定纳入哪些证券和日期。
struct QuoteCounts {
    std::size_t priced = 0, suspended = 0, untraded = 0, missing = 0;

    void add(QuoteStatus status);
    std::size_t total() const;
    json report() const;
};

}
