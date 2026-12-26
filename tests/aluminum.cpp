#include "research/industry.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace cs;
namespace {
void check(bool ok,const char* message){
    if(!ok)throw std::runtime_error(message);
}
void near(const json& actual,double expected){
    if(!actual.is_number()||!std::isfinite(actual.get<double>())||
       std::abs(actual.get<double>()-expected)>1e-8)
        throw std::runtime_error("expected "+std::to_string(expected)+" got "+actual.dump());
}
json example(int mode){
    json x={{"mode",mode}};
    for(const auto& f:aluminum_fields()){
        if(f.contains("modes")&&std::find(f.at("modes").begin(),f.at("modes").end(),mode)==f.at("modes").end())continue;
        const auto key=f.at("key").get<std::string>();
        check(!x.contains(key),"duplicate field");
        check(f.at("min")<=f.at("example")&&f.at("example")<=f.at("max"),"example out of range");
        x[key]=f.at("example");
    }
    return x;
}
void reject(const json& x){
    try{aluminum_operations(x);}
    catch(const std::invalid_argument&){return;}
    throw std::runtime_error("accepted an invalid aluminum assumption");
}
}

int main()try{
    for(int mode=0;mode<3;++mode){
        auto x=example(mode);
        const auto r=aluminum_operations(x);
        near(r.at("realized_price"),20000);
        near(r.at("revenue"),200+15+1+25);
        near(r.at("internal"),152*3000./10000+303*500./10000);
        near(r.at("cost"),164.43);
        near(r.at("metal_output"),100);
        near(r.at("alumina_output"),202);
        near(r.at("ore_output"),323);
        double gross=0;
        for(const auto& line:r.at("lines")){
            check(line.at("value").is_number(),"missing bridge");
            if(line.at("label").get<std::string>().ends_with("分部毛利"))
                gross+=line.at("value").get<double>();
        }
        near(gross,76.57);
        x.erase(mode==0?"price":mode==1?"shfe_price":"lme_price");
        reject(x);
    }
    auto sh=example(1);
    sh["shfe_premium"]=-500;
    near(aluminum_operations(sh).at("realized_price"),22000/1.13);
    sh["shfe_premium"]=-23000;
    reject(sh);
    auto lme=example(2);
    lme["lme_premium"]=-50;lme["fx"]=7;
    near(aluminum_operations(lme).at("realized_price"),16800);
    lme["fx"]=0;reject(lme);

    // Transfer prices cancel exactly when all feedstock is internal and none is sold directly.
    auto x=example(0);
    x.update({{"ore_self_pct",100},{"alumina_self_pct",100},{"ore_volume",0},{"alumina_volume",0},
              {"energy_cost",0},{"energy_revenue",0}});
    const auto own=aluminum_operations(x);
    near(own.at("revenue"),200);
    near(own.at("cost"),(8900+1.9*(1200+2.5*300))/100.);
    x["ore_price"]=900;x["alumina_price"]=5200;
    const auto higher=aluminum_operations(x);
    near(higher.at("cost"),own.at("cost").get<double>());
    near(higher.at("revenue"),200);
    check(higher.at("internal")>own.at("internal"),"internal prices did not move");
    x["alumina_self_pct"]=0;
    near(aluminum_operations(x).at("internal"),0);
    near(aluminum_operations(x).at("cost"),(8900+1.9*5200)/100.);
    x["power_price"]=0.5;
    near(aluminum_operations(x).at("cost"),(8900+1350+1.9*5200)/100.);

    // A production increase without additional sales must not bring forward new revenue.
    x=example(0);
    x.update({{"metal_stock",25},{"alumina_stock",-10},{"ore_stock",5},{"inventory_cost",2}});
    const auto stock=aluminum_operations(x);
    near(stock.at("metal_output"),125);
    near(stock.at("alumina_output"),230);
    near(stock.at("ore_output"),370);
    near(stock.at("revenue"),241);
    near(stock.at("cost"),166.43);
    x["metal_stock"]=-101;
    reject(x);
    const auto bad=[](const char* key,const json& v){auto x=example(0);x[key]=v;reject(x);};
    bad("mode",2.5);bad("volume",-1);bad("power_price",nullptr);bad("ore_self_pct",101);
    bad("anode_price","4000");bad("inventory_cost",-200);bad("kwh_per_t",std::numeric_limits<double>::infinity());
    std::cout<<"Aluminum pricing, internal transfers, costs and inventory passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
