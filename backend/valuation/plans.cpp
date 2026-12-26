#include "valuation/plans.hpp"
#include "valuation/forecast.hpp"
#include <algorithm>
#include <stdexcept>

namespace cs {
namespace {
// Additional methods are independently editable drafts. Blanks retain a link
// to the main model or denote an assumption that still needs to be supplied.
void check_methods(const json& draft){
    auto entry=[](const json& v){return v.is_number()||v=="";};
    auto check=[&](const char* name,std::initializer_list<const char*> keys){
        const auto& fields=draft.at(name);
        if(!draft.at("enabled").at(name).is_boolean()||!fields.is_object()||fields.size()!=keys.size())
            throw std::invalid_argument("估值方法设置不完整");
        for(auto key:keys){
            const auto& value=fields.at(key);
            if(std::string(key)=="flows"){
                if(!value.is_array()||value.size()!=20||!std::all_of(value.begin(),value.end(),entry))
                    throw std::invalid_argument("逐年现金流设置无效");
            }else if(!entry(value))throw std::invalid_argument("其他估值方法的假设需为数字或留空");
        }
    };
    if(draft.size()!=7||draft.at("enabled").size()!=6)throw std::invalid_argument("估值方法设置无效");
    check("yield",{"dps","yield_pct"});
    check("pe",{"eps","pe"});
    check("ddm",{"flows","growth_pct"});
    check("fcfe",{"flows","growth_pct"});
    check("pb",{"bvps","roe_pct","growth_pct"});
    check("justified",{"eps","payout_pct","growth_pct"});
}
}

json valuation_plan(const Market& market,const std::string& code,const json& body){
    const auto date=body.at("date").get<std::string>();
    if(body.at("release_id")!=market.version||date.empty())throw std::invalid_argument("请选择数据版本和交易日");
    const auto screen=market.screens(date,false,false,false);
    const auto& stocks=screen.at("rows");
    const auto stock=std::find_if(stocks.begin(),stocks.end(),[&](const json& s){return s.at("code")==code;});
    if(stock==stocks.end())throw std::invalid_argument("所选日样本中没有该证券");
    const auto memo=body.value("memo","");
    if(memo.size()>6000||memo.find('\0')!=std::string::npos)throw std::invalid_argument("复核笔记过长或含无效字符");
    check_methods(body.at("methods"));
    const auto& raw=body.at("inputs");
    json inputs=json::object();
    for(auto k:{"price","eps","terminal_eps","pe","required_pct","margin_pct","review_pct","exit_pct","dividends"})
        inputs[k]=raw.at(k);
    for(auto k:{"shares_yi","parent_margin_pct","revenue_yi"})
        if(raw.contains(k))inputs[k]=raw.at(k);
    for(auto scenario:{"bear","bull"})
        for(auto k:{"eps_pct","pe_pct","dividend_pct"})inputs[scenario][k]=raw.at(scenario).at(k);
    auto result=forecast(inputs);
    return {{"id",random_token().substr(0,32)},{"date",date},{"release_id",market.version},{"code",code},
            {"saved_at",now_cn()},{"formula","v0.3"},{"close",stock->at("close")},{"memo",memo},
            {"inputs",std::move(inputs)},{"methods",body.at("methods")},
            {"base",result.at("scenarios").at("base")},{"discipline",result.at("discipline")}};
}
}
