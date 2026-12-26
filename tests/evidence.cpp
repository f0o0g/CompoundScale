#include "research/evidence.hpp"
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

using namespace cs;
namespace {
using std::string;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void reject(F action){
    try{action();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("expected invalid code, listing or cutoff to fail");
}
const json& get(const json& report,const string& key){
    for(const auto& entry:report.at("cards"))if(entry.at("id")==key)return entry;
    throw std::runtime_error("missing evidence: "+key);
}
bool has(const json& report,const string& id,const string& part){
    return get(report,id).at("body").get<string>().find(part)!=string::npos;
}
void validate(const json& report){
    std::set<string> ids;
    const auto day=report.at("date").get<string>();
    for(const auto& entry:report.at("cards")){
        check(ids.insert(entry.at("id").get<string>()).second,"duplicate card id");
        for(auto key:{"id","title","body","source","period","pub"})
            check(entry.at(key).is_string()&&entry.at(key)!="","missing evidence metadata");
        check(entry.at("period")<=day&&visible(entry.at("pub").get<string>(),day),"lookahead date");
        check(entry.at("tags").is_array()&&!entry.at("tags").empty(),"tags");
    }
}
}

int main()try{
    auto data=import_batch("samples/real");
    const Market baseline(data,"","real");
    auto old=research_evidence(baseline,"600900","2025-10-30");
    auto fresh=research_evidence(baseline,"600900","");
    validate(old);validate(fresh);
    check(old.at("release_id")==baseline.version&&fresh.at("date")=="2025-10-31","unbound release");
    check(get(old,"income").at("period")=="2025-06-30"&&get(fresh,"income").at("period")=="2025-09-30","after-close leak");
    check(has(old,"valuation","滚动 PE 20.38倍")&&has(fresh,"valuation","滚动 PE 21.05倍"),"PE mismatch");
    check(has(fresh,"valuation","最新 PB 3.11倍")&&has(old,"dividend","滚动股息率 3.31%"),"PB or yield mismatch");
    reject([&]{research_evidence(baseline,"600900","2025-10-29");});
    reject([&]{research_evidence(baseline,"600000","");});

    auto& c=data["securities"][0];
    c["financials"]=json::array();
    c["dividend_since"]="2018-01-01";
    for(int year=2019;year<=2024;year++){
        c["financials"].push_back({{"period",std::to_string(year)+"-12-31"},{"pub",std::to_string(year+1)+"-04-30"},
            {"source","https://example.org/financial"},{"revenue",100e8},{"cost",50e8},{"profit",10e8},
            {"net_profit",12e8},{"ocf",18e8},{"capex",9e8},{"equity",80e8},{"current_assets",31e8},
            {"current_liabilities",20e8},{"liabilities",30e8},{"assets",110e8},{"inventory",7e8},{"receivables",8e8}});
    }
    auto revision=c["financials"].back();
    revision.update({{"pub","2025-10-30"},{"profit",18e8},{"source","https://example.org/revised"}});
    c["financials"].push_back(revision);
    c["earnings"]=json::array({
        json{{"period","2025-09-30"},{"pub","2025-10-30 15:00:00"},{"source","https://example.org/close"},
             {"revenue",75e8},{"net_profit",20e8},{"profit",19e8},{"eps",0.75}},
        json{{"period","2025-09-30"},{"pub","2025-10-31 15:00:01"},{"source","https://example.org/future"},
             {"revenue",90e8},{"net_profit",40e8},{"profit",39e8},{"eps",1.5}}
    });
    const Market extended(data,"","real");
    auto first=research_evidence(extended,"600900","2025-10-30");
    auto second=research_evidence(extended,"600900","");
    validate(first);validate(second);
    check(first.at("cards").size()==12,"incomplete evidence set");
    check(first.dump().find("revised")==string::npos&&second.dump().find("future")==string::npos,"later source exposed");
    check(has(first,"growth","归母净利润 10.00亿元")&&has(second,"growth","归母净利润 18.00亿元"),"revision ignored");
    check(has(first,"income","基本 EPS 0.7500元")&&get(first,"income")["source"]=="https://example.org/close","visible income");
    check(has(first,"assets","流动资产减全部负债 1.00亿元"),"balance sheet");
    check(has(first,"cash","自由现金流 9.00亿元")&&has(first,"five_year","五年自由现金流 45.00亿元"),"cash flow");
    check(has(first,"cycle","2024 年 10.00")&&has(first,"turnover","应收周转天数 29.20天"),"history");
    check(has(first,"returns","毛利率 50.00%")&&has(first,"debt","资产负债率 27.27%"),"quality");

    c["has_h"]=true;
    c["dividend_since"]=nullptr;
    c["shares"][0].update({{"total",1000000},{"a",800000},{"h",200000}});
    c["quotes"][1].update({{"h_price",5},{"fx",0.9},{"h_time","2025-10-31 16:00:00"}});
    c["financials"].erase(c["financials"].begin()+2);
    c["filings"].back()["profit"]=-1000000000000.;
    auto partial=research_evidence(Market(data,"","real"),"600900","");
    check(has(partial,"valuation","缺少沪市收盘时点 H 股报价"),"late H quote");
    check(has(partial,"valuation","亏损")&&has(partial,"dividend","分红记录覆盖不足"),"loss or missing dividend treated as zero");
    check(partial.dump().find("five_year")==string::npos&&has(partial,"cycle","2021 年 缺失"),"gap filled");
    check(partial.dump().find("\"payout\"")==string::npos,"unverified dividends");
    c["delisted"]="2025-10-31";
    reject([&]{research_evidence(Market(data,"","real"),"600900","2025-10-31");});
    std::cout<<"Research evidence: visible revisions, historical metrics, missing inputs and strict A+H passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
