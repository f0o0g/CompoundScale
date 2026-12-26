#pragma once
#include "market.hpp"

namespace cs {
// Evidence for manual selection. The caller pins the Market release before previewing a request.
json research_evidence(const Market& market,const std::string& code,const std::string& date);
}
