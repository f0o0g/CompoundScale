#include "valuation/forecast.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

namespace cs {
namespace {
double number(const json& value,const char* name,double low,double high){
    if(!value.is_number())throw std::invalid_argument(std::string(name)+"必须为数字");
    const double x=value.get<double>();
    if(!std::isfinite(x)||x<low||x>high)
        throw std::invalid_argument(std::string(name)+"超出允许范围");
    return x;
}

struct Changes {
    double eps,pe,dividend;
};

Changes changes(const json& input,const char* key,double fallback,double minimum,double maximum){
    if(!input.contains(key))return {fallback,fallback,fallback};
    const auto& values=input.at(key);
    if(!values.is_object()||!values.contains("eps_pct")||!values.contains("pe_pct")||!values.contains("dividend_pct"))
        throw std::invalid_argument("请完整提供情景的末年每股收益、市盈率和股息变动百分比");
    return {number(values.at("eps_pct"),"末年每股收益变动",minimum,maximum),
            number(values.at("pe_pct"),"末年市盈率变动",minimum,maximum),
            number(values.at("dividend_pct"),"每年股息变动",minimum,maximum)};
}

// factor = 1 + 年化收益率。末年先收息再按除息价卖出。
double present_value(const std::vector<double>& dividends,double terminal,double factor){
    double value=terminal;
    for(auto it=dividends.rbegin();it!=dividends.rend();++it)
        value=(value+*it)/factor;
    return value;
}

double irr_pct(double price,const std::vector<double>& dividends,double terminal){
    const auto pv=[&](double factor){return present_value(dividends,terminal,factor);};
    // 全损没有有限的 IRR 根，按回报下界 -100% 展示。
    // 其余非负回款至少一笔为正，现值随 factor 严格递减。
    const double proceeds=pv(1);
    if(proceeds==0)return -100;
    if(proceeds==price)return 0;
    double low=0,high=1;
    // 输入上界决定总回款与股价之比小于 2^90。
    for(int i=0;i<90&&pv(high)>price;++i){
        low=high;
        high*=2;
    }
    for(int i=0;i<100;++i){
        const double middle=(low+high)/2;
        if(middle==low||middle==high)break;
        if(pv(middle)>price)low=middle;
        else high=middle;
    }
    return ((low+high)/2-1)*100;
}

// 现值刚好等于现价时，避免将折现产生的舍入误差判成负数。
double residual(double price,double pv){
    const double delta=price-pv;
    return std::abs(delta)<=price*64*std::numeric_limits<double>::epsilon()?0:delta;
}
}

json forecast(const json& input){
    auto field=[&](const char* key)->const json&{
        if(!input.contains(key))throw std::invalid_argument(std::string("缺少参数 ")+key);
        return input.at(key);
    };
    const double price=number(field("price"),"股价",1e-10,1e9);
    const double terminal_eps=number(field("terminal_eps"),"末年每股收益",1e-10,1e9);
    const double pe=number(field("pe"),"末年市盈率",1e-10,1e6);
    const double required=number(field("required_pct"),"要求年化回报率",0,100);
    const double review=input.contains("review_pct")?number(field("review_pct"),"减仓复核年化回报率",0,100):std::min(6.,required);
    const double exit_rate=input.contains("exit_pct")?number(field("exit_pct"),"退出复核年化回报率",0,100):std::min(3.,review);
    if(exit_rate>review||review>required)
        throw std::invalid_argument("年化回报率须满足退出复核 ≤ 减仓复核 ≤ 目标回报");
    const auto bear=changes(input,"bear",-20,-100,0);
    const auto bull=changes(input,"bull",20,0,500);
    const double rate=required/100;
    const double margin=number(field("margin_pct"),"安全边际",0,99)/100;
    const bool has_eps=input.contains("eps")&&!input.at("eps").is_null();
    const double eps=has_eps?number(input.at("eps"),"基期每股收益",-1e9,1e9):0;
    if(eps>0&&eps<1e-10)throw std::invalid_argument("基期每股收益过小");
    auto optional_positive=[&](const char* key,const char* label,double upper)->std::optional<double>{
        if(!input.contains(key)||input.at(key).is_null())return {};
        return number(input.at(key),label,1e-10,upper);
    };
    const auto shares=optional_positive("shares_yi","末年加权平均股数",1e9);
    const auto revenue=optional_positive("revenue_yi","末年营业收入",1e9);
    const auto net_margin=optional_positive("parent_margin_pct","末年归母净利率",100);

    const auto& years=field("dividends");
    if(!years.is_array()||years.empty()||years.size()>20)
        throw std::invalid_argument("请提供 1 至 20 年的每股分红数组");
    std::vector<double> dividends;
    double discount=1,annuity=0,dividend_pv=0;
    for(const auto& value:years){
        dividends.push_back(number(value,"每股分红",0,1e9));
        discount/=1+rate;
        annuity+=discount;
        dividend_pv+=dividends.back()*discount;
    }
    auto scenario=[&](Changes change)->json{
        const double adjusted_eps=terminal_eps*(1+change.eps/100);
        const double adjusted_pe=pe*(1+change.pe/100);
        const double terminal=adjusted_eps*adjusted_pe;
        auto payouts=dividends;
        for(auto& d:payouts)d*=1+change.dividend/100;
        const double income_pv=dividend_pv*(1+change.dividend/100);
        const double terminal_pv=terminal*discount;
        const double total=present_value(payouts,terminal,1+rate);
        const double current_margin=total>0?100*residual(total,price)/total:0;
        return {{"terminal_price",terminal},{"dividend_pv",income_pv},
                {"terminal_pv",terminal_pv},{"max_price",total},{"buy_price",total*(1-margin)},
                {"terminal_eps",adjusted_eps},{"pe",adjusted_pe},{"dividends",payouts},
                {"margin_pct",total>0&&std::isfinite(current_margin)?json(current_margin):json(nullptr)},
                {"terminal_weight_pct",terminal_pv+income_pv>0?json(100*(terminal_pv/(terminal_pv+income_pv))):json(nullptr)},
                {"review_price",present_value(payouts,terminal,1+review/100)},
                {"exit_price",present_value(payouts,terminal,1+exit_rate/100)},
                {"irr_pct",irr_pct(price,payouts,terminal)}};
    };

    // 基准需留足安全边际，悲观情景只检验目标年化回报，避免重复扣减安全边际。
    const auto base_case=scenario({0,0,0});
    const auto bear_case=scenario(bear);
    const double base_limit=base_case.at("buy_price").get<double>();
    const double bear_limit=bear_case.at("max_price").get<double>();
    const double required_value=price/(1-margin);
    const double min_terminal=std::max(0.,residual(required_value,dividend_pv))/discount;
    const double min_eps=min_terminal/pe;
    json discipline={{"ceiling",std::min(base_limit,bear_limit)},{"base_ok",price<=base_limit},
                     {"bear_ok",price<=bear_limit},{"required_value",required_value},
                     {"terminal_price",min_terminal},{"terminal_eps",min_eps},{"pe",min_terminal/terminal_eps},
                     {"eps_room_pct",100*(1-min_eps/terminal_eps)},
                     {"revenue_yi",nullptr},{"parent_margin_pct",nullptr}};
    // 元/股 × 亿股 = 亿元。固定其中一个经营假设，独立反推另一个。
    if(shares&&net_margin)discipline["revenue_yi"]=min_eps*(*shares)*100/(*net_margin);
    if(shares&&revenue)discipline["parent_margin_pct"]=min_eps*(*shares)*100/(*revenue);

    // 单独改变 EPS、PE，保持现金股息路径不变。
    auto sensitivity=json::array();
    for(int e=-20;e<=20;e+=10){
        for(int p=-20;p<=20;p+=10){
            const double adjusted_eps=terminal_eps*(1+e/100.);
            const double adjusted_pe=pe*(1+p/100.);
            const double terminal=adjusted_eps*adjusted_pe;
            const double total=present_value(dividends,terminal,1+rate);
            sensitivity.push_back({{"eps_pct",e},{"pe_pct",p},{"terminal_eps",adjusted_eps},{"pe",adjusted_pe},
                                   {"max_price",total},{"buy_price",total*(1-margin)},
                                   {"irr_pct",irr_pct(price,dividends,terminal)}});
        }
    }
    auto ladder=json::array();
    for(double r:std::set<double>{0,3,6,8,10,12,15,20,required,review,exit_rate})
        ladder.push_back({{"rate_pct",r},{"price",present_value(dividends,terminal_eps*pe,1+r/100)}});

    json reverse={{"terminal_price",nullptr},{"terminal_eps",nullptr},{"growth_pct",nullptr},
                  {"pe",nullptr},{"level_dividend",nullptr}};
    std::string reason;
    const double implied_price=residual(price,dividend_pv)/discount;
    if(implied_price<0){
        reason="股息现值已超过现价，无法反推出非负的末年股价、每股收益和市盈率。";
    }else{
        const double implied_eps=implied_price/pe;
        reverse["terminal_price"]=implied_price;
        reverse["terminal_eps"]=implied_eps;
        reverse["pe"]=implied_price/terminal_eps;
        if(eps>0)reverse["growth_pct"]=(std::pow(implied_eps/eps,1.0/dividends.size())-1)*100;
        else reason="基期每股收益缺失或非正，无法计算盈利复合增速。";
    }
    // 反推等额股息仅固定输入的末年 EPS 和 PE，独立于上面的末年股价反推。
    const double level=residual(price,terminal_eps*pe*discount)/annuity;
    if(level<0)reason+="末年股价现值已超过现价，无法反推出非负的等额年股息。";
    else reverse["level_dividend"]=level;
    reverse["reason"]=reason;
    return {{"scenarios",{{"bear",bear_case},{"base",base_case},{"bull",scenario(bull)}}},
            {"discipline",discipline},{"sensitivity",sensitivity},{"ladder",ladder},{"reverse",reverse}};
}
}
