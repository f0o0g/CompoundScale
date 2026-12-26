#pragma once
#include "market.hpp"

namespace cs {
json industry_reviews(const Market& market,const json& state,const std::string& code);
json industry_review_save(const Market& market,json& state,const json& body);
}
