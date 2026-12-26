#pragma once
#include "market.hpp"

namespace cs {
// 每股口径，股息逐年在年末支付，所有 *_pct 字段使用百分数。
json forecast(const json& input);
}
