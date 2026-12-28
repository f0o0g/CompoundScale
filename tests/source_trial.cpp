#include "market/source_trial.hpp"
#include <algorithm>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace cs;
using std::string;
static void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static const string day="2025-10-31",close_at=day+" 15:00:00",period="2025-09-30";

static json security(){
    return {{"code","600900"},{"listed","2003-11-18"}};
}
static json base_stock(){
    auto stock=security();
    stock["name"]="fixture";
    stock["quotes"]=json::array({{{"date",day},{"close",10},{"source","fixture close"}}});
    stock["shares"]=json::array({{{"date","2025-07-18"},{"pub","2025-07-11"},{"total",1000},{"a",1000}}});
    stock["filings"]=json::array({
        {{"period","2024-09-30"},{"pub","2024-10-31"},{"profit",60}},
        {{"period","2024-12-31"},{"pub","2025-04-20"},{"profit",100}},
        {{"period",period},{"pub","2025-10-30"},{"profit",75},{"equity",600}}
    });
    stock["dividends"]=json::array();
    return stock;
}
static Market release(const json& stock){
    return Market({{"complete",true},{"source","fixture"},{"as_of",day},
                   {"calendar",{{"source","fixture"},{"dates",json::array({day})}}},
                   {"securities",json::array({stock})}},day+" 16:00:00","real");
}
static json request_for(const Market& market,json stock){
    for(auto table:{"quotes","shares","filings","dividends","dividend_reviews","operations","roster"})
        if(stock.contains(table))for(auto& r:stock.at(table)){
            r["source"]="fixture vendor";
            r["locator"]="page 2";
            r["raw_path"]="fixture.txt";
            r["raw_sha256"]=sha256("fixture");
        }
    json input={{"schema",1},{"provider","fixture vendor"},{"captured_at",day+" 17:00:00"},
                {"terms",{{"annual_cny",0},{"retention",true},{"personal",true},{"cloud",true},
                          {"reference","offline test terms"}}},
                {"units",{{"price","CNY/share"},{"amount","CNY"},{"shares","shares"},
                          {"h_price","HKD/share"},{"fx","CNY/HKD"}}},
                {"originals",{{"fixture.txt",sha256("fixture")}}},{"securities",json::array({stock})}};
    return {{"release_id",market.version},{"date",day},{"sample","20"},{"candidate",input}};
}
static const json& lookup(const json& report,const string& field,const string& key="",const string& table="rows"){
    for(const auto& row:report.at(table))if(row.at("field")==field&&(key.empty()||row.at("key")==key))return row;
    throw std::runtime_error("missing "+table+" entry "+field+" "+key);
}
static void coverage(const json& report,const string& field,int base,int supplemented){
    const auto& row=lookup(report,field,"","metrics");
    if(row.at("base")!=base||row.at("candidate")!=supplemented||row.at("added")!=(base==0?supplemented:0))
        throw std::runtime_error("unexpected coverage "+row.dump());
}
static void rejected(const Market& market,const json& request,const char* why){
    try{source_trial(market,request);}
    catch(const std::invalid_argument&){return;}
    throw std::runtime_error(why);
}

