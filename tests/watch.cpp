#include "portfolio/watch.hpp"
#include "valuation/forecast.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace cs;
namespace {
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void near(const json& value,const json& expected){
    check(value.is_number()&&expected.is_number()&&
          std::abs(value.get<double>()-expected.get<double>())<1e-8,"unexpected numeric result");
}
void change(const Market& market,json& book,const json& action){
    watch_change(market,book,action);
    watch_refresh(market,book);
}
void reject(const Market& market,json& book,const json& action){
    const auto before=book;
    try{watch_change(market,book,action);}
    catch(const std::invalid_argument&){check(before==book,"failed edit modified data");return;}
    throw std::runtime_error("invalid watch edit accepted");
}
int count(const json& view,const std::string& kind){
    int n=0;
    for(const auto& row:view.at("alerts"))if(row.at("kind")==kind)++n;
    return n;
}
json market_day(json raw,const std::string& day,double price){
    raw["as_of"]=day;
    raw["securities"][0]["quotes"].push_back({{"date",day},{"close",price}});
    raw["securities"][0]["dividend_until"]=day;
    return raw;
}
}

int main()try{
    const auto raw=import_batch("samples/real");
    auto prior=raw;
    prior["as_of"]="2025-10-30";
    prior["securities"][0]["quotes"].erase(1);
    const Market early(prior,"","real"),late(raw,"","real");
    json book;
    check(watch_view(early,book)["items"].empty()&&!watch_refresh(early,book),"empty state");
    reject(early,book,{{"action","add"},{"code","600519"}});
    const json add={{"action","add"},{"code","600900"},{"group"," 电力 "},{"note","核对来水"},
                    {"buy",28.1},{"review",33},{"exit",35},{"pe_max",21},{"pb_max",3.2},{"yield_min",3.34}};
    change(early,book,add);
    auto result=watch_view(early,book);
    auto item=result.at("items")[0];
    check(item["name"]=="长江电力"&&item["industry"]=="电力"&&item["group"]=="电力","issuer and group");
    check(item["period"]=="2025-06-30"&&result["unread"]==1&&count(result,"pe_max")==1,"first close and cutoff");
    check(!watch_refresh(early,book),"repeat generated a change");
    reject(early,book,add);
    const json edit={{"action","update"},{"code","600900"}};
    for(auto bad:{json{{"pe_max",0}},json{{"buy",34}},json{{"review",40}},json{{"exit",-1}},
                  json{{"basis","whole"}},json{{"reports","yes"}},json{{"pb_max","bad"}},
                  json{{"yield_min",10001}},json{{"group",std::string(121,'X')}}}){
        bad.update(edit);
        reject(early,book,bad);
    }

    check(watch_refresh(late,book),"next close ignored");
    result=watch_view(late,book);
    item=result.at("items")[0];
    check(item["period"]=="2025-09-30"&&item["active"].size()==3,"after-close filing not recognized");
    check(result["unread"]==5&&count(result,"report")==1&&count(result,"buy")==1&&
          count(result,"pb_max")==1&&count(result,"yield_min")==1,"crossing conditions");
    check(result["alerts"][0]["date"]=="2025-10-31"&&result["alerts"][0]["release_id"]==late.version,"alert snapshot");
    auto id=result.at("alerts")[0].at("id");
    change(late,book,{{"action","read"},{"id",id}});
    change(late,book,{{"action","read"},{"id",id}});
    change(late,book,{{"action","update"},{"code","600900"},{"note","第二次核对"}});
    check(watch_view(late,book)["unread"]==4,"read idempotence or duplicate on note edit");
    change(late,book,{{"action","read_all"}});
    auto restored=json::parse(book.dump());
    check(!watch_refresh(late,restored)&&watch_view(late,restored)["unread"]==0,"restart lost state");
    reject(late,book,{{"action","read"},{"id","unknown"}});

    auto halted=raw;
    halted["securities"][0]["quotes"][1].update({{"close",nullptr},{"status","suspended"}});
    const Market gap(halted,"","real");
    watch_refresh(gap,book);
    item=watch_view(gap,book)["items"][0];
    check(item["close"].is_null()&&item["active"].empty(),"suspension fabricated a signal");
    halted["securities"][0]["quotes"][1]["close"]=40;
    const Market carried(halted,"","real");
    watch_refresh(carried,book);
    item=watch_view(carried,book)["items"][0];
    check(item["close"].is_null()&&item["pe"].is_null()&&item["active"].empty()&&
          watch_view(carried,book)["unread"]==0,"carried price used during suspension");
    watch_refresh(late,book);
    check(watch_view(late,book)["unread"]==0,"missing quote reset a crossing");

    auto revised=raw;
    auto filing=raw.at("securities")[0].at("filings")[4];
    filing["pub"]="2025-10-31 15:00:00";
    revised["securities"][0]["filings"].push_back(filing);
    const Market revision(revised,"","real");
    watch_refresh(revision,book);
    check(count(watch_view(revision,book),"report")==2&&!watch_refresh(revision,book),"filing amendment");
    change(revision,book,{{"action","remove"},{"code","600900"}});
    result=watch_view(revision,book);
    check(result["items"].empty()&&result["alerts"].size()==6&&result["unread"]==1,"removal erased reminders");

    const auto peak=market_day(raw,"2025-11-03",35);
    const Market high(peak,"","real"),fall(market_day(peak,"2025-11-04",28),"","real");
    const json priceRule={{"action","add"},{"code","600900"},{"buy",28.1},{"review",33},{"exit",35}};
    json monitor=json::object();
    change(early,monitor,priceRule);
    auto paused=monitor;
    change(early,paused,{{"action","update"},{"code","600900"},{"enabled",false}});
    watch_refresh(late,paused);
    change(high,paused,{{"action","update"},{"code","600900"},{"enabled",true}});
    result=watch_view(high,paused);
    check(count(result,"buy")==0&&count(result,"report")==0&&count(result,"review")==1&&count(result,"exit")==1,
          "resuming replayed paused sessions or failed to test current close");
    watch_refresh(fall,monitor);
    result=watch_view(fall,monitor);
    check(count(result,"buy")==2&&count(result,"review")==1&&count(result,"exit")==1&&count(result,"report")==1,
          "missed valid re-entry during downtime");
    check(!watch_refresh(fall,monitor),"repeat after downtime");

    json metrics=json::object();
    change(late,metrics,{{"action","add"},{"code","600900"},{"basis","annual"},{"pe_max",21.1},{"reports",false}});
    check(watch_view(late,metrics)["unread"]==0,"annual metric used rolling profit");
    change(late,metrics,{{"action","update"},{"code","600900"},{"basis","rolling"}});
    check(watch_view(late,metrics)["unread"]==1,"rolling basis not applied");
    auto invalid=raw;
    auto& issuer=invalid["securities"][0];
    issuer["filings"][2].update({{"profit",-1},{"equity",0}});
    issuer["dividend_since"]=nullptr;
    const Market loss(invalid,"","real");
    json lossBook=json::object();
    change(loss,lossBook,{{"action","add"},{"code","600900"},{"basis","annual"},
                          {"pe_max",40},{"pb_max",40},{"yield_min",0}});
    result=watch_view(loss,lossBook);
    check(result["unread"]==0&&result["items"][0]["pe"].is_null()&&
          result["items"][0]["pb"].is_null()&&result["items"][0]["yield"].is_null(),"missing metrics triggered");

    const json inputs={{"price",15},{"terminal_eps",2.3},{"pe",12},{"required_pct",10},{"margin_pct",20},
                       {"dividends",json::array({0.6,0.6,0.6,0.6,0.6})}};
    const json plan={{"id","saved"},{"code","600900"},{"date","2025-10-31"},
                     {"saved_at","2025-10-31 18:30:00"},{"inputs",inputs}};
    auto linked=edit;
    linked.update({{"plan_id","saved"},{"plan",plan},{"buy",9999}});
    reject(early,monitor,linked);
    linked["plan"]["code"]="600519";
    reject(late,metrics,linked);
    linked["plan"]=plan;
    change(late,metrics,linked);
    auto view=watch_view(late,metrics).at("items")[0];
    auto reference=forecast(inputs);
    near(view.at("buy"),reference["discipline"]["ceiling"]);
    near(view.at("review"),reference["scenarios"]["base"]["review_price"]);
    near(view.at("exit"),reference["scenarios"]["base"]["exit_price"]);
    auto current=inputs;
    current["price"]=28.1;
    near(view.at("irr_pct"),forecast(current)["scenarios"]["base"]["irr_pct"]);
    check(view["plan_date"]=="2025-10-31"&&!view.contains("_inputs")&&!view.contains("_state"),"plan provenance");
    check(watch_view(gap,metrics)["items"][0]["irr_pct"].is_null(),"IRR without quote");
    change(late,metrics,{{"action","update"},{"code","600900"},{"plan_id",""},{"buy",10}});
    view=watch_view(late,metrics).at("items")[0];
    check(view.at("buy")==10&&view.at("irr_pct").is_null(),"detaching retained plan");
    std::cout<<"Watchlist threshold, filing, suspension, replay and plan tests passed\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
