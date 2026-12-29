#include "research/fiscal.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace cs::fiscal_impl {
namespace {
const std::map<string,string> labels={{"revenue","营业收入"},{"profit","归母净利润"},{"net_profit","合并净利润"},
    {"eps","基本 EPS"},{"parent_margin","归母净利率"},{"net_margin","合并净利率"},{"cash","A 股派现总额"},{"dps","A 股 DPS"}};

struct Score {
    int total=0,n=0,range=0,hits=0,higher=0,lower=0;
    double error=0,absolute=0,width=0;
    void add(const json& result,const string& field,const json& diff,const json& actual){
        ++total;
        if(!diff.is_number())return;
        ++n;
        double delta=diff;
        error+=delta;absolute+=std::abs(delta);
        higher+=delta>0;lower+=delta<0;
        if(!result.contains("bear")||!result.contains("bull"))return;
        auto low=number(result.at("bear"),field),high=number(result.at("bull"),field);
        if(low.is_number()&&high.is_number()&&high>=low){
            ++range;
            hits+=low<=actual&&actual<=high;
            width+=high.get<double>()-low.get<double>();
        }
    }
    json report(const string& industry,const string& stage,const string& method,const string& key)const{
        return {{"industry",industry},{"stage",stage},{"method",method},{"field",key},{"label",labels.at(key)},
                {"count",n},{"total",total},{"missing",total-n},{"higher",higher},{"lower",lower},
                {"mae",n?json(absolute/n):json(nullptr)},{"bias",n?json(error/n):json(nullptr)},
                {"range_count",range},{"coverage",range?json(double(hits)*100/range):json(nullptr)},
                {"width",range?json(width/range):json(nullptr)}};
    }
};

// Neither an A-share total nor a per-share amount implies the other without
// a participating base. Reconcile redundant amounts at the reported fen.
json payment_amounts(const json& event){
    auto total=number(event,"cash_a"),dps=number(event,"dps_a");
    const auto ten=number(event,"per_ten"),base=number(event,"base_a");
    bool conflict=(total.is_number()&&total<0)||(dps.is_number()&&dps<0)||(ten.is_number()&&ten<0);
    if(ten.is_number()){
        const double per=ten.get<double>()/10;
        if(dps.is_number()&&std::abs(dps.get<double>()-per)>1e-9)conflict=true;
        dps=per;
    }
    if(base.is_number()&&base>0){
        if(dps.is_number()){
            const double fen=std::round(dps.get<double>()*base.get<double>()*100);
            if(total.is_number()&&std::round(total.get<double>()*100)!=fen)conflict=true;
            if(total.is_null())total=fen/100;
        }else if(total.is_number())dps=total.get<double>()/base.get<double>();
    }
    return {{"cash",!conflict&&total.is_number()?json(total.get<double>()/1e8):json(nullptr)},
            {"dps",conflict?json(nullptr):dps},{"conflict",conflict}};
}

// Dividend reviews cover ex-dates only. A signed interim list cannot certify a
// whole fiscal year. Require a matched final distribution or coverage through
// the entire following year. Recheck subsequent notices even for old periods.
const json* settled_interval(const json& stock,const string& date,int year,const string& required,
                             const std::map<string,const json*>& events){
    const string start=std::to_string(year)+"-01-01";
    const json* review=nullptr;
    for(const auto& r:list(stock,"dividend_reviews")){
        if(r.at("since")>start||r.at("until")<required||r.at("until")>date||!visible(r.at("pub"),date))continue;
        if(!review||publication_key(r.at("pub"))>publication_key(review->at("pub")))review=&r;
    }
    if(!review||!review->value("verified",false)||review->value("cancelled",false))return nullptr;
    auto ids=review->at("ids").get<std::set<string>>();
    if(ids.size()!=review->at("ids").size()||review->at("zero")!=ids.empty())return nullptr;
    const string checked=publication_key(review->at("pub"));
    for(const auto& [id,e]:events){
        if(e->at("ex")<review->at("since")||e->at("ex")>review->at("until"))continue;
        const string pub=publication_key(e->at("pub"));
        const bool known=checked.size()==10?pub.substr(0,10)<=checked:
            (pub.size()==10?pub<checked.substr(0,10):pub<=checked);
        if(!ids.erase(id)||!e->value("verified",false)||!known)return nullptr;
    }
    return ids.empty()?review:nullptr;
}

json actuals(const json& stock,const string& date,int year){
    const string period=std::to_string(year)+"-12-31";
    auto reports=disclosures(stock,date,period);
    json actual=facts(json::object()),revisions=json::array();
    string first;
    bool cancelled=false;
    for(const auto& [pub,row]:reports[period]){
        auto r=facts(row);
        for(auto k:{"pub","sources","observations","conflicts","cancelled"})r[k]=row.at(k);
        cancelled=row.at("cancelled").get<bool>();
        if(first.empty()){first=pub;actual=r;}
        else revisions.push_back(r);
    }
    actual["dps"]=nullptr;actual["cash"]=nullptr;
    json payments=json::array();
    const auto events=dividend_events(stock,date);
    const string annual=stock.at("code").get<string>()+"-period-"+period;
    const auto aliases=stock.value("dividend_aliases",json::object());
    const string annual_id=aliases.value(annual,annual);
    double cash=0,dps=0;
    bool paid=true,known_cash=true,known_dps=true,final=false,conflict=false;
    string through=period;
    for(const auto& [id,e]:events){
        if(e->at("year")!=year||e->value("share_class","A")!="A")continue;
        payments.push_back(*e);
        const string ex=e->at("ex");
        through=std::max(through,ex);
        if(ex>=period&&(id==annual_id||e->value("period","")==period))final=true;
        if(!e->value("verified",false)||!e->contains("paid")||!e->at("paid").is_string()||
           !valid_date(e->at("paid"))||e->at("paid")>date||e->at("paid")<ex||
           !valid_date(ex)||ex>date||ex<std::to_string(year)+"-01-01"){paid=false;continue;}
        const auto amounts=payment_amounts(*e);
        if(amounts.at("conflict")==true)conflict=true;
        if(amounts.at("cash").is_number())cash+=amounts.at("cash").get<double>();
        else known_cash=false;
        if(amounts.at("dps").is_number())dps+=amounts.at("dps").get<double>();
        else known_dps=false;
    }
    if(!final)through=std::max(through,std::to_string(year+1)+"-12-31");
    const auto* review=settled_interval(stock,date,year,through,events);
    const bool complete=!first.empty()&&!cancelled&&paid&&review&&(!payments.empty()||review->at("zero")==true);
    if(complete&&known_cash)actual["cash"]=cash;
    if(complete&&known_dps)actual["dps"]=dps;
    const string status=conflict?"金额与股数冲突":!complete?"待兑现或待核全期":
        known_cash&&known_dps?"已核实":known_cash?"总额已核，每股待核":known_dps?"每股已核，总额待核":"金额待核";
    return {{"first_pub",first},{"actual",actual},{"revisions",revisions},{"payments",payments},
            {"dividend_status",status},{"dividend_review",review?*review:json(nullptr)},{"cancelled",cancelled}};
}
string evidence_warning(const json& version,const json& state,const fs::path& dir){
    for(const auto& item:version.at("context").at("materials")){
        try{
            const auto& d=by_id(list(state,"documents"),item.at("id"));
            auto original=read_file(dir/d.at("file").get<string>());
            auto parts=json::parse(read_file(dir/(item.at("id").get<string>()+".parts.json")));
            if(d.at("sha256")==sha256(original)&&d.at("parts_hash")==sha256(parts.dump()))continue;
        }catch(const std::exception&){}
        return "原件或选段无法核实，仅可查看保存时快照。";
    }
    return "";
}
using Group=std::tuple<string,string,string,string>;
// A stage has a single evaluation date and release. Select them by the
// first prospective confirmation, then use the last eligible revision
// within that window. A restored archive need not be in timestamp order.
string cohort(const json& v){
    return json::array({v.at("code"),v.at("listed"),v.at("target_year"),v.at("stage")}).dump();
}
struct EvaluationWindow {
    const json* first=nullptr;
    std::map<std::pair<string,string>,const json*> latest;
    void consider(const json& v){
        if(!first||first->at("saved_at")>v.at("saved_at"))first=&v;
        auto& last=latest[{v.at("date").get<string>(),v.at("release_id").get<string>()}];
        if(!last||last->at("saved_at")<=v.at("saved_at"))last=&v;
    }
    const json* selected()const{
        if(!first)return nullptr;
        return latest.at({first->at("date").get<string>(),first->at("release_id").get<string>()});
    }
};
bool interim_exposure(const json& stock,const json& version){
    if(version.at("stage")!="FY")return false;
    const auto& ctx=version.at("context");
    if(ctx.contains("interim_exposure"))return ctx.at("interim_exposure")==true;
    // Old snapshots have no explicit assessment. Look only as far as their
    // original close and never use a later release as the forecast input.
    const auto year=version.at("target_year").dump();
    const auto history=disclosures(stock,version.at("date"));
    for(const auto* suffix:{"-03-31","-06-30","-09-30"})
        if(history.contains(year+suffix))return true;
    return false;
}
bool before(const string& saved,const string& pub){
    return pub.empty()||publication_key(saved)<publication_key(pub);
}

// Work on copies. The review shows the full annual settlement while accuracy
// measures only what was still unknown on the forecast's evidence snapshot.
void remaining_payments(const json& ctx,json& review,json& actual,json& methods){
    for(const string key:{"cash","dps"}){
        if(!actual.at(key).is_number())continue;
        std::set<string> known;
        for(const auto& card:list(ctx,"cards")){
            if(!card.contains("event"))continue;
            const auto& e=card.at("event");
            if(e.value("share_class","A")=="A"&&e.at("year")==ctx.at("target_year")&&payment_amounts(e).at(key).is_number())
                known.insert(e.at("id").get<string>());
        }
        if(known.empty())continue;
        double remaining=0;
        size_t unknown=0,matched=0;
        for(const auto& e:review.at("payments")){
            if(known.contains(e.at("id").get<string>())){++matched;continue;}
            remaining+=payment_amounts(e).at(key).get<double>();
            ++unknown;
        }
        // A cancelled or renamed event makes a residual comparison ambiguous.
        actual[key]=unknown&&matched==known.size()?json(remaining):json(nullptr);
        review["known_events"][key]=known;
        review["remaining_actual"][key]=actual.at(key);
        for(auto& scenarios:methods)for(auto& prediction:scenarios){
            if(!number(prediction,key).is_number())continue;
            double estimate=0;
            size_t paired=0;
            for(const auto& e:list(prediction,"dividends")){
                if(e.at("share_class")!="A"||e.at("year")!=ctx.at("target_year"))continue;
                if(known.contains(e.at("id").get<string>())){++paired;continue;}
                const auto amount=number(e,key=="cash"?"amount":"dps");
                if(!amount.is_number()&&number(e,"amount")!=0){paired=0;break;}
                if(amount.is_number())estimate+=amount.get<double>();
            }
            prediction[key]=paired==known.size()&&prediction.value("dividends_matched",false)?
                json(estimate):json(nullptr);
        }
    }
    if(review.contains("known_events"))review["dividend_status"]=review.at("dividend_status").get<string>()+
        "，仅比较可配对的未公告余款";
}
}
json baseline_dividends(const json& stock,const string& day,int year){
    const auto history=actuals(stock,day,year);
    const auto& actual=history.at("actual");
    if(actual.at("cash").is_null()&&actual.at("dps").is_null())return json::object();
    return {{"year",year},{"share_class","A"},{"cash",actual.at("cash")},{"dps",actual.at("dps")},
            {"review",history.at("dividend_review")}};
}

