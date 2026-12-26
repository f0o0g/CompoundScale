#pragma once
#include "market.hpp"

namespace cs {
json valuation_plan(const Market& market,const std::string& code,const json& body);
}
