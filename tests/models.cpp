#include "valuation/models.hpp"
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
    try{models(input);}
    catch(const std::invalid_argument&){return;}
    throw std::runtime_error("accepted invalid model "+input.dump());
}
}

int main()try{
    const json methods={
        {"yield",{{"dps",1},{"yield_pct",5}}},
        {"pe",{{"eps",2},{"pe",7.5}}},
        {"pb",{{"bvps",8},{"roe_pct",15},{"growth_pct",3}}},
        {"justified",{{"eps",2},{"payout_pct",80},{"growth_pct",3}}},
        {"ddm",{{"flows",{0,1.5,3}},{"growth_pct",2}}},
        {"fcfe",{{"flows",{-1,2}},{"growth_pct",0}}}
    };
    const json input={{"price",15},{"required_pct",10},{"margin_pct",20},{"models",methods}};
    const auto result=models(input).at("models");
    check(result.size()==6,"six models");
    const auto& yield=result.at("yield");
    near(yield.at("value"),20);
    near(yield.at("buy_price"),16);
    near(yield.at("margin_pct"),25);
    check(yield.at("multiple").is_null(),"yield should not have a multiple");
    const auto& pe=result.at("pe");
    near(pe.at("value"),15);
    near(pe.at("multiple"),7.5);
    near(pe.at("margin_pct"),0);
    const auto& pb=result.at("pb");
    near(pb.at("multiple"),12./7);
    near(pb.at("value"),96./7);
    near(pb.at("margin_pct"),-9.375);
    const auto& justified=result.at("justified");
    near(justified.at("multiple"),.8*1.03/.07);
    near(justified.at("value"),2*.8*1.03/.07);
    for(auto key:{"yield","pe","pb","justified"})
        for(auto field:{"explicit_pv","terminal_pv","terminal_value"})
            check(result.at(key).at(field).is_null(),"unexpected DCF field");

    // 第四年开始进入稳定期，第三年每股 3 元已在显式期内计入。
    const auto& ddm=result.at("ddm");
    near(ddm.at("explicit_pv"),1.5/1.21+3/1.331);
    near(ddm.at("terminal_value"),38.25);
    near(ddm.at("terminal_pv"),38.25/1.331);
    near(ddm.at("value"),1.5/1.21+41.25/1.331);
    check(ddm.at("multiple").is_null(),"DDM multiple");
    // 首年投入 1 元，从第二年起每年收到 2 元，不额外加回股息。
    const auto& fcfe=result.at("fcfe");
    near(fcfe.at("explicit_pv"),.9/1.21);
    near(fcfe.at("terminal_value"),20);
    near(fcfe.at("terminal_pv"),20/1.21);
    near(fcfe.at("value"),19/1.1);
    near(fcfe.at("buy_price"),.8*19/1.1);
    check(fcfe.at("multiple").is_null(),"FCFE multiple");
    for(const auto& [key,params]:methods.items()){
        auto single=input;
        single["models"]={{key,params}};
        const auto one=models(single).at("models");
        check(one.size()==1&&one.at(key)==result.at(key),"subset model interference");
    }

    auto x=input;
    x["models"]={{"ddm",{{"flows",{2}},{"growth_pct",-5}}}};
    x["required_pct"]=0;
    x["margin_pct"]=99;
    const auto declining=models(x).at("models").at("ddm");
    near(declining.at("terminal_value"),38);
    near(declining.at("value"),40);
    near(declining.at("buy_price"),.4);
    x["models"]["ddm"]={{"flows",std::vector<double>(20,1)},{"growth_pct",0}};
    x["required_pct"]=10;
    x["margin_pct"]=0;
    near(models(x).at("models").at("ddm").at("buy_price"),10);

    invalid(json::array());
    for(const auto& [key,value]:input.items()){
        x=input;
        x.erase(key);
        invalid(x);
    }
    for(auto item:{json::array(),json::object(),json{{"unknown",json::object()}},json{{"pb",false}}}){
        x=input;
        x["models"]=item;
        invalid(x);
    }
    auto reject=[&](const char* key,const json& bad){
        auto copy=input;
        copy[key]=bad;
        invalid(copy);
    };
    reject("price",0);
    reject("price",std::numeric_limits<double>::infinity());
    reject("margin_pct",-1);
    reject("margin_pct",100);
    reject("required_pct",-1);
    reject("required_pct",101);
    for(const auto& [method,params]:methods.items()){
        for(const auto& [key,value]:params.items()){
            x=input;
            x["models"][method].erase(key);
            invalid(x);
        }
    }
    auto rejectField=[&](const char* method,const char* key,const json& bad){
        auto copy=input;
        copy["models"][method][key]=bad;
        invalid(copy);
    };
    rejectField("yield","dps",0);
    rejectField("yield","yield_pct",0);
    rejectField("pe","eps",-1);
    rejectField("pe","pe","12");
    rejectField("pb","bvps",0);
    rejectField("pb","roe_pct",3);
    rejectField("justified","eps",0);
    rejectField("justified","payout_pct",0);
    rejectField("justified","payout_pct",101);
    for(auto key:{"ddm","fcfe","pb","justified"}){
        rejectField(key,"growth_pct",10);
        rejectField(key,"growth_pct",11);
        rejectField(key,"growth_pct",-100);
    }
    for(auto key:{"ddm","fcfe"}){
        rejectField(key,"flows",json::array());
        rejectField(key,"flows",std::vector<double>(21,1));
        rejectField(key,"flows",{1,0});
        rejectField(key,"flows",{1,nullptr});
        rejectField(key,"flows",{std::numeric_limits<double>::quiet_NaN()});
    }
    rejectField("ddm","flows",{-1,2});
    rejectField("fcfe","flows",{1,-1});
    rejectField("fcfe","flows",{-10,1});
    rejectField("fcfe","flows",{-11,1});
    std::cout<<"Valuation models, discounting and boundary checks passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
