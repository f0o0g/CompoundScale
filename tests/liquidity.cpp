#include "valuation/liquidity.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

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
    try{liquidity(input);}
    catch(const std::invalid_argument&){return;}
    throw std::runtime_error("accepted invalid liquidity input "+input.dump());
}
json month(double principal=0,double interest=0,double capex=0,double ocf=0){
    return {{"principal",principal},{"interest",interest},{"capex",capex},{"ocf",ocf}};
}
json plan(double cash,int count,const json& row=month()){
    return {{"cash",cash},{"months",std::vector<json>(count,row)}};
}
}

int main()try{
    // 第 2 月首次短缺，第 3、5 月并列最大，之后能靠经营净流入补足。
    auto input=plan(5,12);
    auto& months=input["months"];
    months[0]=month(3,0.5,1,1.5);
    months[1]=month(1,0.5,0.5,-1);
    months[2]=month(2,0,1,1);
    months[3]=month(0,0,0,5);
    months[4]=month(5);
    months[11]=month(0,0,0,4);
    const auto result=liquidity(input);
    const auto& rows=result.at("rows");
    check(rows.size()==12,"12-month schedule");
    const double flows[]={-3,-3,-2,5,-5,0,0,0,0,0,0,4};
    const double balances[]={2,-1,-3,2,-3,-3,-3,-3,-3,-3,-3,1};
    const double gaps[]={0,1,3,0,3,3,3,3,3,3,3,0};
    for(int i=0;i<12;++i){
        const auto& row=rows.at(i);
        check(row.at("month")==i+1,"month number");
        near(row.at("net_flow"),flows[i]);
        near(row.at("balance"),balances[i]);
        near(row.at("gap"),gaps[i]);
    }
    check(result.at("first_gap")==2&&result.at("peak_month")==3,"first gap and peak");
    near(result.at("peak_gap"),3);
    near(result.at("ending_cash"),1);
    near(result.at("total_principal"),11);
    near(result.at("total_interest"),1);
    near(result.at("total_capex"),2.5);
    near(result.at("total_ocf"),10.5);

    const auto loss=liquidity(plan(0,24,month(0,0,0,-0.25)));
    check(loss.at("rows").size()==24&&loss.at("first_gap")==1,"operating loss");
    check(loss.at("peak_month")==24,"last month peak");
    near(loss.at("peak_gap"),6);
    near(loss.at("ending_cash"),-6);
    near(loss.at("total_ocf"),-6);

    // 收支正好相抵，包括逐月累计和单月计算产生的浮点尾差。
    const auto covered=liquidity(plan(3.6,36,month(0.1)));
    check(covered.at("rows").size()==36&&covered.at("ending_cash")==0,"break even");
    check(covered.at("first_gap").is_null()&&covered.at("peak_month").is_null()&&
          covered.at("peak_gap")==0,"no gap");
    const auto flat=liquidity(plan(0,12,month(0.1,0.2,0,0.3)));
    for(const auto& row:flat.at("rows"))
        check(row.at("net_flow")==0&&row.at("balance")==0&&row.at("gap")==0,"decimal residual");
    auto tied=plan(0,12);
    tied["months"][0]=month(0.3);
    tied["months"][1]=month(0,0,0,0.3);
    tied["months"][2]=month(0.1,0.2);
    check(liquidity(tied).at("peak_month")==1,"decimal tie");

    auto tiny=plan(0,12);
    tiny["months"][0]=month(1e9,0,0,1e9);
    tiny["months"][1]=month(1e-8);
    const auto small=liquidity(tiny);
    check(small.at("first_gap")==2&&small.at("peak_month")==2,"small real gap");
    near(small.at("peak_gap"),1e-8);

    invalid(json::array());
    invalid(json::object());
    invalid({{"cash",0}});
    invalid({{"months",months}});
    invalid({{"cash",0},{"months",json::object()}});
    for(int n:{0,1,11,13,23,25,35,37})invalid(plan(0,n));
    auto bad=input;
    bad["months"][11]=nullptr;
    invalid(bad);
    const json bad_values[]={nullptr,true,"1",json::array(),json::object(),1e10,
                             std::numeric_limits<double>::infinity(),
                             std::numeric_limits<double>::quiet_NaN()};
    for(auto key:{"cash","principal","interest","capex","ocf"}){
        auto x=input;
        auto& obj=std::string(key)=="cash"?x:x["months"][11];
        obj.erase(key);
        invalid(x);
        for(const auto& value:bad_values){
            obj[key]=value;
            invalid(x);
        }
        obj[key]=std::string(key)=="ocf"?-1e10:-0.01;
        invalid(x);
    }
    std::cout<<"Liquidity scenarios, cash gaps and input validation passed\n";
}catch(const std::exception& e){
    std::cerr<<e.what()<<'\n';
    return 1;
}