static void filings(){
    auto stock=base_stock();
    stock["filings"][0]["profit"]=nullptr;
    stock["filings"][2]["equity"]=nullptr;
    const auto market=release(stock);
    const auto before=market.data;
    auto other=security();
    other["filings"]=json::array({
        {{"period",period},{"pub",day+" 15:00:01"},{"profit",-11},{"equity",0}},
        {{"period",period},{"pub",day},{"profit",1},{"equity",0}},
        {{"period",period},{"pub",close_at},{"profit",75},{"equity",600}},
        {{"period","2024-09-30"},{"pub","2025-10-29"},{"profit",60}}
    });
    auto request=request_for(market,other);
    request["period"]=period;
    auto report=source_trial(market,request);
    const auto& equity=lookup(report,"equity",period);
    check(equity.at("candidate")==600&&equity.at("candidate_pub")==close_at,"cutoff version");
    check(equity.at("status")=="added"&&equity.at("raw_path")=="fixture.txt","field evidence");
    check(lookup(report,"profit","2024-09-30").at("status")=="added","TTM previous period");
    check(lookup(report,"profit","2024-12-31").at("base")==100,"TTM annual component");
    check(lookup(report,"profit","","summary").at("total")==3,"duplicate filing in denominator");
    coverage(report,"pe",0,1);
    coverage(report,"pb",0,1);
    check(report.at("candidate_sha256")==sha256(request.at("candidate").dump()),"candidate digest");
    for(auto fee:{json(nullptr),json(1)}){
        auto paid=request;
        paid["candidate"]["terms"]["annual_cny"]=fee;
        check(source_trial(market,paid).at("decision")!=report.at("decision"),"unknown or paid vendor recommended");
    }
    request["drill"]="filings";
    rejected(market,request,"drill without permission");
    request["confirmed"]=true;
    const auto drill=source_trial(market,request).at("drill");
    check(drill.at("activated_digest")!=drill.at("before").at("digest"),"candidate routing did not change");
    coverage(drill,"pe",0,1);
    check(drill.at("restored")==true&&drill.at("switched")>0,"rollback");
    check(drill.at("before").at("source_index")==report.at("source_index"),"lost source index");
    std::set<string> failures;
    for(const auto& failure:drill.at("failures")){
        failures.insert(failure.at("reason").get<string>());
        check(failure.at("restored")==true&&failure.at("digest")==drill.at("before").at("digest"),"rollback digest");
    }
    check(failures.size()==3&&market.data==before,"rehearsal changed original release");

    other["filings"][2]["profit"]=76;
    report=source_trial(market,request_for(market,other));
    check(lookup(report,"equity",period).at("status")=="conflict","partial fill from conflicting filing");
    coverage(report,"pb",0,0);
    other["filings"][2]["profit"]=75;
    other["filings"][2]["pub"]="2025-10-29";
    report=source_trial(market,request_for(market,other));
    coverage(report,"pb",0,0);
    other["filings"].push_back({{"period",period},{"pub",close_at},{"cancelled",true}});
    report=source_trial(market,request_for(market,other));
    check(lookup(report,"profit",period).at("status")=="conflict","cancelled filing resurrected");
    coverage(report,"pb",0,0);
}

