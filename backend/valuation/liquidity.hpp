#pragma once
#include "market.hpp"

namespace cs {
// 不续债情景，金额单位为亿元。cash 已扣除受限资金，ocf 为付息前经营净流入。
json liquidity(const json& input);
}
