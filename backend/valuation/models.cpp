#include "valuation/models.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace cs {
namespace {
double number(const json& item,const std::string& name,double minimum,double maximum){
    if(!item.is_number())throw std::invalid_argument(name+"必须为数字");
    const auto x=item.get<double>();
    if(!std::isfinite(x)||x<minimum||x>maximum)
        throw std::invalid_argument(name+"超出允许范围");
    return x;
}
double field(const json& obj,const char* key,const std::string& name,
             double minimum=1e-10,double maximum=1e9){
    if(!obj.contains(key))throw std::invalid_argument("缺少"+name);
    return number(obj.at(key),name,minimum,maximum);
}

// 显式预测为第 1 至 N 年的年末流量。终值从第 N+1 年开始，不能再计一次第 N 年。
double discounted(const json& item,bool dividend,double rate,double growth,json& result){
    if(!item.contains("flows")||!item.at("flows").is_array()||
       item.at("flows").empty()||item.at("flows").size()>20)
        throw std::invalid_argument("请提供 1 至 20 年的逐年每股现金流");
    double pv=0,discount=1,last=0,volume=0;
    int year=0;
    for(const auto& flow:item.at("flows")){
        const auto label="第 "+std::to_string(++year)+(dividend?" 年每股分红":" 年每股股权自由现金流");
        last=number(flow,label,dividend?0:-1e9,1e9);
        discount/=1+rate/100;
        pv+=last*discount;
        volume+=std::abs(last)*discount;
    }
    if(last<=0)throw std::invalid_argument("预测末年每股现金流必须为正");
    const auto terminal=last*(100+growth)/(rate-growth);
    const auto terminal_pv=terminal*discount;
    const auto total=pv+terminal_pv;
    // 负 FCFE 与终值抵消后的浮点尾差不足以作为折价率的分母。
    if(total<=64*std::numeric_limits<double>::epsilon()*(volume+terminal_pv))
        throw std::invalid_argument("现金流折现合计必须为正，请核对盈利和现金流假设");
    result["explicit_pv"]=pv;
    result["terminal_value"]=terminal;
    result["terminal_pv"]=terminal_pv;
    return total;
}

double estimate(const std::string& key,const json& item,double rate,json& result){
    if(!item.is_object())throw std::invalid_argument("估值假设必须为对象");
    if(key=="yield"){
        const auto dps=field(item,"dps","可持续年度每股分红");
        return dps*100/field(item,"yield_pct","目标税前股息率",1e-10,100);
    }
    if(key=="pe"){
        const auto pe=field(item,"pe","正常化市盈率",1e-10,1e6);
        result["multiple"]=pe;
        return pe*field(item,"eps","正常化每股收益");
    }
    if(key!="ddm"&&key!="fcfe"&&key!="pb"&&key!="justified")
        throw std::invalid_argument("不支持的估值方法");
    const auto growth=field(item,"growth_pct","长期增速",-100,100);
    if(growth<=-100||growth>=rate)
        throw std::invalid_argument("长期增速必须高于 -100% 且低于股权要求回报率");
    if(key=="pb"){
        const auto roe=field(item,"roe_pct","可持续 ROE",1e-10,1e4);
        if(roe<=growth)throw std::invalid_argument("可持续 ROE 必须高于长期增速");
        const auto pb=(roe-growth)/(rate-growth);
        result["multiple"]=pb;
        return pb*field(item,"bvps","每股净资产");
    }
    if(key=="justified"){
        const auto payout=field(item,"payout_pct","稳定期股利支付率",1e-10,100);
        // 当期 EPS 对应的倍数包含从当期盈利到下一年盈利的增长。
        const auto pe=payout/100*(100+growth)/(rate-growth);
        result["multiple"]=pe;
        return pe*field(item,"eps","当期每股收益");
    }
    return discounted(item,key=="ddm",rate,growth,result);
}
}

json models(const json& input){
    const auto price=field(input,"price","参考股价");
    const auto rate=field(input,"required_pct","股权要求回报率",0,100);
    const auto margin=field(input,"margin_pct","安全边际",0,99);
    if(!input.contains("models")||!input.at("models").is_object()||input.at("models").empty())
        throw std::invalid_argument("请至少选择一种估值方法");
    auto results=json::object();
    for(const auto& [key,item]:input.at("models").items()){
        json row={{"multiple",nullptr},{"explicit_pv",nullptr},
                  {"terminal_value",nullptr},{"terminal_pv",nullptr}};
        const auto value=estimate(key,item,rate,row);
        const auto buy=value*(1-margin/100);
        const auto current=(1-price/value)*100;
        if(!std::isfinite(value)||!std::isfinite(current)||!std::isfinite(buy)||buy<=0)
            throw std::invalid_argument("估值结果超出计算范围，请核对输入及长期增速");
        row["value"]=value;
        row["buy_price"]=buy;
        row["margin_pct"]=current;
        results[key]=std::move(row);
    }
    return {{"models",std::move(results)}};
}
}
