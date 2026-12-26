#include "market.hpp"
#include <iostream>
#include <cmath>
#include <stdexcept>
using namespace cs;
void check(bool condition,const char* what){
    if(!condition)throw std::runtime_error(what);
}
void near(const json& actual,double x){
    if(!actual.is_number()||std::abs(actual.get<double>()-x)>0.000001)
        throw std::runtime_error("expected "+std::to_string(x)+" got "+actual.dump());
}
void per_share_yield(json c){
    const auto day="2025-10-31";
    auto calc=[&](bool annual=false,bool whole=false){return valuation(c,day,annual,whole);};
    auto& events=c["dividends"];
    events[0]["per_ten"]=1.234;
    events[1]["dps_a"]=0.5;
    c["quotes"][1]["close"]=10;
    auto aggregate=calc();
    check(aggregate["yield"].is_number()&&aggregate["dps_yield"].is_null(),"separate coverage windows");
    c["dps_since"]="2024-01-01";
    c["dps_until"]=day;
    near(calc()["dps_total"],.6234);
    near(calc()["dps_yield"],6.234);
    check(calc()["yield"]==aggregate["yield"],"per-share coverage changed aggregate yield");
    c["shares"]=json::array();c["has_h"]=true;
    c["dividend_since"]=nullptr;
    auto revised=events[0];
    revised["per_ten"]=2.345;
    revised["pub"]="2025-10-31 14:59:00";
    events.push_back(revised);
    events.push_back(revised);
    revised["pub"]="2025-10-31 15:00:01";
    revised["per_ten"]=100;
    events.push_back(revised);
    events.push_back({{"id","prev"},{"year",2024},{"per_ten",1},{"ex","2024-10-31"},{"pub","2024-10-20"}});
    events.push_back({{"id","current"},{"year",2025},{"per_ten",2},{"ex","2025-10-31"},{"pub","2025-10-20"}});
    events.push_back({{"id","future"},{"year",2024},{"per_ten",3},{"ex","2025-11-03"},{"pub","2025-10-20"}});
    const auto whole=calc(false,true);
    near(whole["dps_total"],.9345);near(whole["dps_yield"],9.345);
    check(whole["dps_reason"]==""&&whole["yield"].is_null(),"independent A-share DPS");
    near(calc(true)["dps_yield"],8.345);
    events.push_back({{"id","current"},{"year",2025},{"cancelled",true},{"ex",day},{"pub","2025-10-30"}});
    near(calc()["dps_yield"],7.345);
    events[1].erase("dps_a");
    check(calc()["dps_total"].is_null()&&calc()["dps_yield"].is_null(),"incomplete payouts");
    events=json::array();
    check(calc()["dps_yield"].is_null()&&calc()["dps_reason"]=="未查到实施派息，未确认为零","no zero inference");
    events.push_back(revised);
    events[0]["pub"]="2025-10-29";
    c["quotes"][1]["status"]="suspended";
    check(calc()["dps_yield"].is_null()&&calc()["dps_total"].is_null(),"suspension not priced");
}
void full_exchange(){
    const std::string today="2025-10-31",prior="2025-10-30",early="2025-10-29";
    json data={{"universe","sse_a"},{"roster_date",today},{"as_of",today},{"complete",true},
               {"roster_count",2318},{"roster_history",{{prior,2318},{today,2318}}},{"securities",json::array()}};
    auto& stocks=data.at("securities");
    const json stock={{"name","公司"},{"listed","2020-01-02"},{"delisted",nullptr},{"coverage_from",prior},
                      {"quotes",json::array({json{{"date",today},{"close",10}}})},
                      {"filings",json::array()},{"shares",json::array()},{"dividends",json::array()}};
    for(int n=0;n<2318;++n){
        auto row=stock;
        row["code"]=std::to_string(n<1700?600000+n:688000+n-1700);
        stocks.push_back(std::move(row));
    }
    stocks[0]["quotes"]=json::array(); // listed, no quote
    stocks[1]["quotes"][0]["status"]="suspended";
    stocks[2]["quotes"].push_back({{"date",prior},{"close",9}});
    stocks[2]["index_days"]={{today,true}};
    stocks[3]["listed"]=today;
    auto retired=stock;
    retired["code"]="605999";retired["delisted"]=today;
    retired["coverage_from"]=early;
    retired["quotes"][0]["date"]=early;
    stocks.push_back(retired);
    Market m(data,now_cn(),"real");
    auto latest=m.screens("",false,false,false);
    check(latest["universe_kind"]=="sse_a"&&latest["roster_date"]==today&&latest["roster_count"]==2318&&
          latest["coverage_complete"]==true&&latest["quote_count"]==2316&&latest["rows"].size()==2318,"full roster");
    check(latest["rows"][0]["close"].is_null()&&latest["rows"][1]["close"].is_null()&&
          latest["rows"][2]["pb"].is_null(),"empty prices and statements");
    auto previous=m.screens(prior,true,true,false);
    check(previous["coverage_complete"]==true&&previous["quote_count"]==1&&
          previous["rows"].size()==2318&&previous["rows"].back()["code"]=="605999","prior roster incl delisted");
    const auto history=m.screens(early,false,false,false);
    check(history.at("rows").size()==1&&history.at("coverage_complete")==false&&
          history.at("warning")!="","no retroactive expansion");
    auto subset=m.screens(today,false,false,true);
    check(subset["rows"].size()==1&&subset["quote_count"]==1&&subset["unknown_membership"]==2317&&
          subset["coverage_complete"]==false,"index membership is separate");
    auto missing=m.history("600000",today,false);
    check(missing["history"].size()==2&&missing["financials"]["count"]==0&&
          missing["rolling"]["close"].is_null(),"missing quote stock still has details");
    check(m.history("605999",prior,false)["history"].size()==2,"retired stock history");
    check(m.history("600003",today,false)["dates"].size()==1,"new listing");

    auto reject=[&]{
        try{Market invalid(data,now_cn(),"real");}catch(const std::invalid_argument&){return;}
        throw std::runtime_error("accepted inconsistent full exchange data");
    };
    for(const auto code:{"689009","900901","510000","600001","60000X"}){
        stocks[0]["code"]=code;
        reject();
    }
    stocks[0]["code"]="600000";
    data["roster_date"]=prior;reject();
    data["roster_date"]=today;data["roster_count"]=2317;reject();
    data["roster_count"]=2318;
    for(int n=1700;n<2318;++n)stocks[n]["code"]=std::to_string(603000+n-1700);
    reject();
}
int main(int argc,char**argv)try{
    auto raw=import_batch(argc>1?argv[1]:"samples/real");
    Market market(raw,now_cn(),"real");
    if(argc>1) {
        auto latest=market.screens("",false,false,false);
        std::cout<<market.dates.size()<<" dates, latest "<<latest["date"]<<"\n";
        for(auto& r:latest["rows"])std::cout<<r["code"]<<" "<<r["pe"]<<" "<<r["pb"]<<" "<<r["yield"]<<"\n";
        return 0;
    }
    for(auto day:{"2025-10-30","2025-10-31"}){
        auto x=market.history("600900",day,false);
        const auto& r=x.at("rolling");
        auto first=std::string(day)=="2025-10-30";
        near(r["pe"],first?20.377728:21.049299);
        near(r["pb"],first?3.373082:3.109628);
        near(r["yield"],first?3.312259:3.355872);
        near(x["annual"]["pe"],(first?28.47:28.10)*24468217716.0/32496172808.65);
        near(x["annual"]["pb"],(first?28.47:28.10)*24468217716.0/210288410895.97);
        near(x["annual"]["yield"],first?3.312259:3.355872);
        check(market.evidence(r["metric_ids"]["pe"])["metric"]["value"]==r["pe"],"evidence");
    }
    auto c=raw["securities"][0];
    auto day="2025-10-31";
    c["quotes"][1]["close"]=10;
    c["shares"][0].update({{"total",1000000},{"a",800000},{"h",200000}});
    c["filings"][2]["profit"]=1000000;
    c["has_h"]=true;
    c["quotes"][1].update({{"h_price",5},{"fx",0.9},{"h_time","2025-10-31 15:00:00"}});
    near(valuation(c,day,true,true)["pe"],8.9);
    near(valuation(c,day,true,false)["pe"],10);
    c["quotes"][1]["h_time"]="2025-10-31 16:00:00";
    check(valuation(c,day,true,true)["pe"].is_null(),"late H quote");
    auto f=c["filings"][4];f["profit"]=0;f["pub"]="2025-10-31 15:30:00";
    double original=valuation(c,day,false,false)["pe"].get<double>();
    c["filings"].push_back(f);
    near(valuation(c,day,false,false)["pe"],original);
    c["filings"][5]["pub"]="2025-10-31";
    near(valuation(c,day,false,false)["pe"],original);
    c["filings"][5]["pub"]="2025-10-31 14:59:00";
    auto loss=valuation(c,day,false,false);
    check(loss["status"]["pe"]=="loss"&&loss["pb"].is_number(),"separate loss");
    c["dividends"].push_back(json(c["dividends"][0]));
    check(valuation(c,day,false,false)["yield"]==loss["yield"],"dividend dedup");
    c["dividends"]=json::array();near(valuation(c,day,false,false)["yield"],0);
    c["dividend_since"]=nullptr;
    check(valuation(c,day,false,false)["yield"].is_null(),"missing not zero");
    c["filings"][2]["profit"]=0;c["filings"][2]["equity"]=-1;
    check(valuation(c,day,true,false)["status"]["pe"]=="zero_profit","zero");
    check(valuation(c,day,true,false)["status"]["pb"]=="nonpositive_equity","negative equity");
    check(market.screens("",false,false,true)["unknown_membership"]==1,"no membership");
    raw["securities"][0]["index_ranges"]=json::array({json::array({"2025-10-31",nullptr})});
    Market m2(raw,now_cn(),"real");
    check(m2.screens("2025-10-30",false,false,true)["rows"].empty(),"before admission");
    check(m2.screens(day,false,false,true)["rows"].size()==1,"after admission");
    check(m2.screens("",false,false,false)["coverage_complete"]==false,"sample marked complete");
    per_share_yield(raw.at("securities")[0]);
    full_exchange();
    std::cout<<"Two-day sample, 12 cells and point-in-time edge cases passed\n";
    return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}
