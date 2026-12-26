#include "valuation/forecast.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

using namespace cs;
namespace {
void check(bool condition,const char* message){
    if(!condition)throw std::runtime_error(message);
}
void near(const json& actual,double expected){
    if(!actual.is_number()||!std::isfinite(actual.get<double>())||
       std::abs(actual.get<double>()-expected)>1e-9*(1+std::abs(expected)))
        throw std::runtime_error("expected "+std::to_string(expected)+" got "+actual.dump());
}
void invalid(const json& input){
    try{forecast(input);}
    catch(const std::invalid_argument&){return;}
    throw std::runtime_error("accepted invalid forecast "+input.dump());
}

void test_sensitivity(const json& result){
    const auto& cells=result.at("sensitivity");
    check(cells.size()==25,"incomplete sensitivity matrix");
    int i=0;
    for(const auto& cell:cells){
        const int e=(i/5-2)*10,p=(i%5-2)*10;
        const double eps=0.9*(1+e/100.),pe=10*(1+p/100.);
        const double terminal=eps*pe;
        const double price=(3.1+terminal)/1.21;
        near(cell.at("eps_pct"),e);
        near(cell.at("pe_pct"),p);
        near(cell.at("terminal_eps"),eps);
        near(cell.at("pe"),pe);
        near(cell.at("max_price"),price);
        near(cell.at("buy_price"),price*.8);
        near(cell.at("irr_pct"),((1+std::sqrt(1+40*(2+terminal)))/20-1)*100);
        ++i;
    }
}

void test_thresholds(json input){
    input.update({{"required_pct",10.5},{"review_pct",7},{"exit_pct",1.5}});
    const auto result=forecast(input);
    const auto& ladder=result.at("ladder");
    const double rates[]={0,1.5,3,6,7,8,10,10.5,12,15,20};
    check(ladder.size()==11,"missing custom yield thresholds");
    for(int i=0;i<11;++i){
        const double factor=1+rates[i]/100;
        near(ladder.at(i).at("rate_pct"),rates[i]);
        near(ladder.at(i).at("price"),1/factor+11/(factor*factor));
    }
    const auto& base=result.at("scenarios").at("base");
    for(auto [key,index]:{std::pair{"exit_price",1},std::pair{"review_price",4},std::pair{"max_price",7}}){
        input["price"]=base.at(key);
        near(input.at("price"),ladder.at(index).at("price").get<double>());
        near(forecast(input).at("scenarios").at("base").at("irr_pct"),rates[index]);
    }
    input["required_pct"]=input["review_pct"]=input["exit_pct"]=0;
    const auto zero=forecast(input);
    check(zero.at("ladder").size()==8,"duplicate thresholds");
    near(zero.at("scenarios").at("base").at("exit_price"),12);
    near(zero.at("scenarios").at("base").at("review_price"),12);
    input.erase("review_pct");
    input.erase("exit_pct");
    input["required_pct"]=1;
    near(forecast(input).at("scenarios").at("base").at("exit_price"),12.01/1.0201);
}

void test_discipline(){
    json input={{"price",15},{"eps",2},{"terminal_eps",2.3},{"pe",12},{"dividends",std::vector<double>(5,.6)},
                {"required_pct",10},{"margin_pct",20},{"shares_yi",5},{"revenue_yi",115},{"parent_margin_pct",10}};
    auto metrics=[&]{return forecast(input).at("discipline");};
    auto d=metrics();
    near(d.at("ceiling"),12.78753189983297);
    check(d.at("base_ok")==true&&d.at("bear_ok")==false,"base only");
    near(d.at("required_value"),18.75);
    near(d.at("terminal_price"),26.5340025);
    near(d.at("terminal_eps"),2.211166875);
    near(d.at("pe"),11.53652282608696);
    near(d.at("eps_room_pct"),3.862309782608675);
    near(d.at("revenue_yi"),110.55834375);
    near(d.at("parent_margin_pct"),9.613769021739133);
    input["price"]=12.79;
    check(metrics().at("bear_ok")==false,"must compare before rounding to fen");
    input["price"]=d.at("ceiling");
    check(metrics().at("bear_ok")==true,"exact ceiling");

    input["price"]=15;
    input["margin_pct"]=30;
    input["bear"]={{"eps_pct",0},{"pe_pct",0},{"dividend_pct",0}};
    d=metrics();
    near(d.at("ceiling"),19.411900578077745*.7);
    check(d.at("base_ok")==false&&d.at("bear_ok")==true&&d.at("eps_room_pct")<0,"negative earnings room");
    input["price"]=d.at("ceiling");
    check(metrics().at("base_ok")==true,"exact base ceiling");
    input["price"]=1;
    d=metrics();
    for(auto key:{"terminal_price","terminal_eps","pe","parent_margin_pct","revenue_yi"})near(d.at(key),0);
    near(d.at("eps_room_pct"),100);

    input["price"]=15;
    input["revenue_yi"]=nullptr;
    d=metrics();
    check(d.at("parent_margin_pct").is_null()&&d.at("revenue_yi").is_number(),"missing revenue");
    input["revenue_yi"]=115;
    input.erase("parent_margin_pct");
    d=metrics();
    check(d.at("revenue_yi").is_null()&&d.at("parent_margin_pct").is_number(),"missing margin");
    input["shares_yi"]=nullptr;
    input["parent_margin_pct"]=10;
    d=metrics();
    check(d.at("revenue_yi").is_null()&&d.at("parent_margin_pct").is_null(),"missing shares");
}

void test_scenarios(json input){
    input["bear"]={{"eps_pct",-50},{"pe_pct",-25},{"dividend_pct",-20}};
    input["bull"]={{"eps_pct",0},{"pe_pct",50},{"dividend_pct",500}};
    const auto custom=forecast(input);
    const auto& bear=custom.at("scenarios").at("bear");
    near(bear.at("terminal_eps"),0.45);
    near(bear.at("pe"),7.5);
    near(bear.at("dividends").at(0),.8);
    near(bear.at("dividends").at(1),1.6);
    const double terminal=.45*7.5;
    near(bear.at("max_price"),(2.48+terminal)/1.21);
    near(bear.at("margin_pct"),100*(1-12.1/(2.48+terminal)));
    near(bear.at("terminal_weight_pct"),100*terminal/(2.48+terminal));
    near(bear.at("review_price"),.8/1.06+(1.6+terminal)/(1.06*1.06));
    near(bear.at("exit_price"),.8/1.03+(1.6+terminal)/(1.03*1.03));
    const auto& bull=custom.at("scenarios").at("bull");
    near(bull.at("max_price"),(3.1*6+13.5)/1.21);
    near(custom.at("scenarios").at("base").at("max_price"),10);
    near(custom.at("reverse").at("terminal_price"),9);
    test_sensitivity(custom);

    // 仅首年有现金回流，即使测算期更长也按实际回款年份计算。
    input["dividends"]={4,0,0};
    input["bear"]["pe_pct"]=-100;
    auto loss=forecast(input).at("scenarios").at("bear");
    near(loss.at("irr_pct"),-68);
    near(loss.at("terminal_weight_pct"),0);
    near(loss.at("max_price"),3.2/1.1);
    input["bear"]["dividend_pct"]=-100;
    loss=forecast(input).at("scenarios").at("bear");
    near(loss.at("irr_pct"),-100);
    for(auto key:{"max_price","buy_price","review_price","exit_price"})near(loss.at(key),0);
    check(loss.at("margin_pct").is_null()&&loss.at("terminal_weight_pct").is_null(),"total loss percentages");
    input["bull"]={{"eps_pct",500},{"pe_pct",500},{"dividend_pct",500}};
    input.update({{"price",1e-10},{"terminal_eps",1e9},{"pe",1e6},{"dividends",{1e9}}});
    near(forecast(input).at("scenarios").at("bull").at("irr_pct"),((3.6e16+6e9)/1e-10-1)*100);
}
}

