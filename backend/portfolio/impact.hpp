#pragma once
#include "market.hpp"

namespace cs {
// Freeze the small subset of the confirmed forecast and price needed at each
// close. No lookups of mutable research drafts or model calls during refresh.
json fiscal_basis(const json& forecast,const json& price);
json fiscal_changes(const json& basis,const json& company,const std::string& day);
json operating_fields(const json& basis);
json operating_change(const json& basis,const json& body);
}
