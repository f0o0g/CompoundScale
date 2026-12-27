#pragma once
#include <functional>
#include <string>
#include <nlohmann/json.hpp>
#include "integrations.hpp"

namespace cs {
// The caller supplies the authenticated owner's state + directory and serializes
// mutations. persist must durably save the reservation before a billable request.
nlohmann::json research(nlohmann::json& state, const std::string& method,
                         const std::string& path, const nlohmann::json& body,
                         const std::string& dir, const std::function<void()>& persist = {},
                         const nlohmann::json& market_evidence = nullptr,const ProviderCall& call = {});
}
