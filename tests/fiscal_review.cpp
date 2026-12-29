#include "research/fiscal.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace cs;
using std::string;

namespace {
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void near(const json& actual,double expected){
    check(actual.is_number()&&std::abs(actual.get<double>()-expected)<1e-8,"unexpected fiscal amount");
}
const string period="2025-12-31",cutoff="2025-10-31",asof="2026-08-10";
json issuer(const string& code="600900",const string& industry="电力"){
    return {{"code",code},{"name","合成证券"},{"industry",industry},{"listed","2004-01-01"},
            {"quotes",json::array({{{"date",cutoff},{"close",12}},{{"date",asof},{"close",13}}})},
            {"shares",json::array()},{"dividends",json::array()},{"filings",json::array()},
            {"financials",json::array({{{"period",period},{"pub","2026-03-03 14:00"},{"profit",10e8}}})}};
}
Market market(const json& stocks,const string& day=asof){
    return Market({{"complete",true},{"as_of",day},{"securities",stocks}},"","real");
}
json version(const json& stock,const string& id,double prediction,const string& stage="Q3"){
    json ctx={{"code",stock.at("code")},{"listed",stock.at("listed")},{"industry",stock.at("industry")},
              {"target_year",2025},{"baseline",{{"profit",9}}},{"materials",json::array()},{"cards",json::array()}};
    return {{"id",id},{"code",stock.at("code")},{"listed",stock.at("listed")},{"stage",stage},{"date",cutoff},
            {"release_id","snapshot-batch"},{"target_year",2025},{"snapshot_id",id},{"context",ctx},
            {"saved_at",cutoff+" 15:01:00"},{"result",{{"scenarios",{{"base",{{"profit",prediction}}}}}}}};
}
json book(const json& rows,const json& stocks,const string& day=asof){
    return fiscal_impl::versions(market(stocks,day),{{"fiscal_versions",rows}},"600900",{});
}
json review(const json& stock,const json& row,const string& day=asof){
    auto archive=book(json::array({row}),json::array({stock}),day);
    return archive.at("reviews").at(0);
}
void reports(){
    auto c=issuer();
    c["shares"].push_back({{"date","2024-01-01"},{"pub","2024-01-02"},{"a",100}});
    c["filings"]=json::array({
        {{"period","2025-09-30"},{"pub","2025-10-30"},{"profit",8e8}},
        {{"period","2024-09-30"},{"pub","2024-10-30"},{"profit",7e8}},
        {{"period",period},{"pub","2026-03-03T14:00:00"},{"profit",11e8}}});
    c["financials"].push_back({{"period","2024-12-31"},{"pub","2025-04-03"},{"profit",9e8}});
    c["earnings"]=json::array({
        {{"period",period},{"pub","2026-03-03 14:00"},{"profit",11e8},{"net_profit",15e8},{"eps",nullptr},{"revenue",120e8}},
        {{"period",period},{"pub","2026-04-10"},{"profit",12e8},{"net_profit",16e8},{"eps",1.2},{"revenue",130e8}},
        {{"period",period},{"pub",asof+" 15:00:01"},{"profit",30e8},{"net_profit",31e8},{"eps",3},{"revenue",330e8}}});
    auto context=[&](const string& p,const string& day,const json& manual=json::array()){
        auto m=market(json::array({c}));
        return fiscal_impl::context(m,json::object(),{{"release_id",m.version},{"code","600900"},{"period",p},
            {"date",day},{"manual",manual}},{});
    };
    auto q=context("2025-09-30",cutoff);
    near(q.at("baseline").at("profit"),10);
    check(fiscal_impl::by_id(q.at("cards"),"filing-2025-09-30").at("status")=="pending","unverified card");
    for(const auto& card:q.at("cards"))check(card.at("id")!="capital","missing capital presented as total");
    json edit={{"field","profit"},{"unit","亿元"},{"value",8.5},{"source","公告"},{"locator","表1"},
               {"pub","2025-10-30"},{"period","2025-09-30"},{"reason","另有原件"}};
    auto changed=context("2025-09-30",cutoff,json::array({edit}));
    check(changed.at("baseline")==q.at("baseline"),"manual changes tainted the baseline");
    near(changed.at("actual").at("profit"),8.5);
    auto r=review(c,version(c,"comparison",12));
    check(r.at("first_pub")=="2026-03-03 14:00:00"&&r.at("actual").at("profit").is_null()&&
          r.at("actual").at("eps").is_null()&&r.at("actual").at("observations").size()==3&&
          r.at("actual").at("conflicts").contains("profit"),"conflicting or later values reached first publication");
    near(r.at("actual").at("net_profit"),15);
    near(r.at("actual").at("revenue"),120);
    check(r.at("revisions").size()==1,"after-close correction leaked");
    near(r.at("revisions").at(0).at("eps"),1.2);
    near(context(period,asof).at("actual").at("profit"),12);
    c["earnings"].erase(1);
    auto conflict=context(period,asof);
    check(fiscal_impl::by_id(conflict.at("cards"),"filing-"+period).at("status")=="conflict"&&
          conflict.at("actual").at("profit").is_null(),"same-time conflict not surfaced");
    edit["period"]=period;edit["pub"]="2026-03-04";edit["reason"]="";
    bool denied=false;
    try{context(period,asof,json::array({edit}));}catch(const std::invalid_argument&){denied=true;}
    check(denied,"unexplained conflict resolution");
    edit["reason"]="核对原表";
    near(context(period,asof,json::array({edit})).at("actual").at("profit"),8.5);
    c["filings"].push_back({{"period",period},{"pub","2026-05-01"},{"cancelled",true}});
    check(context(period,asof).at("actual").at("profit").is_null(),"cancelled period was restored");
    check(!review(c,version(c,"withdrawn",10)).at("included").get<bool>(),"withdrawn report scored");
}
void companies(){
    auto a=issuer(),b=issuer("600901"),c=issuer("601600","铝业"),old=a;
    old["listed"]="1999-10-20";
    auto earlier=version(b,"earlier",100);
    earlier["saved_at"]=cutoff+" 15:00:00";
    auto attempts=json::array({version(old,"old",100),version(a,"issuer",12),version(b,"other",9),
                               earlier,version(c,"aluminum",13),version(b,"annual",11,"FY")});
    auto out=book(attempts,json::array({a,b,c}));
    check(out.at("versions").size()==2&&out.at("reviews").size()==1&&out.at("reviews").at(0).at("id")=="issuer",
          "review crossed an issuer or listing identity");
    check(out.at("versions").at(0).at("evidence_warning")!="","missing identity warning");
    bool power=false,metal=false,annual=false;
    for(const auto& s:out.at("stats")){
        if(s.at("method")!="manual"||s.at("field")!="profit")continue;
        if(s.at("industry")=="铝业"){metal=true;near(s.at("mae"),3);}
        else if(s.at("stage")=="FY"){annual=true;near(s.at("mae"),1);}
        else{
            power=true;
            check(s.at("count")==2&&s.at("total")==2,"double-counted or single-issuer aggregate");
            near(s.at("mae"),1.5);near(s.at("bias"),.5);
        }
    }
    check(power&&metal&&annual,"missing industry or stage");
}
void windows(){
    auto c=issuer();
    auto first=version(c,"first",11),same=version(c,"last",12),other=version(c,"later-batch",10);
    auto later=version(c,"later-day",10),simulation=version(c,"simulation",10),after=version(c,"after",10);
    same["saved_at"]=cutoff+" 15:06:00";
    other["release_id"]="second-batch";other["saved_at"]=cutoff+" 15:05:00";
    later["date"]="2025-11-03";later["saved_at"]="2025-11-03 15:01:00";
    simulation["date"]="2025-10-30";simulation["saved_at"]=cutoff+" 16:00:00";
    after["date"]="2026-03-03";after["saved_at"]="2026-03-03 14:00:00";
    auto out=book(json::array({later,same,other,simulation,first,after}),json::array({c}));
    check(out.at("reviews").size()==6,"lost non-scoring versions");
    for(const auto& r:out.at("reviews")){
        check(r.at("included")== (r.at("id")=="last"),"incorrect evaluation window");
        check(r.at("score_date")==cutoff&&r.at("score_release_id")=="snapshot-batch","reselected date or batch");
        if(r.at("id")=="later-day"||r.at("id")=="later-batch")
            check(r.at("status")=="非本阶段评分日或批次","missing evaluation window reason");
        if(r.at("id")=="simulation")check(r.at("status")=="历史模拟","simulation reclassified");
        if(r.at("id")=="after")check(r.at("status")=="事后分析","late confirmation classified as prospective");
    }
    check(!out.at("stats").empty(),"missing scores");
    for(const auto& s:out.at("stats")){
        check(s.at("total")==1,"date or batch counted twice");
        if(s.at("method")=="manual"&&s.at("field")=="profit")near(s.at("mae"),2);
    }
    c["filings"].push_back({{"period","2024-12-31"},{"pub","2025-04-10"},{"profit",9e8}});
    c["filings"].push_back({{"period","2025-03-31"},{"pub",cutoff+" 15:00:01"},{"profit",2e8}});
    auto annual=[&](){
        auto m=market(json::array({c}));
        auto row=version(c,"annual",9,"FY");
        row["context"]=fiscal_impl::context(m,json::object(),{{"code","600900"},{"date",cutoff},
            {"period","2024-12-31"},{"release_id",m.version}},{});
        return row;
    };
    auto clean=annual();
    check(review(c,clean).at("included")==true,"after-close quarterly disclosure affected scoring");
    c["filings"][1]["pub"]=cutoff+" 15:00:00";
    auto overlap=annual();
    check(review(c,clean).at("included")==true,"replaced the original cutoff assessment");
    auto mixed=book(json::array({overlap,version(c,"q1",11,"Q1")}),json::array({c}));
    check(mixed.at("reviews")[0].at("included")==false&&
          mixed.at("reviews")[0].at("status")=="年报版未隔离目标年季报"&&
          mixed.at("reviews")[1].at("included")==true,"overlapping forecasts both scored");
    for(const auto& s:mixed.at("stats"))check(s.at("stage")=="Q1","contaminated annual sample entered stats");
    check(review(c,version(c,"legacy",10,"FY")).at("included")==false,"legacy snapshot overlap ignored");
    c["filings"].erase(1);
    check(review(c,overlap).at("included")==false,"later observation release removed exposure warning");
}
void dividends(){
    auto c=issuer(),v=version(c,"dividends",12);
    json e={{"id","final"},{"year",2025},{"ex","2026-05-19"},{"pub","2026-05-13"},
            {"paid","2026-05-20"},{"verified",true},{"dps_a",.25}};
    c["dividends"].push_back(e);
    json interval={{"since","2025-01-01"},{"until",asof},{"pub",asof+" 14:00"},{"ids",json::array({"final"})},
                   {"zero",false},{"verified",true}};
    c["dividend_reviews"]=json::array({interval});
    check(review(c,v).at("actual").at("dps").is_null(),"interim list certified the full year");
    c["dividend_aliases"]={{"600900-period-2025-12-31","final"}};
    auto only_dps=review(c,v);
    near(only_dps.at("actual").at("dps"),.25);
    check(only_dps.at("actual").at("cash").is_null(),"invented cash total");
    auto baseline=[&](){
        auto m=market(json::array({c}));
        return fiscal_impl::context(m,json::object(),{{"code","600900"},{"date",asof},
            {"period",period},{"release_id",m.version}},{});
    };
    auto comparable=baseline();
    near(comparable.at("baseline").at("dps"),.25);
    check(comparable.at("baseline").at("cash").is_null()&&comparable.at("baseline_dividends").at("year")==2025,
          "prior comparable dividend basis");
    // A restored legacy record might predate validation during market import.
    auto restored=market(json::array({c}));
    auto& unchecked=restored.data["securities"][0]["dividends"][0];
    for(const auto& bad:json::array({nullptr,"","2026-02-31","2026-05-18",false})){
        unchecked["paid"]=bad;
        check(fiscal_impl::baseline_dividends(restored.data.at("securities")[0],asof,2025).empty(),
              "invalid payment date certified");
    }
    unchecked.erase("paid");
    check(fiscal_impl::baseline_dividends(restored.data.at("securities")[0],asof,2025).empty(),"undated payment certified");
    auto& event=c["dividends"][0];
    event.erase("dps_a");event["cash_a"]=2.5e8;
    auto cash=review(c,v);
    near(cash.at("actual").at("cash"),2.5);
    check(cash.at("actual").at("dps").is_null(),"invented participating base");
    event["base_a"]=10e8;event["per_ten"]=5;
    check(review(c,v).at("actual").at("cash").is_null(),"inconsistent event was settled");
    event["per_ten"]=2.5;
    event["paid"]="2026-09-01";
    check(review(c,v).at("actual").at("dps").is_null(),"future payment included");
    check(baseline().at("baseline").at("dps").is_null(),"future dividend reached baseline");
    event["paid"]="2026-05-20";
    near(baseline().at("baseline").at("cash"),2.5);
    auto ah=c;
    ah["has_h"]=true;
    auto h=e;h["share_class"]="H";h["id"]="H-share-only";h["dps_a"]=8;
    ah["dividends"].push_back(h);
    ah["dividend_reviews"][0]["ids"].push_back(h.at("id"));
    auto ah_market=market(json::array({ah}));
    auto ah_context=fiscal_impl::context(ah_market,json::object(),{{"code","600900"},{"date",asof},
        {"period",period},{"release_id",ah_market.version}},{});
    near(ah_context.at("baseline").at("dps"),.25);
    for(const auto& card:ah_context.at("cards"))check(card.at("id")!="payment-H-share-only","H-share evidence in A-share cards");
    json interim={{"id","interim"},{"year",2025},{"ex","2025-09-15"},{"paid","2025-09-16"},
                  {"pub","2025-09-10"},{"verified",true},{"cash_a",1e8},{"base_a",10e8}};
    c["dividends"].push_back(interim);
    c["dividend_reviews"][0]["ids"].push_back("interim");
    v["context"]["cards"].push_back({{"event",interim}});
    v["context"]["cards"].push_back({{"event",h}});
    auto& base=v["result"]["scenarios"]["base"];
    base["cash"]=5;base["dps"]=.5;base["dividends_matched"]=true;
    base["dividends"]=json::array({
        {{"id","interim"},{"share_class","A"},{"year",2025},{"amount",2},{"dps",.2}},
        {{"id","estimate"},{"share_class","A"},{"year",2025},{"amount",3},{"dps",.3}}});
    auto residual=review(c,v);
    near(residual.at("actual").at("dps"),.35);
    near(residual.at("errors").at("manual").at("dps"),.05);
    near(residual.at("errors").at("manual").at("cash"),.5);
    base["dividends"][0]["id"]="other";
    check(review(c,v).at("errors").at("manual").at("dps").is_null(),"unknown payment identity");
    c["dividends"].clear();c["dividend_reviews"][0]["ids"].clear();c["dividend_reviews"][0]["zero"]=true;
    check(review(c,v).at("actual").at("cash").is_null(),"partial interval treated as annual zero");
    c["quotes"].push_back({{"date","2027-01-04"},{"close",14}});
    c["dividend_reviews"][0]["until"]="2026-12-31";c["dividend_reviews"][0]["pub"]="2027-01-02";
    near(review(c,v,"2027-01-04").at("actual").at("cash"),0);
}
}

int main()try{
    reports();companies();windows();dividends();
    std::cout<<"Fiscal versions, issuer isolation, grouped errors and dividend settlements passed\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
