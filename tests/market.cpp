#include "market.hpp"
#include "market/quotes.hpp"
#include "market/records.hpp"
#include "storage/store.hpp"
#include <chrono>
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

// 同一份未排序输入应得到相同发布版本，缺日不能沿用前一个收盘价。
void quote_lookup(json batch) {
    const Market original(batch, "first", "real");
    auto& quotes = batch["securities"][0]["quotes"];
    std::swap(quotes[0], quotes[1]);
    const Market sorted(batch, "second", "real");
    check(sorted.version == original.version, "sorting and update time changed release id");
    const auto& company = sorted.data.at("securities").front();
    const Market copied = sorted;
    check(!sorted.find_security("000000") && sorted.find_security("600900") == &company &&
          copied.find_security("600900") == &copied.data.at("securities").front(), "snapshot owns its lookup");
    const auto* first = quote_on(company, "2025-10-30");
    const auto* last = quote_on(company, "2025-10-31");
    check(first && last && first->at("close") == 28.47 && last->at("close") == 28.10, "exact quote lookup");
    check(!quote_on(company, "2025-10-29") && !quote_on(company, "2025-11-03"), "outside quote range");

    const json sparse = {{"quotes", {{{"date","2025-10-28"},{"close",8}},
                                     {{"date","2025-10-30"},{"close",9},{"status","suspended"}},
                                     {{"date","2025-10-31"},{"close",9},{"status","untraded"}}}}};
    QuoteCounts counts;
    for (const auto day : {"2025-10-28","2025-10-29","2025-10-30","2025-10-31"})
        counts.add(quote_status(quote_on(sparse, day)));
    check(!quote_on(sparse, "2025-10-29") && counts.total() == 4 && counts.priced == 1 &&
          counts.missing == 1 && counts.suspended == 1 && counts.untraded == 1, "gap or stale quote counted");

    auto reject = [&] {
        try { Market invalid(batch, "", "real"); }
        catch (const std::invalid_argument&) { return; }
        throw std::runtime_error("invalid quote accepted");
    };
    quotes[0]["high"] = 1;
    reject();
    quotes[0].erase("high");
    quotes[0]["date"] = quotes[1].at("date");
    reject();
}

// 撤销计入修订次数，但不能让旧版本重新生效。收盘后的改动留到次日。
void version_selection() {
    const json rows = json::array({
        {{"period","2025-06-30"},{"pub","2025-10-31 15:00"},{"cancelled",true}},
        {{"period","2025-06-30"},{"pub","2025-10-31T15:00:01"},{"profit",12}},
        {{"period","2025-06-30"},{"pub","2025-10-30"},{"profit",10}},
        {{"period","2025-12-31"},{"pub","2025-10-30"},{"profit",13}}
    });
    const auto today = dated_records(rows, "period", "2025-10-31");
    check(today.active.empty() && today.revisions == 1, "cancelled period or future period included");
    const auto next = dated_records(rows, "period", "2025-11-03");
    check(next.active.size() == 1 && next.revisions == 2 && next.active.at("2025-06-30")->at("profit") == 12,
          "latest visible revision must be independent of input order");
    check(previous_year("2024-02-29") == "2023-02-28", "leap day dividend window");
}