static void dividends(){
    const auto market=release(base_stock());
    auto other=security();
    const json payment={{"id","annual"},{"year",2024},{"pub","2025-07-11"},{"ex","2025-07-18"},
                        {"paid","2025-07-18"},{"record_a",1000},{"buyback_a",100},{"base_a",900},
                        {"per_ten",1},{"cash_a",90},{"verified",true}};
    const json review={{"since","2024-10-31"},{"until",day},{"pub",close_at},{"verified",true},
                       {"zero",false},{"ids",json::array({"annual"})}};
    other["dividends"]=json::array({payment});
    auto report=source_trial(market,request_for(market,other));
    check(lookup(report,"cash_a").at("status")=="added","missing dividend detail");
    coverage(report,"yield",0,0);
    other["dividend_reviews"]=json::array({review});
    report=source_trial(market,request_for(market,other));
    check(lookup(report,"review").at("status")=="added","verified interval not counted");
    coverage(report,"yield",0,1);
    auto unproven=request_for(market,other);
    unproven["candidate"]["securities"][0]["dividend_reviews"][0].erase("raw_sha256");
    rejected(market,unproven,"review accepted without matching original");

    // A verified second source can confirm a previously unreviewed payment.
    // A signature on a partial event must not validate the free source's cash.
    auto unchecked=base_stock();
    unchecked["dividends"]=json::array({payment});
    unchecked["dividends"][0]["verified"]=false;
    const auto pending=release(unchecked);
    coverage(source_trial(pending,request_for(pending,other)),"yield",0,1);
    auto incomplete=other;
    incomplete["dividends"][0].erase("cash_a");
    incomplete["dividends"][0].erase("per_ten");
    coverage(source_trial(pending,request_for(pending,incomplete)),"yield",0,0);

    // Each half is arithmetically plausible by itself, but together they
    // imply 180 CNY instead of the 90 CNY stated in the original.
    unchecked["dividends"][0].erase("per_ten");
    const auto split=release(unchecked);
    auto& partial=incomplete["dividends"][0];
    for(auto key:{"record_a","buyback_a","base_a"})partial.erase(key);
    partial["per_ten"]=2;
    report=source_trial(split,request_for(split,incomplete));
    check(lookup(report,"per_ten").at("status")=="conflict","cross-source dividend mismatch");
    coverage(report,"yield",0,0);

    auto correction=payment;
    correction["pub"]=day+" 15:00:01";
    correction["cancelled"]=true;
    other["dividends"].push_back(correction);
    coverage(source_trial(market,request_for(market,other)),"yield",0,1);
    other["dividends"][1]["pub"]=day+" 14:59";
    coverage(source_trial(market,request_for(market,other)),"yield",0,0);
    other["dividends"]=json::array({payment});
    auto stock=base_stock();
    stock["dividends"]=json::array({payment});
    stock["dividends"][0]["id"]="legacy";
    const auto existing=release(stock);
    report=source_trial(existing,request_for(existing,other));
    check(lookup(report,"ex","annual").at("status")=="conflict","same distribution counted twice");
    coverage(report,"yield",0,0);
    for(auto field:{"cash_a","base_a","buyback_a"}){
        auto bad=other;
        bad["dividends"][0][field]=111;
        rejected(market,request_for(market,bad),"inconsistent dividend components accepted");
    }
    other["dividends"]=json::array();
    auto& zero=other["dividend_reviews"][0];
    zero["ids"]=json::array();
    zero["zero"]=true;
    coverage(source_trial(market,request_for(market,other)),"yield",0,1);
    zero["verified"]=false;
    coverage(source_trial(market,request_for(market,other)),"yield",0,0);
}

static void capital(){
    auto stock=base_stock();
    stock["shares"]=json::array();
    const auto market=release(stock);
    auto other=security();
    const json change={{"date","2025-07-18"},{"pub","2025-07-11"},{"total",1000},{"a",1000}};
    other["shares"]=json::array({change,
        {{"date","2025-11-01"},{"pub","2025-10-30"},{"total",1200}},
        {{"date","2025-07-18"},{"pub",day+" 15:00:01"},{"cancelled",true}}});
    auto report=source_trial(market,request_for(market,other));
    check(lookup(report,"total").at("candidate")==1000,"premature change or after-hours withdrawal");
    coverage(report,"pe",0,1);
    coverage(report,"pb",0,1);
    other["shares"][2]["pub"]=close_at;
    coverage(source_trial(market,request_for(market,other)),"pe",0,0);
    other["shares"]=json::array({change});
    stock["shares"].push_back({{"date","2025-07-18"},{"pub",close_at},{"cancelled",true}});
    const auto revoked=release(stock);
    report=source_trial(revoked,request_for(revoked,other));
    check(lookup(report,"total").at("status")=="conflict","revived cancelled capital");
    coverage(report,"pe",0,0);
    other["shares"][0]["h"]=1;
    rejected(market,request_for(market,other),"known share classes exceed total");
    other["shares"][0].erase("total");
    other["shares"][0].erase("a");
    const auto unclassified=release(base_stock());
    report=source_trial(unclassified,request_for(unclassified,other));
    check(lookup(report,"h").at("status")=="conflict","combined share classes exceed total");
}

