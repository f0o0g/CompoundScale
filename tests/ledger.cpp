#include "portfolio/ledger.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace cs;
namespace {
using std::string;
void check(bool ok,const char* msg){
    if(!ok)throw std::runtime_error(msg);
}
void near(const json& value,double amount){
    if(!value.is_number()||std::abs(value.get<double>()-amount)>1e-7)
        throw std::runtime_error("Expected "+std::to_string(amount)+", got "+value.dump());
}
json trade(string kind,int count,double price,double fee=0,string day="2025-10-30",string code="600900"){
    return {{"action","add"},{"date",day},{"code",code},{"kind",kind},{"shares",count},{"price",price},{"fee",fee}};
}
json dividend(double amount,string day="2025-10-31"){
    return {{"action","add"},{"date",day},{"code","600900"},{"kind","dividend"},{"amount",amount}};
}
void reject(const Market& m,json& b,json change){
    const auto old=b;
    try{ledger_change(m,b,change);}catch(const std::invalid_argument&){
        check(b==old,"rejected edit mutated the book");
        return;
    }
    throw std::runtime_error("invalid change accepted: "+change.dump());
}
json group(const json& v,string kind,string label){
    for(const auto& g:v.at("groups"))
        if(g.at("kind")==kind&&g.at("label")==label)return g;
    throw std::runtime_error("missing group "+label);
}
}

