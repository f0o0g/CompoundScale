#pragma once
#include "market.hpp"

namespace cs {
// Tracking and the owner's legacy watch rules are committed in one revision.
json tracking_view(const Market& market,const json& book,const std::string& code,long long revision);
void tracking_change(const Market& market,json& book,const json& state,const json& body);
void detach_tracking(json& book,const std::string& code);
json* active_tracking(json& book,const std::string& code);
json tracking_summary(const json& track);
void check_tracking_source(const Market& market,const json& stored,const json& body);
bool tracking_close(const Market& market,const json& company,json& track,json& alerts,
                    const std::string& day,const json& close,bool enabled);
bool tracking_report(const json& track,const std::string& period,const std::string& pub);
}
