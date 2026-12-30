#pragma once
#include "market.hpp"

namespace cs {
// Caller holds the research and portfolio locks. Only research state is modified.
json decisions(const Market& market,json& state,const json& ledger,const json& body,bool save);
}