static void whole_company(){
    auto stock=base_stock();
    stock["has_h"]=true;
    stock["shares"][0]["a"]=800;
    stock["shares"][0]["h"]=200;
    const auto market=release(stock);
    auto other=security();
    other["quotes"]=json::array({{{"date",day},{"close",10},{"h_price",8},{"h_time",close_at},
                                  {"fx",0.9},{"fx_time",day+" 14:58"}}});
    auto report=source_trial(market,request_for(market,other));
    coverage(report,"pe",1,1);
    coverage(report,"whole_pe",0,1);
    for(auto key:{"h_time","fx_time"}){
        auto late=other;
        late["quotes"][0][key]=day+" 15:00:01";
        report=source_trial(market,request_for(market,late));
        check(lookup(report,key).at("status")=="conflict","late H or FX accepted");
        coverage(report,"whole_pe",0,0);
    }
    other["quotes"][0]["close"]=11;
    report=source_trial(market,request_for(market,other));
    check(lookup(report,"close").at("status")=="conflict","A close disagreement");
    coverage(report,"whole_pe",0,0);
    stock["quotes"]=json::array();
    const auto unpriced=release(stock);
    other["quotes"][0].erase("fx_time");
    report=source_trial(unpriced,request_for(unpriced,other));
    coverage(report,"whole_pe",0,0);
}

static void identity(){
    const auto market=release(base_stock());
    auto other=security();
    const json output={{"period",period},{"pub",close_at},{"field","generation"},
                       {"scope","group"},{"unit","kWh"},{"value",2000}};
    other["operations"]=json::array({output});
    auto report=source_trial(market,request_for(market,other));
    check(lookup(report,"generation").at("status")=="added","missing operating field");
    coverage(report,"pe",1,1);
    auto operating=base_stock();
    operating["operations"]=other["operations"];
    operating["operations"][0]["unit"]="MWh";
    const auto units=release(operating);
    report=source_trial(units,request_for(units,other));
    const auto& generation=lookup(report,"generation");
    check(generation.at("status")=="conflict"&&generation.at("free_unit")=="MWh"&&
          generation.at("candidate_unit")=="kWh","equal operating values with unequal units");
    auto segment=other;
    segment["operations"][0]["scope"]="segment";
    report=source_trial(units,request_for(units,segment));
    check(lookup(report,"generation","","summary").at("total")==2,"different operating scopes merged");
    auto relisted=other;
    relisted["listed"]="2008-01-02";
    report=source_trial(market,request_for(market,relisted));
    check(lookup(report,"listed").at("status")=="conflict","new listing matched old code");
    check(lookup(report,"generation").at("candidate").is_null(),"cross-listing merge");
    other["roster"]=json::array({{{"date",day},{"member",false}}});
    auto request=request_for(market,other);
    report=source_trial(market,request);
    check(lookup(report,"generation").at("status")!="added","inactive candidate counted");
    request["confirmed"]=true;
    request["drill"]="operations";
    rejected(market,request,"inactive operation switched");
    auto stock=base_stock();
    stock["delisted"]="2025-10-30";
    const auto inactive=release(stock);
    report=source_trial(inactive,request_for(inactive,other));
    check(report.at("active")==0&&report.at("metrics").empty(),"delisted control in valuation");
    for(const auto& row:report.at("rows"))check(row.at("group")=="roster","delisted control compared beyond identity");
}

static void guards(){
    const auto market=release(base_stock());
    auto other=security();
    other["quotes"]=json::array({{{"date",day},{"close",10}}});
    const auto request=request_for(market,other);
    auto invalid=[&](const char* path,json value){
        auto bad=request;
        bad.at(json::json_pointer(path))=std::move(value);
        rejected(market,bad,path);
    };
    invalid("/release_id","stale");
    invalid("/date","2025-10-30");
    invalid("/sample","21");
    invalid("/candidate/terms/personal",false);
    invalid("/candidate/terms/retention",nullptr);
    invalid("/candidate/terms/reference","");
    auto injected=request;
    injected["candidate"]["securities"][0]["quotes"][0]["token"]="unexpected";
    rejected(market,injected,"arbitrary metadata accepted");
    invalid("/candidate/units/amount","USD");
    invalid("/candidate/captured_at",day+" 14:59:59");
    invalid("/candidate/securities/0/quotes/0/close",0);
    invalid("/candidate/securities/0/quotes/0/raw_sha256",string(64,'0'));
    auto bad=request;
    bad["period"]="2025-12-31";
    rejected(market,bad,"future period accepted");
    bad["period"]="2025-09-29";
    rejected(market,bad,"non-quarter accepted");
    bad=request;
    bad["candidate"]["securities"][0]["quotes"][0]["adjusted"]=true;
    rejected(market,bad,"adjusted close accepted");
    other["filings"]=json::array({
        {{"period",period},{"pub",close_at},{"profit",70}},
        {{"period",period},{"pub",day+"T15:00"},{"profit",80}}
    });
    rejected(market,request_for(market,other),"equivalent timestamp not deduplicated");
    other["filings"][1]["pub"]=day+" 17:00:01";
    rejected(market,request_for(market,other),"data published after capture accepted");
}