int main()try{
    // 10 元买入，第 1 年获 1 元、第 2 年获 2 元并以 9 元卖出，年化恰为 10%。
    const json input={{"price",10},{"eps",1},{"terminal_eps",0.9},{"pe",10},
                      {"dividends",{1,2}},{"required_pct",10},{"margin_pct",20}};
    const auto result=forecast(input);
    const auto& scenarios=result.at("scenarios");
    const auto& base=scenarios.at("base");
    near(base.at("terminal_price"),9);
    near(base.at("dividend_pv"),3.1/1.21);
    near(base.at("terminal_pv"),9/1.21);
    near(base.at("max_price"),10);
    near(base.at("buy_price"),8);
    near(base.at("irr_pct"),10);
    near(base.at("margin_pct"),0);
    near(base.at("terminal_weight_pct"),9/12.1*100);
    check(result.at("ladder").size()==8,"default thresholds should be deduplicated");
    test_sensitivity(result);
    test_thresholds(input);
    test_scenarios(input);
    test_discipline();
    near(scenarios.at("bear").at("max_price"),8.24/1.21);
    near(scenarios.at("bull").at("max_price"),16.68/1.21);
    // 以二次方程的正根独立校验股息与终值同时变化时的 IRR。
    near(scenarios.at("bear").at("irr_pct"),-10.116357785664432);
    near(scenarios.at("bull").at("irr_pct"),30.08061895396881);
    const auto& reverse=result.at("reverse");
    near(reverse.at("terminal_price"),9);
    near(reverse.at("terminal_eps"),0.9);
    near(reverse.at("pe"),10);
    near(reverse.at("growth_pct"),(std::sqrt(0.9)-1)*100);
    near(reverse.at("level_dividend"),3.1/2.1);
    check(reverse.at("reason")=="","unexpected warning");

    auto x=input;
    x["price"]=20;
    x["required_pct"]=0;
    x["eps"]=nullptr;
    auto r=forecast(x).at("reverse");
    near(r.at("terminal_price"),17);
    near(r.at("terminal_eps"),1.7);
    near(r.at("pe"),17/0.9);
    near(r.at("level_dividend"),5.5);
    check(r.at("growth_pct").is_null()&&r.at("reason")!="","missing EPS");
    x["eps"]=-1;
    check(forecast(x).at("reverse").at("growth_pct").is_null(),"negative EPS");

    x["dividends"]={0};
    x["margin_pct"]=0;
    auto one=forecast(x);
    near(one.at("scenarios").at("base").at("irr_pct"),-55);
    near(one.at("scenarios").at("bear").at("irr_pct"),-71.2);
    near(one.at("scenarios").at("bull").at("irr_pct"),-35.2);
    near(one.at("scenarios").at("base").at("buy_price"),9);
    x["price"]=1;
    x["eps"]=1;
    one=forecast(x);
    near(one.at("scenarios").at("base").at("irr_pct"),800);
    near(one.at("reverse").at("terminal_price"),1);
    check(one.at("reverse").at("level_dividend").is_null()&&one.at("reverse").at("reason")!="",
          "negative implied dividend");

    x["price"]=10;
    x["dividends"]={11};
    r=forecast(x).at("reverse");
    for(auto key:{"terminal_price","terminal_eps","pe","growth_pct"})
        check(r.at(key).is_null(),"negative implied terminal price");
    near(r.at("level_dividend"),1);
    check(r.at("reason")!="","missing explanation");
    x["required_pct"]=10;
    near(forecast(x).at("reverse").at("terminal_price"),0);

    x["dividends"]=std::vector<double>(20,0);
    x["required_pct"]=100;
    x["margin_pct"]=99;
    auto longest=forecast(x).at("scenarios").at("base");
    near(longest.at("buy_price"),0.09/1048576);
    near(longest.at("irr_pct"),(std::pow(0.9,1.0/20)-1)*100);

    invalid(json::array());
    for(auto key:{"price","terminal_eps","pe","required_pct","margin_pct","dividends"}){
        auto missing=input;
        missing.erase(key);
        invalid(missing);
    }
    auto reject=[&](const char* key,const json& value){
        auto bad=input;
        bad[key]=value;
        invalid(bad);
    };
    for(auto key:{"price","terminal_eps","pe"}){
        reject(key,0);
        reject(key,-1);
        reject(key,1e30);
    }
    reject("price","10");
    for(auto key:{"shares_yi","parent_margin_pct","revenue_yi"}){
        reject(key,"5");
        reject(key,0);
        reject(key,1e-11);
        reject(key,1e10);
    }
    reject("parent_margin_pct",100.01);
    reject("eps",false);
    reject("eps",std::numeric_limits<double>::infinity());
    reject("margin_pct",99.1);
    reject("margin_pct",-0.1);
    reject("required_pct",100.1);
    reject("required_pct",-1);
    reject("review_pct",11);
    reject("review_pct",-1);
    reject("exit_pct",7);
    reject("exit_pct",-1);
    reject("exit_pct",nullptr);
    reject("bear","-50");
    reject("bull",{{"eps_pct",0},{"pe_pct",0}});
    for(auto key:{"eps_pct","pe_pct","dividend_pct"}){
        json invalid_change={{"eps_pct",0},{"pe_pct",0},{"dividend_pct",0}};
        invalid_change[key]=1;
        reject("bear",invalid_change);
        invalid_change[key]=-101;
        reject("bear",invalid_change);
        invalid_change[key]=-1;
        reject("bull",invalid_change);
        invalid_change[key]=501;
        reject("bull",invalid_change);
    }
    reject("dividends",json::array());
    reject("dividends",std::vector<double>(21,0));
    reject("dividends",{1,-1});
    reject("dividends",{1,nullptr});
    reject("dividends",{std::numeric_limits<double>::quiet_NaN()});
    std::cout<<"Forecast, IRR, reverse valuation and input validation passed\n";
}catch(const std::exception& e){
    std::cerr<<e.what()<<'\n';
    return 1;
}
