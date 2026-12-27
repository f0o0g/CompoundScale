#pragma once
#include "market.hpp"

namespace cs {
json disclosures(const Market& market,const std::string& code,const std::string& date);
}
