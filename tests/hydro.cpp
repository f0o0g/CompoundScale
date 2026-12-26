#include "research/industry.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace cs;
namespace {
void check(bool ok,const char* why){
    if(!ok)throw std::runtime_error(why);
}
void near(const json& value,double expected){
    if(!value.is_number()||!std::isfinite(value.get<double>())||
       std::abs(value.get<double>()-expected)>1e-9*(1+std::abs(expected)))
        throw std::runtime_error("expected "+std::to_string(expected)+", got "+value.dump());
}
void invalid(const json& x){
    try{hydro_operations(x);}
    catch(const std::invalid_argument&){return;}
    throw std::runtime_error("accepted invalid hydro inputs "+x.dump());
}
json sample(int mode){
    json x={{"mode",mode}};
    for(const auto& f:hydro_fields()){
        if(f.contains("modes")){
            const auto& allowed=f.at("modes");
            if(std::find(allowed.begin(),allowed.end(),mode)==allowed.end())continue;
        }
        const auto key=f.at("key").get<std::string>();
        check(!x.contains(key),"duplicate field");
        check(!f.at("label").empty()&&!f.at("unit").empty()&&!f.at("help").empty()&&
              !f.at("group").empty(),"incomplete field description");
        check(f.at("min")<=f.at("example")&&f.at("example")<=f.at("max"),"invalid example");
        x[key]=f.at("example");
    }
    return x;
}
}

int main()try{
    auto sold=sample(0),flow=sample(1),rain=sample(2);
    check(!sold.contains("rainfall")&&!sold.contains("inflow")&&!flow.contains("power")&&
          !rain.contains("inflow"),"mode inputs overlap");
    // A direct settlement volume is already net of station use and delivery losses.
    sold["loss_pct"]=100;
    sold["inflow"]=0;
    auto direct=hydro_operations(sold);
    near(direct.at("power"),520);
    near(direct.at("revenue"),160.6);
    near(direct.at("cost"),80);
    check(!direct.contains("generation")&&!direct.contains("inflow"),"invented hydraulic quantities");

    // 150 mm over 900,000 km² gives 1,350 亿 m³. Of this 540 arrives
    // during the period. Add 100 of background water and draw down storage
    // by 20. Deduct 10 of consumption, then 4% bypass, leaving 624.
    rain["inflow"]=999; // stale values from alternative tabs must not be counted
    rain["power"]=999;
    for(const auto& x:{flow,rain}){
        auto r=hydro_operations(x);
        near(r.at("inflow"),640);
        near(r.at("generation"),535.626);
        near(r.at("power"),524.91348);
        near(r.at("power_revenue"),146.9757744);
        near(r.at("revenue"),161.9757744);
        near(r.at("cost"),80);
        check(!r.at("warnings").empty()&&r.at("lines").size()>=10,"missing assumptions or steps");
        for(const auto& row:r.at("lines"))
            check(row.at("value").is_number()&&row.at("label").is_string()&&row.at("unit").is_string(),
                  "invalid breakdown");
    }
    rain["rainfall"]=0;
    near(hydro_operations(rain).at("inflow"),100);
    flow["storage_end"]=930;
    near(hydro_operations(flow).at("power"),0);
    flow["storage_end"]=930.001;
    invalid(flow);
    flow=sample(1);
    flow.update({{"inflow",0.3},{"storage_start",0},{"storage_end",0.1},{"water_loss",0.2}});
    near(hydro_operations(flow).at("generation"),0);
    for(auto k:{"loss_pct","spill_pct","efficiency_pct"}){
        auto test=sample(1);
        test[k]=std::string(k)=="efficiency_pct"?0:100;
        const auto r=hydro_operations(test);
        near(r.at("revenue"),15);
        near(r.at("cost"),80);
        near(r.at("generation"),std::string(k)=="loss_pct"?535.626:0);
    }
    invalid(json::array());
    invalid(json::object());
    for(int mode=0;mode<=2;++mode){
        const auto x=sample(mode);
        for(const auto& [key,value]:x.items()){
            auto bad=x;
            bad.erase(key);
            invalid(bad);
            const json wrong[]={false,nullptr,"1",-1,1e10,std::numeric_limits<double>::quiet_NaN(),
                                std::numeric_limits<double>::infinity()};
            for(const auto& v:wrong){bad[key]=v;invalid(bad);}
        }
    }
    for(auto key:{"efficiency_pct","spill_pct","runoff_pct","loss_pct","head_m","area_km2","mode"}){
        auto bad=sample(2);
        const std::string k=key;
        bad[k]=k=="mode"?1.5:(k=="head_m"||k=="area_km2"?0.:100.1);
        invalid(bad);
    }
    std::cout<<"Hydro sales, water balance, runoff, energy conversion and validation passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
