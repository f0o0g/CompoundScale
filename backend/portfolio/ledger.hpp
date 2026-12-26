#pragma once
#include "market.hpp"

namespace cs {
json ledger_view(const Market& market,const json& book);
void ledger_change(const Market& market,json& book,const json& body);
}