void paired_valuation(const Market& market) {
    const auto& stock = market.data.at("securities").front();
    for (const auto& day : market.dates) {
        for (bool whole : {false, true}) {
            const auto pair = valuations_on(stock, day, whole);
            check(pair.rolling == valuation(stock, day, false, whole) &&
                  pair.annual == valuation(stock, day, true, whole), "paired valuation changed results");
            const auto detail = market.history("600900", day, whole);
            const auto& point = detail.at("history").back();
            check(point.at("date") == day && point.at("pe") == pair.rolling.at("pe") &&
                  point.at("annual").at("pe") == pair.annual.at("pe") &&
                  detail.at("evidence").at("rolling") == pair.rolling.at("evidence") &&
                  detail.at("evidence").at("annual") == pair.annual.at("evidence"),
                  "historical point and evidence must match the selected close");
        }
    }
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
void replay(json data){
    const std::string today="2025-10-31",prior="2025-10-30",missing="2025-10-29";
    auto& c=data["securities"][0];
    data["calendar"]={{"source","exchange calendar"},{"dates",{missing,prior,today}}};
    c["coverage_from"]=missing;
    c["quote_source"]="https://example.com/closes";
    c["quotes"][1].erase("source");
    auto correction=c["dividends"][0];
    correction["pub"]="2025-10-31 15:00:00";
    correction["ex"]="2025-11-03";
    c["dividends"].push_back(correction);
    const auto oldProfit=c["filings"][4]["profit"];
    auto restatement=c["filings"][4];
    restatement["profit"]=-1e12;
    restatement["pub"]="2025-10-31 15:00:01";
    c["filings"].push_back(restatement);
    Market m(data,"","real");
    const auto gap=m.screens(missing,false,false,false);
    auto coverage=m.coverage(missing,today);
    const auto& row=coverage.at("rows").at(0);
    check(coverage["days"]==3&&row["priced"]==2&&row["missing"]==1&&
          row["gaps"][0]["start"]==missing&&row["gaps"][0]["end"]==missing&&
          row["dividends"]==1,"independent calendar and latest visible dividend revision");
    check(gap.at("calendar_known")==true&&gap.at("quote_count")==0&&gap.at("rows").size()==1&&
          gap.at("rows")[0]["quote_status"]=="missing","calendar detects entire market missing quote");
    auto detail=m.history("600900",today,false);
    check(detail["history"][0]["quote_status"]=="missing"&&detail["dividends"].size()==1&&
          detail["filings"][0]["profit"]==oldProfit,"visible versions match detail");
    check(m.history("600900",prior,false)["dividends"].size()==2,"ex-date not backdated");
    check(detail["evidence"]["rolling"]["pe"]["sources"].dump().find("https://example.com/closes")!=std::string::npos,
          "inherited quote source");
    near(detail["rolling"]["yield"],100*17935203585.83/(24468217716.0*28.10));
    c["filings"][5]["pub"]="2025-10-31 15:00:00";
    auto counts=Market(data,"","real").screens(today,false,false,false).at("status_counts");
    check(counts["pe"]["na"]==1&&counts["pb"]["valid"]==1&&counts["dps_yield"]["missing"]==1,
          "exactly 15:00 and separate status counts");
    c["filings"][5]["pub"]=today;
    near(valuation(c,today,false,false)["pe"],21.049299);
    c["filings"].erase(1);
    auto noTTM=valuation(c,today,false,false);
    check(noTTM["pe"].is_null()&&noTTM["pb"].is_number(),"missing prior quarter");
    c["quotes"][1]["status"]="untraded";
    auto idle=valuation(c,today,false,false);
    check(idle["close"].is_null()&&idle["quote_status"]=="untraded","stale close, no transactions");
    c["quotes"][0]["status"]="suspended";
    auto checked=Market(data,"","real").coverage(missing,today)["rows"][0];
    check(checked["suspended"]==1&&checked["untraded"]==1&&checked["missing"]==1&&checked["priced"]==0,
          "untraded and suspended sessions are not gaps");
}
void mixed_timestamps(json batch){
    auto& c=batch["securities"][0];
    const auto early="2025-10-31T09:00:00",late="2025-10-31 14:00";
    c["filings"]=json::array({json{{"period","2024-12-31"},{"pub",early},{"profit",100},{"equity",500}},
                              json{{"period","2024-12-31"},{"pub",late},{"profit",200},{"equity",600}}});
    c["shares"]=json::array({json{{"date","2025-07-18"},{"pub",early},{"a",900},{"total",900}},
                             json{{"date","2025-07-18"},{"pub",late},{"a",1000},{"total",1000}}});
    c["quotes"][1]["close"]=10;
    c["dividends"]=json::array({json{{"id","a"},{"ex","2025-10-31"},{"year",2024},{"pub",early},{"cash_a",200}},
                                json{{"id","a"},{"ex","2025-10-31"},{"year",2024},{"pub",late},{"cash_a",300}}});
    const Market market(batch,"","real");
    const auto detail=market.history("600900","2025-10-31",false);
    const auto coverage=market.coverage("2025-10-30","2025-10-31").at("rows").at(0);
    check(coverage["filings"]==1&&coverage["shares"]==1&&coverage["dividends"]==1,
          "coverage counts each visible period, effective date or event once");
    near(detail["annual"]["pe"],50);
    near(detail["annual"]["yield"],3);
    check(detail["filings"][0]["pub"]==late&&detail["dividends"][0]["pub"]==late&&
          detail["financials"]["rows"][0]["pub"]==late,"normalize comparison, keep source timestamps");
    check(publication_key(late)==publication_key("2025-10-31T14:00:00"),"equal precision");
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
    check(Market(data,"","real").screens(prior,true,true,false)["coverage_complete"]==false,
          "V1.0 count alone is not historical membership");
    auto& lists=data["rosters"];
    lists[prior]["source"]="exchange archive";
    lists[today]["source"]="exchange closing roster";
    for(const auto& security:stocks){
        auto code=security.at("code").get<std::string>();
        if(security.at("listed")<=prior)lists[prior]["members"][code]=security.at("listed");
        if(security.at("delisted").is_null())lists[today]["members"][code]=security.at("listed");
    }
    stocks[0]["coverage_from"]=today;
    Market m(data,now_cn(),"real");
    auto latest=m.screens("",false,false,false);
    check(latest["universe_kind"]=="sse_a"&&latest["roster_date"]==today&&latest["roster_count"]==2318&&
          latest["coverage_complete"]==true&&latest["quote_count"]==2316&&latest["rows"].size()==2318,"full roster");
    check(latest["rows"][0]["close"].is_null()&&latest["rows"][1]["close"].is_null()&&
          latest["rows"][2]["pb"].is_null(),"empty prices and statements");
    auto previous=m.screens(prior,true,true,false);
    check(previous["coverage_complete"]==true&&previous["quote_count"]==1&&previous["roster_date"]==prior&&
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
    check(previous["roster_source"]=="exchange archive"&&previous["labels_historical"]==false&&
          previous["calendar_known"]==false,"roster source independent of calendar");
    auto& members=lists[prior]["members"];
    members.erase("605999");
    members["605998"]="2020-01-02";
    const Market changed(data,"","real");
    auto swapped=changed.screens(prior,true,true,false);
    check(swapped["coverage_complete"]==false&&swapped["rows"].size()==2317,
          "wrong historical member excluded even with earlier prices");
    bool rejected=false;
    try{changed.history("605999",prior,false);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"detail must respect a known roster");
    members.erase("605998");
    members["605999"]="2020-01-03";
    check(Market(data,"","real").screens(prior,true,true,false)["coverage_complete"]==false,
          "same code, different listing date");
    members["605999"]="2020-01-02";
    stocks.back()["delisted"]=nullptr;
    stocks.back()["absence_observed"]=today;
    Market absent(data,"","real");
    check(absent.screens(today,false,false,false)["rows"].size()==2318&&
          absent.screens(prior,false,false,false)["coverage_complete"]==true&&
          absent.data.at("securities").back().at("delisted").is_null(),"absence is not delisting");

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
    data["roster_history"][prior]=2317;reject();
    data["roster_history"][prior]=2318;
    lists[today]["members"]["600000"]="2020-01-01";
    reject();
    data.erase("rosters");
    for(int n=1700;n<2318;++n)stocks[n]["code"]=std::to_string(603000+n-1700);
    reject();
}
// Optional capacity and recovery check. Operates on a new local directory,
// never an existing application or PostgreSQL instance.
void storage_check(const fs::path& source,const fs::path& target){
    using namespace std::chrono;
    check(env("CS_DATABASE_URL").empty()&&fs::create_directory(target),
          "storage check needs a fresh output directory and no CS_DATABASE_URL");
    Store store(target);
    auto start=steady_clock::now();
    auto elapsed=[&]{
        auto now=steady_clock::now();
        auto ms=duration_cast<milliseconds>(now-start).count();
        start=now;
        return ms;
    };
    json report;
    std::string version;
    {
        Market m(import_batch(source),now_cn(),"real");
        report["import_ms"]=elapsed();
        version=m.version;
        store.publish(m,source.string());
        report["publish_ms"]=elapsed();
    }
    std::string restoredSource;
    start=steady_clock::now();
    const auto restored=store.load(restoredSource);
    check(restored&&restoredSource==source.string()&&restored->version==version,"release replay changed");
    report["restore_ms"]=elapsed();
    report["release_id"]=version;
    const auto screen=restored->screens("",false,false,false);
    report["screen_ms"]=elapsed();
    report["listed"]=screen.at("rows").size();
    report["priced"]=screen.at("quote_count");
    report["status_counts"]=screen.at("status_counts");
    auto coverage=restored->coverage("","");
    report["coverage_ms"]=elapsed();
    report["calendar_days"]=coverage.at("days");
    report["companies"]=coverage.at("rows").size();
    std::cout<<report.dump()<<"\n";
}
int main(int argc,char**argv)try{
    if(argc==4&&std::string(argv[2])=="--storage-check"){
        storage_check(argv[1],argv[3]);
        return 0;
    }
    auto raw=import_batch(argc>1?argv[1]:"samples/real");
    if(argc>1) {
        Market market(std::move(raw),now_cn(),"real");
        auto latest=market.screens("",false,false,false);
        std::cout<<market.dates.size()<<" dates, latest "<<latest["date"]<<"\n";
        for(auto& r:latest["rows"])std::cout<<r["code"]<<" "<<r["pe"]<<" "<<r["pb"]<<" "<<r["yield"]<<"\n";
        return 0;
    }
    Market market(raw,now_cn(),"real");
    quote_lookup(raw);
    version_selection();
    paired_valuation(market);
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
    replay(raw);
    mixed_timestamps(raw);
    full_exchange();
    std::cout<<"Two-day sample, 12 cells and point-in-time edge cases passed\n";
    return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}
