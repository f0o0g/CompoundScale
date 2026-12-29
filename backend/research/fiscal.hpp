#pragma once
#include "market.hpp"
#include <functional>

namespace cs {
json fiscal(const Market& market,json& state,const std::string& action,const json& body,
            const fs::path& dir,const std::function<void()>& persist={});
namespace fiscal_impl {
using std::string;
inline const json none=json::array();
inline const json& list(const json& s,const char* key){
    return s.contains(key)?s.at(key):none;
}
inline void require(bool ok,const string& why){
    if(!ok)throw std::invalid_argument(why);
}
inline string field(const json& r,const char* k,size_t length=256,bool optional=false){
    auto v=r.value(k,string{});
    require(v.size()<=length&&v.find('\0')==string::npos&&(optional||v.find_first_not_of(" \t\r\n")!=string::npos),
            string("字段为空或过长 · ")+k);
    return v;
}
inline const json& by_id(const json& rows,const string& id){
    for(const auto& r:rows)if(r.at("id")==id)return r;
    throw std::invalid_argument("未找到本人可用的原始记录");
}
inline json number(const json& r,const string& k,double scale=1){
    auto i=r.find(k);
    return i!=r.end()&&i->is_number()?json(i->get<double>()/scale):json(nullptr);
}
inline string stage(const string& period){
    return period.ends_with("12-31")?"FY":period.ends_with("09-30")?"Q3":period.ends_with("06-30")?"H1":"Q1";
}
json facts(const json& report);
void margins(json& result);
// Report period -> Beijing publication time -> one version, in source units.
using Disclosures=std::map<string,std::map<string,json>>;
Disclosures disclosures(const json& stock,const string& day,const string& period={});
std::map<string,const json*> dividend_events(const json& stock,const string& day);
json baseline_dividends(const json& stock,const string& day,int year);
json context(const Market& market,const json& state,const json& body,const fs::path& dir);
json versions(const Market& market,const json& state,const string& code,const fs::path& dir);
}
}
