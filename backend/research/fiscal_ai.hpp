#pragma once
#include "integrations.hpp"
#include "market.hpp"

namespace cs {
// The caller provides the owner's state, a server-built snapshot and the same
// serialized persistence boundary as research(). No client-supplied excerpts.
json fiscal_ai(json& state,const std::string& action,const json& body,const json& context,
               const std::string& dir,const std::function<void()>& persist={},const ProviderCall& call={});

namespace research_impl {
json fiscal_checklist(const json& context);
json fiscal_run(const json& context,const json& selection);
std::string fiscal_prompt(const json& run);
json fiscal_result(const json& context,const json& run,const json& reply);
}
}
