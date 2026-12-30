#include "research/decisions.hpp"
#include <iostream>
#include <stdexcept>
using namespace cs;

namespace {
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
Market sample(bool published=false,const std::string& listed="2004-01-01"){
    const auto date=published?"2026-04-02":"2025-10-31";
    json stock={{"code","600900"},{"name","合成证券"},{"industry","电力"},{"listed",listed},
                {"shares",json::array()},{"dividends",json::array()},{"filings",json::array()},
                {"quotes",json::array({{{"date",date},{"close",25}}})}};
    if(published)stock["financials"]=json::array({
        {{"period","2025-12-31"},{"pub","2026-04-01"},{"profit",10e8},{"source","年报"}},
        {{"period","2025-12-31"},{"pub","2026-04-02 15:00:01"},{"profit",11e8},{"source","更正"}}});
    return Market({{"complete",true},{"as_of",date},{"securities",json::array({stock})}},"","real");
}
}

int main()try{
    const auto m=sample();
    json quote={{"code","600900"},{"listed","2004-01-01"},{"share_class","A"},{"id","q1"},{"forecast_id","f1"},
                {"date","2025-10-31"},{"saved_at","2025-10-31 16:00:00"},{"target_year",2025},{"release_id",m.version},
                {"confirmed_by","owner"},{"prices",{{"target_date","2026-10-31"}}},
                {"valuation",{{"buy_limit",nullptr},{"target_price",30}}}};
    json opinion={{"revision",1},{"conclusion","等待售电量"},{"stance","watch"},{"next","核对年报"},{"saved_at","2025-10-31 16:10:00"}};
    json lens={{"code","600900"},{"id","run1"},{"kind","lens"},{"skill_name","反方分析"},{"mode","mock"},
               {"cutoff","2025-10-31"},{"verdict",opinion},{"release_id",m.version}};
    json state={{"fiscal_valuations",json::array({quote})},{"runs",json::array({lens})}};
    json first={{"code","600900"},{"id","trade1"},{"date","2025-11-03"},{"kind","buy"},
                {"shares",100},{"price_fen",2000},{"amount_fen",200000},{"fee_fen",500}};
    json other=first;
    other["code"]="601600";other["id"]="trade2";
    json ledger={{"entries",json::array({first,other})}};
    const json query={{"code","600900"}};
    auto options=decisions(m,state,ledger,query,false);
    check(!state.contains("decisions")&&options.at("transactions").size()==1,"read changed state or crossed ticker");
    json body={{"code","600900"},{"action","watch"},{"date","2025-10-31"},{"run_id","run1"},{"verdict_revision",1},
               {"reason","价格过高"},{"counter","来水偏弱"},{"next","等年报"},{"check_date","2026-05-01"},
               {"valuation_id","q1"},{"revision",options.at("revision")},{"release_id",m.version},{"request_id","d1"}};
    auto reject=[&](json changes){
        json stale=body,copy=state;
        stale.update(changes);
        try{decisions(m,state,ledger,stale,true);}
        catch(const std::invalid_argument&){check(state==copy,"failed write mutated state");return;}
        throw std::runtime_error("invalid decision accepted");
    };
    reject({{"release_id","wrong"}});
    reject({{"valuation_id","another"}});
    reject({{"date","2025-10-30"}});
    reject({{"date","2999-01-01"}});
    reject({{"check_date","2024-01-01"}});
    reject({{"counter","  "}});
    reject({{"verdict_revision",2}});
    reject({{"transaction_id","trade1"}});
    reject({{"action","buy"},{"transaction_id","trade2"}});
    reject({{"action","sell"},{"transaction_id","trade1"}});
    reject({{"action","buy"},{"transaction_id","trade1"},{"simulated",true}});
    auto result=decisions(m,state,ledger,body,true);
    auto row=result.at("decisions").front();
    check(row.at("judgment")=="等待售电量"&&row.at("transaction").is_null()&&row.at("timing")=="backfill"&&
          !row.at("recorded_at").empty()&&row.at("valuation").at("buy_limit").is_null()&&
          result.at("reports").empty()&&ledger.at("entries").size()==2,"watch decision corrupted");
    check(decisions(m,state,ledger,body,true)==result&&state.at("decisions").size()==1,"retry duplicated");
    reject({{"reason","改写"}});
    reject({{"request_id","stale"}});
    body.update({{"request_id","d2"},{"revision",result.at("revision")},{"action","buy"},{"transaction_id","trade1"},
                 {"run_id",""},{"judgment","第二次判断"}});
    ledger["entries"][0]["fee_fen"]=600;
    reject(json::object());
    body["revision"]=decisions(m,state,ledger,query,false).at("revision");
    auto buy=decisions(m,state,ledger,body,true);
    check(buy.at("decisions").front().at("transaction").at("fee_fen")==600,"ledger snapshot wrong");
    state["runs"][0]["verdict"]["conclusion"]="后续改写";
    ledger["entries"][0]["fee_fen"]=800;
    auto saved=state;
    auto after=decisions(sample(true),state,ledger,query,false);
    check(after.at("reports").size()==1&&after.at("reports").front().at("profit")==10,"annual visibility wrong");
    check(after.at("decisions").front().at("transaction_status")=="流水已变更"&&
          after.at("decisions").back()==row&&saved==state,"later evidence mutated decision");
    check(decisions(sample(true,"2005-01-01"),state,ledger,query,false).at("reports").empty(),"crossed listing identity");
    body.update({{"request_id","d3"},{"revision",decisions(m,state,ledger,query,false).at("revision")},
                 {"action","pass"},{"transaction_id",""},{"simulated",true}});
    check(decisions(m,state,ledger,body,true).at("decisions").front().at("timing")=="simulation","simulation unlabelled");
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
