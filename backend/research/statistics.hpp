#pragma once
#include "market.hpp"
namespace cs {
json stats_context(const Market& market,const std::string& code,const std::string& date);
namespace research_impl {
json statistics(json& state,const fs::path& dir,const std::string& method,const json& body,const json& context);
}
}
