#include "valuation/fiscal_math.hpp"
#include "research/industry.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

using namespace cs;
namespace {
void check(bool ok,const char* why){
    if(!ok)throw std::runtime_error(why);
}
void near(const json& n,double expected){
    if(!n.is_number()||!std::isfinite(n.get<double>())||
       std::abs(n.get<double>()-expected)>1e-10*(1+std::abs(expected)))
        throw std::runtime_error("expected "+std::to_string(expected)+", got "+n.dump());
}
template<class Test> void invalid(Test test){
    try{test();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("invalid fiscal input was accepted");
}
json context(const std::string& code="000001",const std::string& period="2025-09-30"){
    json actual={{"revenue",60},{"net_profit",9},{"profit",8},{"eps",.8}};
    if(code=="600900")actual={{"revenue",640},{"net_profit",250},{"profit",240},{"eps",nullptr}};
    if(code=="601600")actual={{"revenue",1550},{"net_profit",120},{"profit",85},{"eps",nullptr}};
    return {{"code",code},{"date","2025-11-03"},{"period",period},{"target_year",2025},
            {"share_class","A"},{"actual",actual},{"close",9.5}};
}
json draft(const json& x){return {{"scenarios",{{"base",x}}}};}
json base(const json& c,const json& x){
    return fiscal_calculate(c,draft(x)).at("scenarios").at("base");
}
json industry(const std::string& code,int mode){
    json x={{"method","industry"},{"mode",mode}};
    for(const auto& field:industry_fields(code,mode)){
        const std::string k=field.at("key");
        if(!k.starts_with("ytd_")&&k!="payout_pct")x[k]=field.at("example");
    }
    return x;
}
void hydro(){
    auto x=industry("600900",2);
    const auto c=context("600900"),prior=c.at("actual");
    auto r=base(c,x);
    // 524.91348 × 0.28 + 15 = 161.9757744；税前扣除营业成本 80、费用净额 17。
    near(r.at("operations").at("inflow"),640);
    near(r.at("revenue"),801.9757744);
    near(r.at("profit"),289.98061952);
    near(r.at("eps"),289.98061952/245);
    x["rainfall"]=135;
    auto dry=base(c,x);
    near(dry.at("operations").at("inflow"),586);
    near(dry.at("profit"),280.2123834368);
    near(dry.at("eps"),280.2123834368/245);
    check(c.at("actual")==prior&&dry.at("profit")<r.at("profit"),"rainfall mutated YTD");
    x["known_months"]=1;
    x["known_power"]=123;
    auto mixed=base(c,x);
    near(mixed.at("operations").at("estimated_months"),2);
    near(mixed.at("operations").at("inflow"),586);
    near(mixed.at("revenue"),dry.at("revenue").get<double>()+123*.28);
    near(mixed.at("remaining").at("cost"),80);
    x["known_months"]=2;
    invalid([&]{base(c,x);}); // 十一月尚未结束
    x["known_months"]=3;
    auto year_end=c;
    year_end["date"]="2025-12-31";
    invalid([&]{base(year_end,x);}); // 全部月份已知，不能再估降水
    x=industry("600900",0);
    x.update({{"known_months",3},{"known_power",520}});
    invalid([&]{base(year_end,x);});
    x.erase("power");
    near(base(year_end,x).at("remaining").at("revenue"),160.6);

    const auto fy=context("600900","2024-12-31");
    x=industry("600900",0);
    x.update({{"power",1000},{"prior_price",.27},{"prior_volume",900},{"prior_cost",71},
              {"prior_one_off",10},{"one_off",-4}});
    auto before=base(fy,x);
    x["tariff"]=.29;
    auto after=base(fy,x);
    near(before.at("revenue"),295);
    near(after.at("revenue"),305);
    near(after.at("profit"),(305-80-17)*.8-2);
    near(after.at("profit").get<double>()-before.at("profit").get<double>(),8);
    const auto& b=after.at("bridge");
    near(b.at("volume_effect"),27);
    near(b.at("price_effect"),20);
    near(b.at("cost_change"),9);
    near(b.at("sustainable_profit"),230);
    near(b.at("one_off_change"),-14);
    near(b.at("recurring_change"),after.at("profit").get<double>()+4-230);
    check(b.at("prior")==prior,"annual base changed");
}
void aluminum(){
    const auto q3=context("601600");
    for(int mode=0;mode<=2;++mode){
        auto x=industry("601600",mode);
        if(mode!=0)x["price"]=1; // 其他标签页旧输入不得重复计价
        if(mode!=1)x["shfe_price"]=888888;
        if(mode!=2)x["lme_price"]=999999;
        auto r=base(q3,x);
        near(r.at("operations").at("realized_price"),20000);
        near(r.at("remaining").at("revenue"),241);
        near(r.at("remaining").at("cost"),164.43);
        near(r.at("profit"),129.056);
        near(r.at("eps"),129.056/170);
        x.update({{"known_months",1},{"known_volume",30},{"volume",70}});
        auto split=base(q3,x);
        near(split.at("profit"),129.056);
        near(split.at("operations").at("estimated_volume"),70);
        near(split.at("operations").at("volume"),100);
        x["volume"]=-1;
        invalid([&]{base(q3,x);}); // 即使加上已知量后大于零也不能录负销量
    }
    const auto fy=context("601600","2024-12-31");
    auto x=industry("601600",0);
    x.update({{"prior_price",20000},{"prior_volume",100}});
    const auto before=base(fy,x);
    near(before.at("profit"),44.056);
    x["price"]=21000;
    const auto price=base(fy,x);
    near(price.at("revenue"),251);
    near(price.at("bridge").at("price_effect"),10);
    near(price.at("remaining").at("cost"),164.43);
    near(price.at("profit"),52.056);
    x["power_price"]=.5;
    const auto power=base(fy,x);
    near(power.at("revenue"),251);
    near(power.at("remaining").at("cost"),164.43+13.5);
    near(power.at("remaining").at("gross"),73.07);
    near(power.at("profit"),41.256);
}
json margin(){
    return {{"method","margin"},{"revenue",20},{"net_margin",10},{"parent_margin",11},
            {"shares_yi",10},{"preference",0}};
}
void windows(){
    const auto x=margin();
    for(auto [period,months]:{std::pair{"2025-03-31",9},std::pair{"2025-06-30",6},
                               std::pair{"2025-09-30",3},std::pair{"2024-12-31",12}}){
        auto c=context("000001",period);
        auto r=fiscal_calculate(c,draft(x));
        near(r.at("months"),months);
        const auto& annual=r.at("scenarios").at("base");
        near(annual.at("revenue"),months==12?20:80);
        near(annual.at("profit"),months==12?2.2:10.2);
        near(annual.at("parent_margin"),months==12?11:12.75);
        near(annual.at("net_margin"),months==12?10:13.75);
        c["target_year"]=2026;
        invalid([&]{base(c,x);});
    }
    auto c=context(),d=margin();
    c["actual"]["net_profit"]=nullptr;
    near(base(c,d).at("profit"),10.2);
    check(base(c,d).at("net_profit").is_null(),"missing YTD treated as zero");
    c["actual"]["profit"]=nullptr;
    check(base(c,d).at("profit").is_null(),"missing parent profit fabricated");
    c=context();
    d["shares_yi"]=nullptr;
    const auto missing=base(c,d);
    near(missing.at("profit"),10.2);
    check(missing.at("eps").is_null()&&missing.at("dps").is_null(),"fictional per-share data");
    d=margin();
    d.erase("preference");
    check(base(c,d).at("eps").is_null(),"missing allocation treated as zero");
    d=margin();
    d["share_changes"]=json::array({{{"date","2025-07-01"},{"delta",3}},
                                     {{"date","2025-12-31"},{"delta",-1}}});
    d["preference"]=.2;
    near(base(c,d).at("eps"),10/(10+(3*184-1)/365.));
    c["period"]="2024-09-30";
    c["target_year"]=2024;
    invalid([&]{base(c,d);});
    d["share_changes"]=json::array({{{"date","2024-07-02"},{"delta",4}}});
    near(base(c,d).at("weighted_shares"),12);
    d["share_changes"][0]["delta"]=-11;
    invalid([&]{base(c,d);});
    d=margin();
    d["method"]="industry";
    d["mode"]=0;
    invalid([&]{base(c,d);});
    c["period"]="2024-09-31";
    invalid([&]{base(c,margin());});
}
void detail(){
    json x={{"method","detail"},{"revenue",20},{"cost",11},{"expenses",3},{"finance",2},
            {"other",1},{"tax_pct",20},{"tax_adjustment",.5},{"minority",-1.5},
            {"shares_yi",10},{"preference",0},{"parent_margin",99}};
    auto c=context();
    const auto r=base(c,x);
    near(r.at("remaining").at("pretax"),5);
    near(r.at("net_profit"),12.5);
    near(r.at("profit"),13);
    near(r.at("eps"),1.3);
    x["cost"]=41;
    auto loss=base(c,x);
    near(loss.at("remaining").at("tax"),.5);
    near(loss.at("profit"),-16);
    near(loss.at("eps"),-1.6);
    auto p=fiscal_prices(c,fiscal_calculate(c,draft(x)),{{"pe",{{"base",10}}}});
    check(p.at("target_price").is_null(),"loss priced with PE");
    auto override_loss=x;
    override_loss.update({{"eps_override",1},{"eps_reason","亏损情形核对"}});
    p=fiscal_prices(c,fiscal_calculate(c,draft(override_loss)),{{"pe",{{"base",10}}}});
    check(p.at("target_price").is_null(),"EPS override bypassed loss restriction");
    x["revenue"]=-60;
    auto zero=base(c,x);
    check(zero.at("net_margin").is_null()&&zero.at("parent_margin").is_null(),"nonpositive revenue ratio");
    x["tax_pct"]=101;
    invalid([&]{base(c,x);});
    x["tax_pct"]=std::numeric_limits<double>::infinity();
    invalid([&]{base(c,x);});
    x["tax_pct"]=nullptr;
    check(base(c,x).at("profit").is_null(),"absent tax silently ignored");
}
json event(const std::string& id,double amount,double shares){
    return {{"id",id},{"year",2025},{"status","forecast"},{"share_class","A"},{"amount",amount},
            {"shares_yi",shares},{"ex_date","2026-11-02"},{"pay_date","2026-11-03"}};
}
json terms(){
    return {{"target_date","2026-11-03"},{"pe",{{"base",10},{"bear",9}}},{"return_pct",10},
            {"reduce_pct",6},{"exit_pct",3},{"safety_pct",20},{"ex_dividend",true}};
}
void batches(){
    auto c=context("601600"),x=margin();
    auto mid=event("mid",1,10),final=event("final",0,8),other=event("final",1,5);
    mid.update({{"status","paid"},{"ex_date","2025-09-01"},{"pay_date","2025-09-05"}});
    final.erase("amount");
    other["share_class"]="H";
    x.update({{"dividend_total",3},{"dividends",json::array({mid,final})},{"all_classes",true},
              {"operating_cash",12},{"capex",5},{"debt_due",4},{"historical_payout",30}});
    auto r=base(c,x);
    near(r.at("cash"),3);
    near(r.at("dividends").at(1).at("amount"),2);
    near(r.at("dps"),.1+.25);
    check(r.at("company_cash").is_null(),"A only inflated to group amount");
    x["dividends"].push_back(other);
    r=base(c,x);
    near(r.at("company_cash"),4);
    near(r.at("dps"),.35);
    near(r.at("cash_review").at("surplus"),-1);
    near(r.at("cash_review").at("payout_delta"),400/87.2-30);
    auto reported=c;
    reported["cards"]=json::array({{{"status","verified"},{"event",{{"id","mid"},{"year",2025},
        {"cash_a",1e8},{"base_a",10e8},{"paid","2025-09-05"},{"ex","2025-09-01"}}}}});
    near(base(reported,x).at("dps"),.35);
    auto omit=margin();
    omit["dividend_total"]=0;
    check(base(reported,omit).at("cash").is_null(),"omitted interim distribution accepted");
    check(fiscal_prices(reported,fiscal_calculate(reported,draft(omit)),terms()).at("base_price").is_null(),
          "omitted distribution reached pricing");
    auto moved=x;
    moved["dividends"][0]["ex_date"]="2025-09-02";
    check(base(reported,moved).at("dividend_conflict")==true,"changed disclosed dividend date accepted");
    auto dual=context("600001");
    dual["whole"]=json::object();
    auto only_a=x;
    only_a["dividends"].erase(2);
    check(base(dual,only_a).at("company_cash").is_null(),"other dual-listed firm inflated A amount");
    auto p=fiscal_prices(c,fiscal_calculate(c,draft(x)),terms());
    auto s=p.at("scenarios").at("base");
    check(s.at("flows").size()==2&&!s.at("flows").at(0).at("included").get<bool>(),"included unrelated dividend");
    near(s.at("dividend_pv"),.25/1.1);
    x["dividend_total"]=.5;
    auto conflict=base(c,x);
    check(conflict.at("dividend_conflict")==true&&conflict.at("dps").is_null(),"dividend excess");
    check(fiscal_prices(c,fiscal_calculate(c,draft(x)),terms()).at("base_price").is_null(),"priced conflict");
    x["dividend_total"]=3;
    x["dividends"].push_back(mid);
    invalid([&]{base(c,x);});
    x["dividends"]=json::array({mid,final});
    x["dividends"][1]["year"]=2024;
    invalid([&]{base(c,x);});
    x["dividends"][1]["year"]=2025;
    x["dividends"][1].erase("shares_yi");
    check(base(c,x).at("dps").is_null(),"EPS shares used for DPS");
    x["dividends"]=json::array();
    check(base(c,x).at("dps").is_null(),"annual cash treated as per share");
    x["dividend_total"]=0;
    near(base(c,x).at("dps"),0);
}
void audit(){
    auto c=context(),x=margin();
    x["parent_margin"]=12;
    auto initial=base(c,x);
    near(initial.at("profit"),10.4);
    near(initial.at("eps"),1.04);
    x["parent_margin"]=11;
    auto revised=fiscal_calculate(c,draft(x));
    const auto& r=revised.at("scenarios").at("base");
    near(r.at("profit"),10.2);
    near(r.at("eps"),1.02);
    near(fiscal_prices(c,revised,{{"pe",{{"base",12}}}}).at("target_price"),12.24);
    auto trial=fiscal_prices(c,revised,terms());
    near(trial.at("target_price"),10.2);
    check(trial.at("base_price").is_null(),"missing dividend evidence treated as zero");
    x["eps_override"]=1.1;
    invalid([&]{base(c,x);});
    x["eps_reason"]="假设手工调整，用于公式复核";
    auto adjusted=base(c,x);
    near(adjusted.at("eps_formula"),1.02);
    near(adjusted.at("eps_delta"),.08);
    near(adjusted.at("eps"),1.1);
    near(adjusted.at("profit"),10.2);
    near(c.at("actual").at("profit"),8);
    x["parent_margin"]=12;
    near(base(c,x).at("eps_delta"),.06);
    x["eps_override"]=0;
    near(base(c,x).at("eps"),0);
}
void prices(){
    auto c=context(),x=margin(),p=terms();
    x["dividends"]=json::array({event("one",2.5,10)});
    auto d=draft(x);
    x["parent_margin"]=5;
    x["dividends"][0]["amount"]=1.5;
    d["scenarios"]["bear"]=x;
    d["scenarios"]["bull"]=margin();
    auto calc=[&]{return fiscal_prices(c,fiscal_calculate(c,d),p);};
    const auto result=calc();
    near(result.at("days"),365);
    near(result.at("target_price"),10.2);
    near(result.at("base_price"),7.6);
    near(result.at("bear_price"),7.5);
    near(result.at("buy_limit"),7.5);
    const auto& sensitivity=result.at("scenarios").at("base").at("sensitivity");
    near(sensitivity.at("eps_cent"),.1/1.1*.8);
    near(sensitivity.at("pe_turn"),1.02/1.1*.8);
    near(sensitivity.at("dividend_pct"),.0025/1.1*.8);
    near(result.at("reduce_price"),10.45/1.06);
    near(result.at("exit_price"),10.45/1.03);
    near(result.at("irr_pct"),10);
    near(result.at("discount_pct"),0);
    d["scenarios"].erase("bear");
    check(calc().at("buy_limit").is_null(),"one scenario passed a two-scenario limit");
    c["close"]=nullptr;
    check(calc().at("irr_pct").is_null()&&calc().at("discount_pct").is_null(),"stale close used");
    p["target_date"]="2026-02-01";
    auto& cash=d["scenarios"]["base"]["dividends"][0];
    cash.update({{"ex_date","2025-11-02"},{"pay_date","2025-11-05"},{"status","announced"},{"entitled",true}});
    const auto short_term=calc();
    near(short_term.at("days"),90);
    near(short_term.at("scenarios").at("base").at("pv"),10.2/std::pow(1.1,90./365));
    cash["ex_date"]="2025-11-03";
    near(calc().at("scenarios").at("base").at("dividend_pv"),0);
    cash["ex_date"]="2026-02-01";
    cash["pay_date"]="2026-11-03";
    const auto late=calc().at("scenarios").at("base");
    near(late.at("pv"),10.2/std::pow(1.1,90./365)+.25/1.1);
    check(late.at("flows").at(0).at("receivable")==true,"post-sale receivable lost");
    cash["ex_date"]="2026-02-02";
    near(calc().at("scenarios").at("base").at("dividend_pv"),0);
    cash.erase("ex_date");
    near(calc().at("scenarios").at("base").at("dividend_pv"),.25/1.1);
    cash.erase("entitled");
    check(calc().at("base_price").is_null(),"unknown rights assumed");
    cash["entitled"]=false;
    near(calc().at("scenarios").at("base").at("dividend_pv"),0);
    cash["entitled"]=true;
    cash.erase("pay_date");
    check(calc().at("base_price").is_null(),"unknown receipt date filled");
    cash["pay_date"]="2025-12-01";
    cash["ex_date"]="2025-12-03";
    invalid([&]{calc();});
    cash["ex_date"]="2025-11-23";
    p["ex_dividend"]=false;
    check(calc().at("base_price").is_null(),"cum-dividend price used twice");
    p=terms();
    for(const auto& [k,v]:json::object_t{{"target_date","2025-11-03"},{"safety_pct",100},
            {"return_pct",5},{"reduce_pct",2},{"exit_pct",-1},{"pe",{{"base",0}}}}){
        p=terms();
        p[k]=v;
        invalid([&]{calc();});
    }
    const auto original=fiscal_calculate(c,d);
    c["share_class"]="H";
    invalid([&]{fiscal_prices(c,original,terms());});
    c.update({{"share_class","A"},{"release_id","batch-1"},{"listed","2000-01-01"},{"snapshot_id","v1"}});
    const auto linked=fiscal_calculate(c,d);
    for(auto key:{"release_id","listed","snapshot_id"}){
        auto mismatch=c;
        mismatch[key]="other";
        invalid([&]{fiscal_prices(mismatch,linked,terms());});
        mismatch.erase(key);
        invalid([&]{fiscal_prices(mismatch,linked,terms());});
    }
}
}
int main()try{
    hydro();
    aluminum();
    windows();
    detail();
    batches();
    audit();
    prices();
    std::cout<<"Fiscal year industry cases, evidence gaps, EPS, DPS and dated flows passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
