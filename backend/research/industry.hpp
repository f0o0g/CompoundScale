#pragma once
#include "market.hpp"

namespace cs {
double industry_number(const json& x,const char* key);
json hydro_fields();
json hydro_operations(const json& x);
json aluminum_fields();
json aluminum_operations(const json& x);
json industry_fields(const std::string& code,int mode);
json industry_context(const Market& market,const std::string& code,const std::string& date);
json industry_evaluate(const json& body);
json industry_save(const Market& market,json& state,const json& body);
json industry_versions(const Market& market,const json& state,const std::string& code);
}
