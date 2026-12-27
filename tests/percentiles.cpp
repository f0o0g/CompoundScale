#include "market.hpp"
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
}

int main()try{
    const auto history=json::array({
        json{{"date","2019-02-28"},{"pe",1}},
        json{{"date","2019-03-01"},{"pe",2}},
        json{{"date","2021-02-28"},{"pe",3}},
        json{{"date","2021-03-01"},{"pe",4}},
        json{{"date","2023-02-28"},{"pe",5}},
        json{{"date","2023-03-01"},{"pe",0},{"pb",nullptr},{"yield",std::numeric_limits<double>::infinity()}},
        json{{"date","2023-08-01"},{"pe",10},{"pb",0},{"yield",0},{"annual",{{"pe",100}}}},
        json{{"date","2023-12-01"},{"pe",20},{"pb",1},{"yield",-1},{"annual",{{"pe",100}}}},
        json{{"date","2024-01-02"},{"pe",40},{"pb",-2},{"yield",2}},
        json{{"date","2024-02-29"},{"pe",20},{"pb",nullptr},{"yield",0},{"annual",{{"pe",100},{"pb",4}}}},
        json{{"date","2024-03-01"},{"pe",500},{"pb",50},{"yield",30},{"annual",{{"pe",900}}}}
    });
    const auto result=percentiles(history,"2024-02-29");
    for(auto basis:{"rolling","annual"}){
        const auto& windows=result.at(basis);
        check(windows.at("1").at("start")=="2023-03-01"&&windows.at("1").at("days")==5,"1y leap boundary");
        check(windows.at("3").at("start")=="2021-03-01"&&windows.at("3").at("days")==7,"3y leap boundary");
        check(windows.at("5").at("start")=="2019-03-01"&&windows.at("5").at("days")==9,"5y leap boundary");
        check(windows.at("all").at("start")=="2019-02-28"&&windows.at("all").at("days")==10,"excluded future");
    }
    const auto& rolling=result.at("rolling").at("1");
    const auto& pe=rolling.at("pe");
    check(pe.at("count")==4,"positive PE samples");
    check(pe.at("first")=="2023-08-01"&&pe.at("last")=="2024-02-29","actual PE range");
    near(pe.at("current"),20);
    near(pe.at("rank_pct"),50);
    near(pe.at("q25"),17.5);
    near(pe.at("median"),20);
    near(pe.at("q75"),25);
    const auto& pb=rolling.at("pb");
    check(pb.at("count")==1&&pb.at("current").is_null()&&pb.at("rank_pct").is_null(),"no PB carry-forward");
    near(pb.at("q25"),1);
    near(pb.at("q75"),1);
    const auto& yield=rolling.at("yield");
    check(yield.at("count")==3,"zero yield allowed");
    near(yield.at("current"),0);
    near(yield.at("rank_pct"),100./3);
    near(yield.at("q75"),1);

    const auto& annual=result.at("annual").at("1");
    check(annual.at("pe").at("count")==3,"annual independent from rolling");
    near(annual.at("pe").at("rank_pct"),50);
    check(annual.at("pb").at("rank_pct").is_null(),"single observation is not a ranking");
    check(annual.at("pb").at("first")=="2024-02-29"&&annual.at("pb").at("last")=="2024-02-29","single date");
    near(annual.at("pb").at("median"),4);
    check(annual.at("yield").at("count")==0,"annual missing yield");
    for(auto key:{"current","rank_pct","q25","median","q75"})
        check(annual.at("yield").at(key).is_null(),"empty stats");

    const auto absent=percentiles(history,"2024-02-27").at("rolling").at("all").at("pe");
    check(absent.at("count")==8&&absent.at("current").is_null()&&absent.at("rank_pct").is_null(),"absent day");
    const auto empty=percentiles(history,"2018-01-01").at("rolling").at("all");
    check(empty.at("days")==0&&empty.at("start")==""&&empty.at("pe").at("count")==0,"before listing");
    const auto peak=percentiles(history,"2024-03-01").at("rolling").at("1");
    check(peak.at("days")==5&&peak.at("start")=="2023-08-01","open anniversary");
    near(peak.at("pe").at("rank_pct"),90);

    const Market market(import_batch("samples/real"),"","real");
    const auto first=market.history("600900","2025-10-30",false);
    const auto& firstStats=first.at("percentiles").at("rolling").at("all");
    check(firstStats.at("days")==1&&firstStats.at("pe").at("current")==first.at("rolling").at("pe"),
          "history integration");
    check(firstStats.at("pe").at("rank_pct").is_null(),"one day cannot provide a historical rank");
    std::cout<<"Historical windows, percentiles, missing quotes and midrank passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
