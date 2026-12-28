#pragma once
#include "market.hpp"

namespace cs {
// No Store, collector or provider credentials belong on this read-only path.
bool cloud_trial();
json source_trial(const Market& market,const json& request);
namespace trial {
using std::string;
inline const std::map<string,string> operating_fields{
    {"volume","分业务销量"},{"price","分业务价格"},{"cost","分业务成本"},
    {"inflow","来水量"},{"generation","发电量"},{"aluminum_price","铝价"},
    {"energy_price","能源价格"},{"dividend_policy","分红政策"},{"weighted_shares","加权平均普通股股数"}
};
inline void check(bool ok,const char* why){
    if(!ok)throw std::invalid_argument(why);
}
inline string text(const json& row,const char* key){
    auto it=row.find(key);
    return it!=row.end()&&it->is_string()?it->get<string>():"";
}
inline bool quarter(const string& date){
    return valid_date(date)&&(date.ends_with("-03-31")||date.ends_with("-06-30")||
        date.ends_with("-09-30")||date.ends_with("-12-31"));
}
using Index=std::map<string,const json*>;
void check_distribution(const json& row);
void check_capital(const json& row);
Index validate_input(const json& input,json& result);
}
}
