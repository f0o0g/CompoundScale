#include "research/fiscal.hpp"
#include <cmath>
#include <stdexcept>
#include <iostream>

using namespace cs;
void expect(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void near(const json& a,double b){expect(a.is_number()&&std::abs(a.get<double>()-b)<1e-8,"value mismatch");}
template<class F> void deny(F fn){
    try{fn();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("invalid request was accepted");
}

int main(){
    auto raw=import_batch("samples/real");
    auto& stock=raw["securities"][0];
    stock["earnings"]=json::array();
    auto add=[&](std::string period,std::string pub,double rev,double net,double parent,double eps){
        stock["earnings"].push_back({{"period",period},{"pub",pub},{"revenue",rev*1e8},
            {"net_profit",net*1e8},{"profit",parent*1e8},{"eps",eps},{"source","synthetic"}});
    };
    add("2025-09-30","2025-10-31 15:00:00",60,9,8,.8);
    add("2025-09-30","2025-10-31 15:00:01",60,9,99,.9);
    add("2025-09-30","2025-10-31",60,9,98,.9);
    Market m(raw,"","real");
    json s=json::object();
    auto run=[&](std::string action,const json& req){return fiscal(m,s,action,req,{});};
    json identity={{"code","600900"},{"release_id",m.version},{"period","2025-09-30"},{"date","2025-10-31"}};
    auto ctx=run("context",identity);
    near(ctx["actual"]["profit"],8);
    expect(ctx["target_year"]==2025&&ctx["stage"]=="Q3","Q3 anchor");
    auto annual=identity;
    annual["period"]="2024-12-31";
    auto fy=run("context",annual);
    expect(fy["target_year"]==2025&&fy["stage"]=="FY"&&fy["snapshot_id"]!=ctx["snapshot_id"],"FY anchor");
    auto input=identity;
    json manual={{"field","profit"},{"period","2025-09-30"},{"value",81000},{"unit","万元"},
        {"pub","2025-10-30"},{"source","合成报告"},{"locator","合并表"}};
    input["manual"]=json::array({manual});
    deny([&]{run("context",input);});
    auto& r=input["manual"][0];
    r["reason"]="另附更正依据";
    auto adjusted=run("context",input);
    near(adjusted["actual"]["profit"],8.1);
    expect(adjusted["snapshot_id"]!=ctx["snapshot_id"],"evidence binding");
    r["basis"]="quarter";
    deny([&]{run("context",input);});
    r["basis"]="cumulative";r["pub"]="2025-10-31";
    deny([&]{run("context",input);});
    r["pub"]="2025-10-30";r["code"]="601600";
    deny([&]{run("context",input);});

    auto scenario=[](double margin,double cash){
        return json{{"method","margin"},{"revenue",20},{"parent_margin",margin},{"net_margin",12},
            {"shares_yi",10},{"preference",0},{"dividends",json::array({{{"year",2025},{"id","final"},
            {"share_class","A"},{"status","forecast"},{"amount",cash},{"shares_yi",10},
            {"ex_date","2026-10-28"},{"pay_date","2026-10-31"}}})}};
    };
    json draft={{"scenarios",{{"base",scenario(12,2.5)},{"bear",scenario(5,1.5)},{"bull",scenario(15,3)}}}};
    auto req=identity;
    req.update({{"revision",0},{"snapshot_id",ctx["snapshot_id"]},{"draft",draft}});
    auto first=run("evaluate",req);
    near(first["result"]["scenarios"]["base"]["eps"],1.04);
    req["draft"]["scenarios"]["base"]["parent_margin"]=11;
    req.update({{"request_id","save-1"},{"confirmed",true},{"review_hash",first["review_hash"]}});
    deny([&]{run("save",req);});
    auto second=run("evaluate",req);
    near(second["result"]["scenarios"]["base"]["eps"],1.02);
    req["review_hash"]=second["review_hash"];
    req["draft"]["note"]="不影响计算";
    auto v=run("save",req);
    expect(run("save",req)==v,"idempotent save");
    req["request_id"]="other";
    deny([&]{run("save",req);});
    json prices={{"target_date","2026-10-31"},{"ex_dividend",true},{"pe",{{"base",10},{"bear",9}}},
                 {"pe_reason","按周期调整"},{"safety_pct",20},{"return_pct",10},{"reduce_pct",6},{"exit_pct",3}};
    json quote={{"request_id","price-1"},{"id",v.at("id")},{"code","600900"},{"release_id",m.version},
                {"target_year",2025},{"date","2025-10-31"},{"review_hash",v.at("review_hash")},{"prices",prices}};
    for(auto k:{"share_class","listed","period","snapshot_id"})quote[k]=ctx.at(k);
    quote["review_id"]=v.at("review_id");
    deny([&]{run("price",quote);});
    quote["confirmed"]=true;quote["target_year"]=2026;
    deny([&]{run("price",quote);});
    quote["target_year"]=2025;
    for(auto k:{"share_class","listed","period","snapshot_id","review_id"}){
        auto other=quote;
        other[k]="other";
        deny([&]{run("price",other);});
        other.erase(k);
        deny([&]{run("price",other);});
    }
    auto plan=run("price",quote);
    near(plan["valuation"]["target_price"],10.2);
    near(plan["valuation"]["buy_limit"],7.5);
    expect(run("price",quote)==plan,"price idempotence");
    req["revision"]=1;
    auto revised=run("save",req);
    quote["request_id"]="price-2";
    deny([&]{run("price",quote);});
    expect(run("versions",identity)["stats"].empty(),"no evidence, no scores");

    // An AI recommendation for an annual average cannot be reinterpreted
    // as beginning shares. Keep the exact selected evidence on adoption.
    {
        json isolated=json::object();
        const auto card="filing-2025-09-30";
        isolated["fiscal_ai"]["test"]={{"purpose","analysis"},{"snapshot_id",ctx.at("snapshot_id")},
            {"mode","live"},{"method","margin"},{"suggestions",json::array({{
                {"field","shares_yi"},{"scenario","base"},{"status","valid"},{"value",10},
                {"refs",json::array({{{"id",card}}})}}})}};
        auto q=req;
        q["revision"]=0;
        q["draft"]["ai_id"]="test";
        auto& item=q["draft"]["review"]["base.shares_yi"];
        item={{"action","adopt"},{"locked",true},{"reason",""},{"evidence_ids",json::array()}};
        auto submit=[&](){
            q["review_hash"]=fiscal(m,isolated,"evaluate",q,{}).at("review_hash");
            return fiscal(m,isolated,"save",q,{});
        };
        deny(submit);
        item["evidence_ids"].push_back(card);
        auto& base=q["draft"]["scenarios"]["base"];
        base["share_changes"]=json::array({{{"date","2025-06-01"},{"delta",1}}});
        deny(submit);
        base.erase("share_changes");
        expect(submit().at("review").at("base.shares_yi").at("final")==10,"AI annual shares retained");
    }

    // Advance the independent observation batch. First and corrected EPS must
    // remain distinct; missing payments are never settled at zero.
    add("2025-12-31","2026-03-01",81,12,10,1);
    add("2025-12-31","2026-03-12",83,13,11,1.1);
    raw["as_of"]="2026-03-13";
    stock["quotes"].push_back({{"date","2026-03-13"},{"close",30}});
    Market observed(raw,"","real");
    auto history=fiscal(observed,s,"versions",identity,{});
    expect(history["stats"].empty(),"no retrospective scores");
    auto& saved=s["fiscal_versions"];
    saved[0]["saved_at"]="2025-10-31 15:01:00";
    saved[1]["saved_at"]="2025-10-31 15:02:00";
    s["fiscal_ai"]["first"]={{"id","first"},{"snapshot_id",ctx["snapshot_id"]},{"saved_at","2025-10-31 15:01:30"},
        {"first_valid",true},{"mode","live"},{"forecast",first["result"]}};
    history=fiscal(observed,s,"versions",identity,{});
    auto& reviews=history["reviews"];
    expect(!reviews[0]["included"].get<bool>()&&reviews[1]["included"].get<bool>(),"single confirmed per snapshot");
    near(reviews[1]["actual"]["eps"],1);
    near(reviews[1]["revisions"][0]["eps"],1.1);
    near(reviews[1]["errors"]["manual"]["eps"],.02);
    near(reviews[1]["paired"]["eps"]["manual_minus_ai"],-.02);
    expect(reviews[1]["actual"]["dps"].is_null()&&!history["stats"].empty(),"dividends pending");
    bool checked=false;
    for(const auto& metric:history.at("stats"))if(metric.at("method")=="manual"&&metric.at("field")=="eps"){
        checked=true;near(metric.at("mae"),.02);near(metric.at("coverage"),100);
        expect(metric.at("count")==1,"deduplicated scores");
    }
    expect(checked,"missing metric");
    std::cout<<"Fiscal context, review, idempotent versioning, PE, payment dates and matched scores passed\n";
}