json versions(const Market& m,const json& state,const string& code,const fs::path& dir){
    json out={{"versions",json::array()},{"valuations",json::array()},{"reviews",json::array()},
              {"stats",json::array()},{"release_id",m.version},{"as_of",m.dates.back()}};
    std::map<string,const json*> stocks;
    for(const auto& c:m.data.at("securities"))stocks.emplace(c.at("code").get<string>(),&c);
    std::map<std::tuple<string,string,int>,json> observed;
    struct Match {const json* version;const json* observation;bool exposed;};
    std::vector<Match> matched;
    std::map<string,EvaluationWindow> windows;
    std::map<Group,Score> scores;
    for(const auto& v:list(state,"fiscal_versions")){
        const string symbol=v.at("code"),listed=v.at("listed");
        const auto& ctx=v.at("context");
        const auto stock=stocks.find(symbol);
        const bool same=stock!=stocks.end()&&stock->second->at("listed")==listed&&
            ctx.at("listed")==listed&&ctx.at("code")==symbol;
        if(symbol==code){
            auto& saved=out["versions"].emplace_back(v);
            saved["evidence_warning"]=same?evidence_warning(v,state,dir):"当前发布未找到相同上市身份，仅回放原预测。";
        }
        if(!same)continue;
        auto& a=observed[{symbol,listed,v.at("target_year").get<int>()}];
        if(a.is_null())a=actuals(*stock->second,m.dates.back(),v.at("target_year"));
        const bool exposed=interim_exposure(*stock->second,v);
        matched.push_back({&v,&a,exposed});
        if(!exposed&&v.at("date")==v.at("saved_at").get<string>().substr(0,10)&&before(v.at("saved_at"),a.at("first_pub")))
            windows[cohort(v)].consider(v);
    }
    for(const auto& v:list(state,"fiscal_valuations"))if(v.at("code")==code)out["valuations"].push_back(v);
    // Aggregate all owner records, but expose rows, notes and evidence for
    // the requested symbol only. No second lookup by year can cross issuers.
    for(const auto& [version,observation,exposed]:matched){
        const auto& v=*version;
        const bool detail=v.at("code")==code;
        const auto& ctx=v.at("context");
        const string snapshot=v.at("snapshot_id"),id=v.at("id"),stage=v.at("stage"),industry=ctx.at("industry");
        auto first=observation->at("first_pub").get<string>();
        const bool late=!before(v.at("saved_at"),first);
        // Backdated simulations are displayed separately, never part of the
        // prospective accuracy sample. Include only saved-on-session research.
        bool historical=v.at("saved_at").get<string>().substr(0,10)!=v.at("date").get<string>();
        const bool cancelled=observation->at("cancelled")==true;
        const auto* selected=windows[cohort(v)].selected();
        const bool included=!first.empty()&&!cancelled&&selected==version;
        if(!included&&!detail)continue;
        auto review=*observation;
        auto actual=review.at("actual");
        const bool outside=selected&&(selected->at("date")!=v.at("date")||selected->at("release_id")!=v.at("release_id"));
        if(selected){
            review["score_date"]=selected->at("date");
            review["score_release_id"]=selected->at("release_id");
        }
        review.update({{"id",id},{"stage",stage},{"notes",json::array()},{"included",included},
                       {"status",late?"事后分析":historical?"历史模拟":exposed?"年报版未隔离目标年季报":
                                 outside?"非本阶段评分日或批次":selected!=version?"同组旧稿":
                                 first.empty()?"待年报披露":cancelled?"年报已撤销":"事前留档"}});
        if(detail)for(const auto& n:list(state,"fiscal_notes"))if(n.at("id")==id)review["notes"].push_back(n);
        json methods={{"baseline",{{"base",ctx.at("baseline")}}},{"manual",v.at("result").at("scenarios")},{"ai",json::object()}};
        for(const auto& ai:list(state,"fiscal_ai")){
            if(ai.at("snapshot_id")!=snapshot||!ai.value("first_valid",false)||ai.at("mode")!="live"||
               ai.at("saved_at")>v.at("saved_at")||!ai.contains("forecast")||!ai.at("forecast").contains("scenarios"))continue;
            methods["ai"]=ai.at("forecast").at("scenarios");
            review["ai_id"]=ai.at("id");break;
        }
        remaining_payments(ctx,review,actual,methods);
        for(const auto& [k,_]:labels){
            auto value=number(actual,k);
            for(const auto& [method,prediction]:methods.items()){
                auto est=prediction.contains("base")?number(prediction.at("base"),k):json(nullptr);
                auto delta=value.is_number()&&est.is_number()?json(est.get<double>()-value.get<double>()):json(nullptr);
                review["errors"][method][k]=delta;
                if(included)scores[{industry,stage,method,k}].add(prediction,k,delta,value);
            }
            const auto& e=review.at("errors");
            auto change=[&](const char* x,const char* y)->json{
                if(!e.at(x).at(k).is_number()||!e.at(y).at(k).is_number())return nullptr;
                return std::abs(e.at(x).at(k).get<double>())-std::abs(e.at(y).at(k).get<double>());
            };
            review["paired"][k]={{"ai_minus_baseline",change("ai","baseline")},{"manual_minus_ai",change("manual","ai")}};
        }
        if(detail)out["reviews"].push_back(std::move(review));
    }
    for(const auto& [group,score]:scores){
        const auto& [industry,stage,method,k]=group;
        out["stats"].push_back(score.report(industry,stage,method,k));
    }
    return out;
}
}
