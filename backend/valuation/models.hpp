#pragma once
#include "market.hpp"

namespace cs {
// 金额均为元/股，*_pct 使用百分数。各模型分别估算，不将不同口径的价值相加。
json models(const json& input);
}
