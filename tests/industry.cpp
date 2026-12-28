#include "research/industry.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace cs;
namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void near(const json& n,double expected){
    check(n.is_number()&&std::abs(n.get<double>()-expected)<1e-7,"industry calculation mismatch");
}
json request(const std::string& code,int mode){
    json inputs={{"mode",mode}};
    for(const auto& f:industry_fields(code,mode))inputs[f.at("key").get<std::string>()]=f.at("example");
    return {{"code",code},{"inputs",inputs},{"shock_a",10},{"shock_b",10},
            {"date","2025-10-30"},{"year",2024},{"quarters",3},{"source","test"},{"confirmed",true}};
}
template<class F>void reject(F fn){
    try{fn();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("accepted invalid industry input");
}
}
int main()try{
    auto data=import_batch("samples/real");
    auto water=data.at("securities").at(0);
    json q={{"period","2024-09-30"},{"pub","2025-10-30 15:00:00"},{"revenue",640e8},
            {"profit",240e8},{"net_profit",250e8},{"eps",nullptr},{"source","test"}};
    auto revision=q;
    revision.update({{"pub","2025-10-30 15:01:00"},{"profit",242e8}});
    auto annual=q;
    annual.update({{"period","2024-12-31"},{"pub","2025-10-30"},{"profit",-2e8},{"net_profit",0}});
    water["earnings"]=json::array({revision,q,annual});
    auto metal=water;
    metal["code"]="601600";metal["earnings"]=json::array();
    data["securities"]=json::array({water,metal});
    const Market market(data,"","real");
    auto old=industry_context(market,"600900","2025-10-30");
    check(old["reports"].size()==1,"look-ahead");
    near(old["reports"][0]["profit"],240);
    auto current=industry_context(market,"600900","2025-10-31");
    check(current["reports"].size()==2,"missing visible revision");
    auto historical=data;
    historical["calendar"]={{"source","test"},{"dates",json::array({"2003-11-17","2025-10-29","2025-10-30","2025-10-31"})}};
    historical["rosters"]["2025-10-29"]={{"source","test"},{"members",{{"601600",metal.at("listed")}}}};
    const Market limited(historical,"","real");
    check(industry_context(limited,"600900","2025-10-30").at("dates")==json::array({"2025-10-30","2025-10-31"}),
          "industry date picker offered pre-listing or off-roster sessions");
    reject([&]{industry_context(limited,"600900","2003-11-17");});
    reject([&]{industry_context(limited,"600900","2025-10-29");});
    near(current["reports"][1]["profit"],242);
    check(current["reports"][1]["eps"].is_null(),"missing EPS became zero");
    const json cash={{"da",10},{"capex",20},{"wc",-4},{"net_debt",-7},{"other",3}};
    for(auto code:{"600900","601600"})for(int mode=0;mode<=2;++mode){
        auto b=request(code,mode);
        auto result=industry_evaluate(b);
        check(result["grid"].size()==9&&result["grid"][4]["annual"]==result["annual"],"sensitivity grid");
        auto& x=b["inputs"];
        auto n=[&](const char* k){return x.at(k).get<double>();};
        const double sales=result.at("revenue").get<double>();
        const double pretax=sales-result.at("cost").get<double>()-n("expenses")-n("finance")+n("other");
        const double net=pretax-std::max(0.,pretax)*n("tax_pct")/100-n("tax_adjustment");
        const double profit=n("ytd_parent")+net-n("minority");
        near(result["annual"]["revenue"],sales+n("ytd_revenue"));
        near(result["annual"]["net_profit"],net+n("ytd_total"));
        near(result["annual"]["profit"],profit);
        near(result["annual"]["eps"],(profit-n("preference"))/n("shares_yi"));
        check(!result.contains("cash"),"missing optional FCFE should stay absent");
        x["preference"]=5;
        b["cash_inputs"]=cash;
        auto withCash=industry_evaluate(b);
        const double fcfe=profit-5+10-20+4-7+3;
        const double dividends=std::max(0.,profit-5)*n("payout_pct")/100;
        auto& flow=withCash["cash"];
        near(flow["fcfe"],fcfe);
        near(flow["per_share"],fcfe/n("shares_yi"));
        near(flow["dividends"],dividends);
        near(flow["surplus"],fcfe-dividends);
        check(dividends>0,"positive dividend fixture");
        near(flow["coverage"],fcfe/dividends);
        check(!withCash["grid"][4].contains("cash")&&!withCash["annual"].contains("cash"),"FCFE baseline only");
        b["cash_inputs"]["capex"]=1e7;
        check(industry_evaluate(b)["cash"]["coverage"]<0,"negative FCFE was clipped");
        x["payout_pct"]=0;
        check(industry_evaluate(b)["cash"]["coverage"].is_null(),"zero dividend coverage");
        b["shock_a"]=101;reject([&]{industry_evaluate(b);});
        b["shock_a"]=10;x["shares_yi"]=0;reject([&]{industry_evaluate(b);});
    }
    auto b=request("600900",0);
    b["release_id"]=market.version;
    auto rejectCash=[&](const json& invalid){
        auto bad=b;bad["cash_inputs"]=invalid;
        reject([&]{industry_evaluate(bad);});
    };
    rejectCash(nullptr);
    auto missing=cash;missing.erase("wc");rejectCash(missing);
    auto extra=cash;extra["bonus"]=1;rejectCash(extra);
    auto replaced=missing;replaced["bonus"]=0;rejectCash(replaced);
    for(auto key:{"da","capex","wc","net_debt","other"}){
        auto bad=cash;
        bad[key]=1e7+1;rejectCash(bad);
        bad[key]=-1e7-1;rejectCash(bad);
        bad[key]=std::numeric_limits<double>::infinity();rejectCash(bad);
        bad[key]="5";rejectCash(bad);
    }
    for(auto key:{"da","capex"}){auto bad=cash;bad[key]=-1;rejectCash(bad);}
    json state={{"runs",json::array({json{{"id","mock"},{"code","600900"},{"mode","mock"},
        {"cutoff","2025-10-30"},{"year",2024},{"quarters",3},{"industry_mode",0},{"analysis","test"}}})}};
    for(auto key:{"confirmed","example","source","release_id","year","run_id"}){
        auto bad=b;
        json invalid={{"confirmed",false},{"example",true},{"source"," "},{"release_id","stale"},
                      {"year",2026},{"run_id","mock"}};
        bad[key]=invalid.at(key);
        reject([&]{industry_save(market,state,bad);});
    }
    auto withRun=b,linked=state;
    withRun["run_id"]="mock";
    linked["runs"][0].update({{"mode","live"},{"release_id","different-release"}});
    reject([&]{industry_save(market,linked,withRun);});
    linked["runs"][0]["release_id"]=market.version;
    check(industry_save(market,linked,withRun).at("release_id")==market.version,"matching advice release");
    auto one=industry_save(market,state,b);
    check(!one.at("manual").get<bool>()&&one.at("version")==1,"official reference");
    check(industry_evaluate(one).at("annual")==one.at("annual"),"replay");
    check(!one.contains("cash_inputs")&&!one.contains("cash"),"legacy fields changed");
    b["inputs"]["ytd_parent"]=241;
    b["cash_inputs"]=cash;b["cash"]={{"fcfe",999999}};
    auto two=industry_save(market,state,b);
    check(two.at("manual").get<bool>()&&two.at("version")==2,"manual revision");
    check(two.at("cash_inputs")==cash&&two.at("cash")!=b["cash"],"server must recalculate FCFE");
    check(industry_evaluate(two).at("cash")==two.at("cash"),"FCFE version replay");
    state["industry"]["600900"][0]["saved_at"]="2025-11-01 10:00:00";
    auto rows=industry_versions(market,state,"600900").at("versions");
    check(rows.size()==2&&rows[1]["id"]==one["id"]&&rows[0]["retrospective"]==true,"revision history");
    const double delta=one["annual"]["profit"].get<double>()+2;
    near(rows[1]["errors"]["profit"]["delta"],delta);
    near(rows[1]["errors"]["profit"]["pct"],delta*50);
    check(rows[1]["errors"]["net_profit"]["pct"].is_null()&&rows[1]["errors"]["eps"]["delta"].is_null(),"undefined comparison");
    check(rows[0]["cash"]==two["cash"]&&!rows[1].contains("cash"),"cash history isolation");
    // The original annual filing was available before the later vendor snapshot.
    auto history=state;
    auto& saved=history["industry"]["600900"][0];
    saved["date"]="2025-04-29";saved["saved_at"]="2025-05-05 09:00:00";
    auto filed=industry_versions(market,history,"600900")["versions"][0];
    check(filed["first_pub"]=="2025-04-30"&&filed["retrospective"]==true,"earliest filing disclosure ignored");
    auto firstAnnual=annual;
    firstAnnual.update({{"pub","2025-05-10"},{"profit",15e8}});
    data["securities"][0]["filings"]=json::array();
    data["securities"][0]["earnings"].push_back(firstAnnual);
    const Market amended(data,"","real");
    auto before=industry_versions(amended,history,"600900")["versions"][0];
    check(before["retrospective"]==false,"pre-announcement estimate marked retrospective");
    saved["saved_at"]="2025-05-12 09:00:00";
    auto after=industry_versions(amended,history,"600900")["versions"][0];
    check(after["first_pub"]=="2025-05-10"&&after["retrospective"]==true,"earnings revision hid initial release");
    near(after["actual"]["profit"],-2);
    check(after["actual"]["pub"]=="2025-10-30","review failed to use latest actuals");
    auto al=request("601600",0);al["release_id"]=market.version;
    auto metalRecord=industry_save(market,state,al);
    check(metalRecord["version"]==1&&metalRecord["manual"]==true,"isolated versions");
    auto filingOnly=industry_versions(market,state,"601600")["versions"][0];
    check(filingOnly["actual"].is_null()&&!filingOnly.contains("errors"),"missing actuals");
    check(filingOnly["retrospective"]==true&&filingOnly["first_pub"]=="2025-04-30","missing earnings hid filing");
    std::cout<<"Industry forecast, close cutoff, versioning and review passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
