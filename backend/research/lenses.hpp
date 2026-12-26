#pragma once
#include "market.hpp"

namespace cs {
json research_lenses();
std::string lens_instructions();
// evidence is the exact set from the confirmed preview. A null model requests
// a local rehearsal. A remote response must be parsed as an object by the caller.
json lens_result(const json& skill, const json& evidence, const json& model);
}
