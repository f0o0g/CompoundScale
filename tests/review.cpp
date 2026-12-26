#include "research/review.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace cs;
namespace {
void check(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
void near(const json& value,double expected){
    check(value.is_number()&&std::abs(value.get<double>()-expected)<1e-7,"review error metric mismatch");
}
json forecast(const char* id,int n,int year,const char* cutoff,const char* saved,double profit){
    return {{"id",id},{"code","600900"},{"year",year},{"version",n},{"date",cutoff},{"saved_at",saved},
            {"annual",{{"profit",profit},{"eps",1},{"revenue",100},{"net_profit",15}}}};
}
}
int main()try{
    auto data=import_batch("samples/real");
    auto water=data.at("securities").at(0);
    water["earnings"]=json::array({
        {{"period","2023-12-31"},{"pub","2024-03-31"},{"profit",-10e8},{"net_profit",0},{"eps",nullptr},{"revenue",90e8}},
        {{"period","2024-12-31"},{"pub","2025-03-31"},{"profit",12e8},{"net_profit",20e8},{"eps",1},{"revenue",110e8}},
        {{"period","2024-12-31"},{"pub","2025-09-30"},{"profit",20e8},{"net_profit",20e8},{"eps",1},{"revenue",110e8}}
    });
    auto metal=water;
    metal["code"]="601600";
    data["securities"]=json::array({water,metal});
    Market market(data,"","real");
    json state=json::object();
    const auto empty=industry_reviews(market,state,"600900");
    check(empty.at("reviews").empty()&&empty.at("stats").at("metrics").at("profit").at("mae").is_null(),"empty history");
    state["industry"]["600900"]=json::array({
        forecast("before",1,2023,"2023-12-22","2023-12-23 10:00:00",-8),
        forecast("same",2,2023,"2024-03-29","2024-03-31 10:00:00",-15),
        forecast("old",1,2024,"2024-12-30","2024-12-30 17:00:00",12),
        forecast("best",2,2024,"2024-12-30","2024-12-31 17:00:00",14),
        forecast("early",3,2024,"2024-12-23","2025-01-01 17:00:00",15),
        forecast("late",4,2024,"2025-01-02","2025-04-03 10:00:00",19),
        forecast("known",5,2024,"2025-04-03","2025-03-21 10:00:00",35),
        forecast("pending",1,2025,"2025-10-29","2025-10-29 18:00:00",24)
    });
    const auto unchanged=state.at("industry");
    const auto result=industry_reviews(market,state,"600900");
    const auto& stats=result.at("stats");
    check(stats.at("ids")==json::array({"best","before"}),"selection must use the latest eligible cutoff and revision");
    const auto& metrics=stats.at("metrics");
    auto profit=metrics.at("profit");
    check(profit.at("count")==2&&profit.at("high")==1&&profit.at("low")==1,"high/low counts");
    near(profit.at("mae"),4);near(profit.at("mape"),25);near(profit.at("bias"),-2);
    near(metrics.at("net_profit").at("mae"),10);
    near(metrics.at("net_profit").at("mape"),25);
    check(metrics.at("net_profit").at("pct_count")==1&&metrics.at("eps").at("count")==1,"zero actual and missing EPS");
    check(result.at("fields").contains("rainfall"),"labels from other model paths missing");
    json body={{"code","600900"},{"version_id","best"},{"revision",0},{"cause"," 量差 "},{"lesson",""},
               {"trigger","下季报"},{"source","年报"},{"release_id",market.version},{"actual",nullptr}};
    auto reject=[&](const char* key,json value){
        auto bad=body,prior=state;
        bad[key]=value;
        try{industry_review_save(market,state,bad);}
        catch(const std::invalid_argument&){check(prior==state,"invalid review changed state");return;}
        throw std::runtime_error("invalid review accepted");
    };
    reject("version_id","unknown");reject("code","601600");reject("revision",1);
    reject("release_id","old");reject("source",nullptr);reject("cause",std::string(6001,'x'));
    reject("trigger",std::string("abc\0",4));
    auto first=industry_review_save(market,state,body);
    check(first.at("cause")=="量差"&&first.at("revision")==1,"new review");
    near(first.at("actual").at("profit"),20);
    reject("revision",0);
    body["revision"]=1;body["lesson"]="核对发电量";
    auto second=industry_review_save(market,state,body);
    check(second.at("revision")==2&&second.at("lesson")==body.at("lesson"),"update");
    auto restored=json::parse(state.dump());
    check(industry_reviews(market,restored,"600900").at("reviews").at("best")==second,"round trip");
    check(industry_reviews(market,restored,"601600").at("reviews").empty(),"cross-company leak");
    check(unchanged==state.at("industry"),"review mutated forecasts");
    body.update({{"revision",0},{"version_id","pending"},{"cause",""},{"lesson",""},{"trigger"," "}});
    reject("source","\n ");
    check(industry_review_save(market,state,body).at("actual").is_null(),"pending forecast got future data");
    std::cout<<"Industry review statistics and private notes passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