static void sampling(){
    auto batch=release(base_stock()).data;
    auto& stocks=batch["securities"];
    for(int i=0;i<100;++i){
        auto stock=base_stock();
        stock["code"]=std::to_string((i%2?688000:600000)+i);
        stocks.push_back(std::move(stock));
    }
    const Market ordered(batch,close_at,"real");
    std::reverse(stocks.begin(),stocks.end());
    const Market reversed(batch,close_at,"real");
    for(const string size:{"20","100","all"}){
        const int count=size=="all"?101:std::stoi(size);
        auto request=request_for(ordered,security());
        request["sample"]=size;
        const auto paired=source_trial(ordered,request);
        check(paired.at("count")==count&&paired.at("active")==count,"provider biased sample size");
        check(lookup(paired,"pe","","metrics").at("total")==count,"metric denominator");
        request["release_id"]=reversed.version;
        request.erase("candidate");
        const auto baseline=source_trial(reversed,request);
        auto codes=[](const json& report){
            std::set<string> out;
            for(const auto& row:report.at("rows"))if(row.at("field")=="listed")out.insert(row.at("code").get<string>());
            return out;
        };
        const auto selected=codes(paired);
        check(selected.contains("600900")&&selected==codes(baseline),"archive order or candidate biased sample");
    }
}

static void period_and_routing(){
    auto stock=base_stock();
    stock["filings"][1]["equity"]=800;
    stock["filings"][2]["equity"]=nullptr;
    const auto market=release(stock);
    auto other=security();
    other["quotes"]=stock.at("quotes");
    other["roster"]=json::array({{{"date",day},{"member",true}}});
    other["filings"]=json::array({{{"period",period},{"pub",close_at},{"equity",630}}});
    auto request=request_for(market,other);
    request["confirmed"]=true;
    request["drill"]="quotes";
    auto report=source_trial(market,request);
    coverage(report,"pb",0,1);
    coverage(report.at("drill"),"pb",0,0);
    check(report.at("history").at("candidate").at("roster_days")==1,"missing candidate roster");
    check(report.at("history").at("candidate").at("priced")==1,"missing candidate price");
    check(report.at("history").at("base").at("roster_days")==0,"listing treated as roster");
    request["period"]="2024-12-31";
    coverage(source_trial(market,request),"pb",1,1);
    request["period"]="2025-06-30";
    report=source_trial(market,request);
    coverage(report,"pb",0,0);
    coverage(report,"pe",0,0);
}

int main()try{
    const Market market(import_batch("samples/real"),"2025-10-31 16:00:00","real");
    const json request={{"release_id",market.version},{"date","2025-10-31"},{"sample","20"}};
    const auto baseline=source_trial(market,request);
    check(baseline.at("count")==1&&baseline.at("active")==1,"sample size");
    check(baseline.at("provider")==""&&!baseline.at("rows").empty(),"free baseline without provider");
    check(baseline.at("source_index").at("release_id")==market.version,"release provenance");
    check(baseline.at("cutoff_at")=="2025-10-31 15:00:00","close cutoff");
    filings();
    dividends();
    capital();
    whole_company();
    identity();
    guards();
    period_and_routing();
    sampling();
    return 0;
}catch(const std::exception& e){
    std::cerr<<e.what()<<'\n';
    return 1;
}
