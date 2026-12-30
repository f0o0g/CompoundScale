#include "research/decisions.hpp"
#include "research/fiscal.hpp"
#include <algorithm>
#include <set>

namespace cs {
namespace {
using std::string;
using fiscal_impl::list;
using fiscal_impl::field;
using fiscal_impl::require;

json pick(const json& row,std::initializer_list<const char*> keys){
    json out=json::object();
    for(auto key:keys)out[key]=row.at(key);
    return out;
}

const json* lookup(const json& rows,const string& id){
    for(const auto& row:rows)if(row.at("id")==id)return &row;
    return nullptr;
}

// The browser selects identifiers. Resolve both the source and the snapshot
// on the server so later ledger edits or verdict revisions cannot rewrite it.
json choices(const Market& market,const json& state,const json& ledger,const string& code){
    const auto* issuer=market.find_security(code);
    json quotes=json::array(),opinions=json::array(),transactions=json::array(),ids=json::array();
    for(const auto& d:list(state,"decisions"))if(d.at("code")==code)ids.push_back(d.at("id"));
    for(const auto& q:list(state,"fiscal_valuations")){
        if(!issuer||q.at("code")!=code||q.at("listed")!=issuer->at("listed")||
           q.at("share_class")!="A"||q.value("confirmed_by","")!="owner")continue;
        auto summary=pick(q,{"id","code","listed","share_class","forecast_id","target_year","date","saved_at","release_id"});
        summary["target_date"]=q.at("prices").at("target_date");
        summary["target_price"]=q.at("valuation").at("target_price");
        summary["buy_limit"]=q.at("valuation").at("buy_limit");
        quotes.push_back(std::move(summary));
    }
    for(const auto& run:list(state,"runs")){
        if(run.value("kind","")!="lens"||run.at("code")!=code||!run.contains("verdict"))continue;
        auto append=[&](const json& v){
            auto opinion=pick(v,{"revision","conclusion","next","stance","saved_at"});
            opinion["id"]=run.at("id");
            opinion["skill_name"]=run.at("skill_name");
            opinion["cutoff"]=run.at("cutoff");
            opinion["mode"]=run.value("mode","");
            opinion["release_id"]=run.at("release_id");
            opinions.push_back(std::move(opinion));
        };
        for(const auto& v:list(run,"verdict_history"))append(v);
        append(run.at("verdict"));
    }
    for(const auto& e:list(ledger,"entries")){
        if(e.at("code")!=code||(e.at("kind")!="buy"&&e.at("kind")!="sell"))continue;
        transactions.push_back(pick(e,{"id","code","date","kind","shares","price_fen","fee_fen","amount_fen"}));
    }
    // A stale editor must re-read even when it still has the right ledger id.
    json out={{"code",code},{"release_id",market.version},{"date",market.dates.back()},
              {"valuations",std::move(quotes)},{"conclusions",std::move(opinions)},{"transactions",std::move(transactions)}};
    out["revision"]=sha256(out.dump()+ids.dump());
    return out;
}

json history(const Market& market,const json& state,json out,const string& today){
    const string code=out.at("code");
    const auto* issuer=market.find_security(code);
    std::set<string> periods;
    json rows=json::array(),reports=json::array();
    for(const auto& record:list(state,"decisions")){
        if(record.at("code")!=code)continue;
        auto d=record;
        d.erase("request_hash");
        d.erase("request_id");
        if(d.at("transaction").is_object()){
            const auto* entry=lookup(out.at("transactions"),d.at("transaction_id"));
            d["transaction_status"]=!entry?"流水已移除":*entry==d.at("transaction")?"与流水一致":"流水已变更";
        }
        if(issuer&&issuer->at("listed")==d.at("valuation").at("listed")){
            d["annual_period"]=d.at("valuation").at("target_year").dump()+"-12-31";
            periods.insert(d.at("annual_period").get<string>());
        }
        rows.push_back(std::move(d));
    }
    // Annual observations are a separate, as-of view, never copied back to
    // the decision. A later correction cannot become its original premise.
    if(!periods.empty()){
        const auto visible=fiscal_impl::disclosures(*issuer,market.dates.back());
        for(const auto& [period,series]:visible)if(periods.count(period)){
            for(const auto& [_,version]:series){
                auto r=pick(version,{"period","pub","sources","conflicts","cancelled","verified"});
                r.update(fiscal_impl::facts(version));
                reports.push_back(std::move(r));
            }
        }
    }
    std::reverse(rows.begin(),rows.end());
    std::reverse(reports.begin(),reports.end());
    out["today"]=today;
    out["decisions"]=std::move(rows);
    out["reports"]=std::move(reports);
    return out;
}
}

json decisions(const Market& market,json& state,const json& ledger,const json& body,bool save){
    const string code=field(body,"code",6);
    require(code.size()==6&&code[0]=='6'&&code.find_first_not_of("0123456789")==string::npos,"请输入沪市 A 股六位证券代码");
    const auto now=now_cn(),today=now.substr(0,10);
    auto options=choices(market,state,ledger,code);
    if(!save)return history(market,state,std::move(options),today);
    const auto token=field(body,"request_id"),digest=sha256(body.dump());
    for(const auto& d:list(state,"decisions"))if(d.at("request_id")==token){
        require(d.at("request_hash")==digest,"同一提交编号的决定已改变，请重新核对");
        return history(market,state,std::move(options),today);
    }
    require(body.at("release_id")==market.version&&body.at("revision")==options.at("revision"),
            "行情、估值、结论、流水或决定已有更新，请刷新后核对");
    const auto action=field(body,"action"),day=field(body,"date");
    require(action=="watch"||action=="hold"||action=="pass"||action=="buy"||action=="sell","请选择有效的决定");
    const auto* quote=lookup(options.at("valuations"),field(body,"valuation_id"));
    require(quote,"请选择该证券已确认的单财年估值");
    require(valid_date(day)&&day>=quote->at("date")&&day<=today,"决定日期须介于估值日与今天之间");
    const auto check=field(body,"check_date",10,true);
    require(check.empty()||(valid_date(check)&&check>=day),"复核日期不得早于决定日期");
    const auto run_id=field(body,"run_id",128,true);
    const auto entry_id=field(body,"transaction_id",128,true);
    json opinion=nullptr,transaction=nullptr;
    string judgment;
    if(!run_id.empty()){
        for(const auto& item:options.at("conclusions"))
            if(item.at("id")==run_id&&item.at("revision")==body.at("verdict_revision"))opinion=item;
        require(opinion.is_object()&&opinion.at("cutoff")<=day,"请选择同一证券且资料截止日不晚于决定日的原判断");
        judgment=opinion.at("conclusion").get<string>();
    }else judgment=field(body,"judgment",12000);
    if(!entry_id.empty()){
        const auto* entry=lookup(options.at("transactions"),entry_id);
        require(entry&&entry->at("kind")==action&&entry->at("date")>=day,
                "请关联同一证券、方向相同且不早于决定日的买卖流水");
        transaction=*entry;
    }
    const bool backfilled=day<today;
    const bool simulated=body.value("simulated",false)||market.mode!="real";
    require(!simulated||transaction.is_null(),"模拟决定不能关联实际成交流水");
    const bool late_source=quote->at("saved_at").get<string>().substr(0,10)>day||
        (!opinion.is_null()&&opinion.at("saved_at").get<string>().substr(0,10)>day);
    json row={{"id",random_token().substr(0,32)},{"code",code},{"action",action},{"date",day},{"recorded_at",now},
              {"release_id",market.version},{"request_id",token},{"request_hash",digest},
              {"valuation_id",quote->at("id")},{"forecast_id",quote->at("forecast_id")},{"valuation",*quote},
              {"run_id",run_id},{"verdict_revision",opinion.is_null()?json(nullptr):opinion.at("revision")},
              {"conclusion",opinion},{"judgment",judgment},{"reason",field(body,"reason",12000)},
              {"counter",field(body,"counter",12000)},{"next",field(body,"next",6000)},{"check_date",check},
              {"transaction_id",entry_id},{"transaction",transaction},{"backfilled",backfilled},
              {"late_source",late_source},{"timing",simulated?"simulation":backfilled?"backfill":"contemporary"}};
    state["decisions"].push_back(std::move(row));
    return history(market,state,choices(market,state,ledger,code),today);
}
}