int main()try{
    auto raw=import_batch("samples/real");
    Market m(raw,"","real");
    json b;
    const auto empty=ledger_view(m,b);
    check(empty.at("positions").empty()&&empty.at("summary").at("return_pct").is_null(),"empty book");
    near(empty["summary"]["value"],0);
    reject(m,b,trade("sell",1,5));
    reject(m,b,trade("adjust",1,0));
    reject(m,b,dividend(5));
    reject(m,b,trade("buy",0,10));
    reject(m,b,trade("buy",100,1.012));
    reject(m,b,trade("buy",100,10,-1));
    reject(m,b,trade("buy",100,10,0,"2025-11-01"));
    reject(m,b,trade("buy",100,10,0,"2025-10-30","601600"));
    reject(m,b,trade("buy",100,10,0,"1990-01-01"));
    auto bad=trade("buy",1,1);
    bad["shares"]=1.5;
    reject(m,b,bad);
    reject(m,b,trade("buy",1000000000,1e10));

    ledger_change(m,b,trade("buy",50,20,1));
    ledger_change(m,b,trade("buy",100,10,1,"2025-10-29"));
    ledger_change(m,b,trade("sell",50,15,2));
    ledger_change(m,b,dividend(15.01));
    auto v=ledger_view(m,b);
    const auto s=v.at("summary");
    near(s["invested"],2002);near(s["cost"],1334.67);near(s["fees"],4);
    near(s["realized"],80.67);near(s["value"],2810);near(s["unrealized"],1475.33);
    near(s["dividends"],15.01);near(s["profit"],1571.01);near(s["return_pct"],1571.01/2002*100);
    near(v["positions"][0]["avg_cost"],13.3467);
    near(v["transactions"][1]["realized"],80.67);
    near(v["transactions"][1]["cash_flow"],748);
    near(v["transactions"][2]["cash_flow"],-1001);
    check(v["transactions"][2]["seq"]==1&&v["transactions"][3]["seq"]==2,"chronological replay");
    auto id=v["transactions"][2]["id"];
    auto edit=trade("buy",50,20,1);edit.update({{"action","update"},{"id",id},{"memo","replay"}});
    ledger_change(m,b,edit);
    auto first=ledger_view(m,b)["transactions"][2];
    check(first.at("seq")==1&&first.at("memo")=="replay"&&first.at("id")==id,"stable edit");
    reject(m,b,trade("sell",101,1));
    reject(m,b,trade("adjust",-100,0));
    reject(m,b,trade("adjust",0,0));
    ledger_change(m,b,trade("adjust",100,0));
    ledger_change(m,b,trade("adjust",-50,0));
    auto adjusted=ledger_view(m,b);
    near(adjusted["summary"]["cost"],1334.67);
    near(adjusted["summary"]["fees"],4);
    near(adjusted["positions"][0]["shares"],150);
    ledger_change(m,b,trade("sell",150,12,2));
    // Actual credit may post after the last sale.
    auto closed=ledger_view(m,b);
    near(closed["summary"]["cost"],0);near(closed["summary"]["profit"],559.01);
    near(closed["summary"]["realized"],544);near(closed["summary"]["fees"],6);
    check(closed["groups"].empty()&&closed["positions"][0]["avg_cost"].is_null(),"closed holding");
    reject(m,b,{{"action","delete"},{"id",id}});
    edit["date"]="2025-10-31";
    reject(m,b,edit);
    ledger_change(m,b,{{"action","delete"},{"id",closed.at("transactions").at(0).at("id")}});
    near(ledger_view(m,b).at("summary").at("dividends"),0);

    json round;
    ledger_change(m,round,trade("buy",2,1,0.01));
    ledger_change(m,round,trade("sell",1,1));
    near(ledger_view(m,round)["summary"]["realized"],-0.01);
    ledger_change(m,round,trade("sell",1,1));
    near(ledger_view(m,round)["summary"]["cost"],0);
    near(ledger_view(m,round)["summary"]["realized"],-0.01);

    auto& companies=raw["securities"];
    auto stock=companies.at(0);
    stock["industry"]="power";stock["quotes"][1]["close"]=10;
    companies[0]=stock;
    stock["code"]="601600";stock["name"]="B";stock["industry"]="metal";
    companies.push_back(stock);
    stock["code"]="600001";stock["name"]="C";stock["quotes"][1]["close"]=20;
    companies.push_back(stock);
    Market multiple(raw,"","real");
    json split=json::object();
    for(auto symbol:{"600900","601600","600001"}){
        ledger_change(multiple,split,trade("buy",10,10,0,"2025-10-30",symbol));
        if(string(symbol)!="601600")
            ledger_change(multiple,split,{{"action","risk"},{"code",symbol},{"risk"," shared "}});
    }
    auto limits=json{{"action","limits"},{"stock",50},{"industry",74.99},{"risk",50}};
    ledger_change(multiple,split,limits);
    auto result=ledger_view(multiple,split);
    near(result["summary"]["value"],400);
    near(group(result,"industry","metal").at("weight_pct"),75);
    check(group(result,"industry","metal")["exceeded"]==true,"sector limit");
    auto shared=group(result,"risk","shared");
    check(shared["exceeded"]==true&&shared["count"]==2,"risk limit");
    near(shared["value"],300);
    check(group(result,"stock","C")["exceeded"]==false,"equal to limit");
    limits["risk"]=101;reject(multiple,split,limits);
    limits["risk"]=0;ledger_change(multiple,split,limits);
    ledger_change(multiple,split,{{"action","risk"},{"code","600900"},{"risk",""}});
    near(group(ledger_view(multiple,split),"risk","shared")["weight_pct"],50);

    // A stale quote is insufficient if the day's roster excludes the holding.
    auto withRoster=raw;
    withRoster["rosters"]["2025-10-31"]={{"source","fixture"},{"members",{
        {"601600",companies[1].at("listed")},{"600001",companies[2].at("listed")}}}};
    Market restricted(withRoster,"","real");
    json historical=split;
    auto unpriced=ledger_view(restricted,historical);
    check(unpriced.at("missing")==json::array({"600900"})&&unpriced["summary"]["value"].is_null(),
          "off-roster stock was valued using a stale quote");
    near(unpriced["summary"]["cost"],300);
    reject(restricted,historical,trade("buy",1,10,0,"2025-10-31"));
    reject(restricted,historical,trade("sell",1,10,0,"2025-10-31"));
    ledger_change(restricted,historical,trade("buy",1,10,0,"2025-10-30"));
    ledger_change(restricted,historical,dividend(1.23));
    near(ledger_view(restricted,historical)["summary"]["dividends"],1.23);

    companies[2]["quotes"][1]["close"]=nullptr;
    auto missing=ledger_view(Market(raw,"","real"),split);
    check(missing["missing"]==json::array({"600001"}),"missing price");
    for(auto key:{"value","profit","return_pct","unrealized"})check(missing["summary"][key].is_null(),"strict pricing");
    for(const auto& row:missing.at("positions"))check(row.at("weight_pct").is_null(),"partial denominator");
    for(const auto& row:missing.at("groups"))
        check(row.at("weight_pct").is_null()&&row.at("exceeded")==false,"no false concentration");
    near(missing["summary"]["cost"],300);
    companies[2]["quotes"][1]["close"]=20;
    companies[2]["quotes"][1]["status"]="untraded";
    auto stale=ledger_view(Market(raw,"","real"),split);
    check(stale["missing"]==missing["missing"]&&stale["summary"]["value"].is_null()&&
          stale["summary"]["profit"].is_null(),"untraded last price must not value positions");
    companies[2]["quotes"][1].erase("status");
    companies[2]["quotes"][1]["date"]="2025-11-03";
    raw["as_of"]="2025-11-03";
    Market weekend(raw,"","real");
    reject(weekend,split,trade("buy",1,10,0,"2025-11-01"));
    ledger_change(weekend,split,dividend(1.23,"2025-11-01"));
    near(ledger_view(weekend,split)["summary"]["dividends"],1.23);
    std::cout<<"Ledger replay, basis, dividends, adjustments, exposure and missing prices passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
