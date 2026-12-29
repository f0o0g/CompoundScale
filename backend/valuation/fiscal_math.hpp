#pragma once
#include "market.hpp"

namespace cs {
// 亿元、亿股、元/股。净利率、回报率和安全边际均为百分数。
// context 锁定报告和估值时点。draft.scenarios 中各情景独立，空白保留为 null。
json fiscal_calculate(const json& context,const json& draft);

// 只读财年测算结果和逐笔分红，按自然日 / 365 折现。确认版本及权限由调用方核对。
json fiscal_prices(const json& context,const json& result,const json& prices);
}
