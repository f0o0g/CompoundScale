#pragma once
#include "market.hpp"

namespace cs {
// book is the authenticated owner's watchlist subtree. The application
// serializes edits, then refreshes and commits the copy as one unit.
json watch_view(const Market& market,const json& book);
void watch_change(const Market& market,json& book,const json& body);
bool watch_refresh(const Market& market,json& book);
}
