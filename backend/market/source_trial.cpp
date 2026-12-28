#include "market/source_trial.hpp"
#include <algorithm>
#include <set>

namespace cs {
namespace trial {
namespace {
using std::size_t;
const json empty=json::object();
const json& find(const Index& index,const string& id){
    auto it=index.find(id);
    return it==index.end()?empty:*it->second;
}
json value(const json& row,const char* key){
    auto it=row.find(key);
    return it==row.end()||row.value("cancelled",false)?json(nullptr):*it;
}
const json& dated(const json& stock,const char* table,const string& day){
    if(stock.contains(table))for(const auto& row:stock.at(table))if(row.at("date")==day)return row;
    return empty;
}
string previous_year(const string& day){
    auto prior=std::to_string(std::stoi(day.substr(0,4))-1)+day.substr(4);
    if(!valid_date(prior))prior.replace(8,2,"28");
    return prior;
}
// Choose the visible version before deciding whether an event was cancelled,
// postponed or moved outside the window. Never resurrect its earlier version.
Index versions(const json& stock,const string& table,const char* key,const string& day){
    Index index;
    if(stock.contains(table))for(const auto& row:stock.at(table)){
        const auto pub=text(row,"pub");
        if(!visible(pub,day))continue;
        auto id=text(row,key);
        if(table=="operations")id+="\n"+text(row,"field")+"\n"+text(row,"scope");
        auto& current=index[id];
        if(!current||publication_key(pub)>publication_key(text(*current,"pub")))current=&row;
    }
    return index;
}
string citation(const json& r){
    auto source=text(r,"source");
    if(!text(r,"locator").empty())source+=" · "+text(r,"locator");
    return source;
}
struct Stats {
    string group,field,label;
    int base=0,other=0,added=0,conflicts=0,total=0;
    json report()const{
        return {{"group",group},{"field",field},{"label",label},{"base",base},{"candidate",other},
                {"added",added},{"conflicts",conflicts},{"total",total}};
    }
};
struct Metric {
    string field,label;
    int base=0,other=0,missing=0,added=0,lost=0,total=0;
    json report()const{
        return {{"field",field},{"label",label},{"base",base},{"candidate",other},{"total",total},
                {"missing",missing},{"na",total-base-missing},{"added",added},{"lost",lost}};
    }
};

struct Comparison {
    json& out;
    string date,period;
    bool has_provider;
    std::map<string,Stats> summary;
    std::map<string,Metric> metrics;
    string code,name;
    int active=0,conflicts=0,added=0,improved=0,lost=0;
    bool eligible=true;
    Comparison(json& result,string day,string quarter,bool supplied)
        :out(result),date(std::move(day)),period(std::move(quarter)),has_provider(supplied){}

    // One entry per business key, not per revision. Keep the two citations
    // separate even when the values agree.
    void field(const string& group,const string& id,const string& label,const string& unit,const string& key,
               const json& a,const json& b,const json& x,const json& y,const string& issue=""){
        bool old=!x.is_null(),fresh=!y.is_null();
        const bool blocked=group!="roster"&&!eligible&&fresh;
        const bool conflict=blocked||!issue.empty()||(old&&fresh&&x!=y);
        string status=conflict?"conflict":old?(fresh?"same":"missing"):(fresh?"added":"gap");
        auto& s=summary[id];
        s.group=group;s.field=id;s.label=label;
        ++s.total;s.base+=old;s.other+=fresh;s.conflicts+=conflict;s.added+=status=="added";
        conflicts+=conflict;added+=status=="added";
        string reason=blocked?"候选在市身份不符，整股隔离":issue;
        if(reason.empty()){
            if(!has_provider)reason=old?"免费源已覆盖":"免费源缺项";
            else if(conflict)reason="同口径值不一致，待原件裁定";
            else if(a.value("cancelled",false)||b.value("cancelled",false))reason="可见版本已撤销";
            else if(status=="gap")reason="双方均无可用记录";
            else if(status=="missing")reason="候选未覆盖该时点";
            else if(status=="added")reason="候选补缺，待核原件";
            else reason="一致";
        }
        auto& row=out["rows"].emplace_back(json{
            {"group",group},{"field",id},{"label",label},{"unit",unit},{"key",key},{"code",code},{"name",name},
            {"base",x},{"candidate",y},{"base_source",citation(a)},{"candidate_source",citation(b)},
            {"base_pub",text(a,"pub")},{"candidate_pub",text(b,"pub")},{"status",status},{"reason",reason}});
        if(!text(b,"raw_path").empty())row["raw_path"]=b.at("raw_path");
        if(!text(a,"raw_path").empty())row["base_raw_path"]=a.at("raw_path");
        if(group=="operations"){
            row["free_unit"]=text(a,"unit");
            row["candidate_unit"]=text(b,"unit");
        }
    }

    // A conflicting record cannot donate its other fields. A cancelled or
    // superseded record cannot be used to patch a later version either.
    struct Column {const char *id,*label,*unit;};
    json compare(const string& group,const string& key,const json& a,const json& b,
                 std::initializer_list<Column> fields,string issue=""){
        json merged=a;
        if(!a.empty()&&!b.empty()){
            if(a.value("cancelled",false)!=b.value("cancelled",false))issue="撤销状态不一致";
            for(auto& col:fields){
                auto x=value(a,col.id),y=value(b,col.id);
                if(!x.is_null()&&!y.is_null()&&x!=y)issue="同一记录有冲突，整条待核";
                if(x.is_null()&&!y.is_null())merged[col.id]=y;
            }
            // Incomplete but individually plausible records may contradict
            // one another once combined (share totals, buybacks, cash).
            if(issue.empty()&&eligible){
                try{
                    if(group=="shares")check_capital(merged);
                    if(group=="dividends")check_distribution(merged);
                }catch(const std::invalid_argument& e){issue=e.what();}
            }
        }
        const bool usable=eligible&&issue.empty()&&!b.empty()&&!b.value("cancelled",false)&&
            (a.empty()||publication_key(text(b,"pub"))>=publication_key(text(a,"pub")));
        if(!usable)merged=a;
        else if(a.empty())merged=b;
        else if(group=="dividends"&&b.value("verified",false)&&!a.value("verified",false)){
            // A supplier's sign-off can attest only to its own event, never
            // to complementary amounts copied from the old record.
            merged=b;
        }
        for(auto& col:fields){
            auto x=value(a,col.id),y=value(b,col.id);
            field(group,col.id,col.label,col.unit,key,a,b,x,y,
                  y.is_null()&&x.is_null()?"":(!usable&&issue.empty()&&!y.is_null()?"候选版本较旧或身份待核":issue));
        }
        return merged;
    }
    void metric(const string& key,const string& label,const json& before,const json& after,bool whole=false){
        const string id=whole?"whole_"+key:key;
        auto& m=metrics[id];
        m.label=label;m.field=id;
        const bool available=before.at(key).is_number(),supplemented=after.at(key).is_number();
        ++m.total;m.base+=available;m.other+=supplemented;
        m.missing+=before.at("status").at(key)=="missing";
        if(!available&&supplemented){++m.added;++improved;}
        if(available&&!supplemented){++m.lost;++lost;}
    }

    void operations(const json& a,const json& b,const string& p){
        auto base=versions(a,"operations","period",date),other=versions(b,"operations","period",date);
        for(const auto& [id,label]:operating_fields){
            std::set<string> scopes;
            for(auto idx:{&base,&other})for(const auto& [_,row]:*idx)
                if(row->at("field")==id&&row->at("period")==p)scopes.insert(text(*row,"scope"));
            if(scopes.empty()){
                // Sector-specific gaps are meaningful for the two pilot companies only.
                if((id=="generation"||id=="inflow")&&code!="600900")continue;
                if((id=="aluminum_price"||id=="energy_price")&&code!="601600")continue;
                scopes.insert("");
            }
            for(const auto& scope:scopes){
                auto k=p+"\n"+id+"\n"+scope;
                const auto& x=find(base,k);const auto& y=find(other,k);
                const auto unit=text(x.empty()?y:x,"unit");
                string issue;
                if(!x.empty()&&!y.empty()){
                    if(x.at("unit")!=y.at("unit"))issue="经营单位不同，待核";
                    else if(x.value("cancelled",false)!=y.value("cancelled",false))issue="撤销状态不一致";
                    else if(publication_key(text(y,"pub"))<publication_key(text(x,"pub")))issue="经营数据候选版本较旧";
                }
                field("operations",id,label,unit,scope.empty()?p:p+" · "+scope,
                      x,y,value(x,"value"),value(y,"value"),issue);
            }
        }
    }

    void filings(const json& a,const json& b,json& shadow){
        auto base=versions(a,"filings","period",date),other=versions(b,"filings","period",date);
        string p=period;
        if(p.empty()){
            for(auto idx:{&base,&other}){
                for(auto& [k,row]:*idx)if(k<=date&&!row->value("cancelled",false)&&k>p)p=k;
                if(!p.empty())break; // pin to the free release when it has a visible report
            }
            if(p.empty())for(const auto& [_,r]:versions(b,"operations","period",date))
                if(r->at("period")<=date&&r->at("period")>p)p=text(*r,"period");
        }
        operations(a,b,p);
        std::set<string> keys{p};
        // Include the two inputs needed to reproduce a rolling profit.
        if(!p.empty()&&!p.ends_with("-12-31")){
            keys.insert(previous_year(p));
            keys.insert(previous_year(p).substr(0,4)+"-12-31");
        }
        for(const auto& k:keys){
            const auto& x=find(base,k);const auto& y=find(other,k);
            auto merged=compare("filings",k,x,y,{{"profit","累计归母净利润","元"},{"equity","普通股净资产","元"}});
            if(!merged.empty())shadow["filings"].push_back(std::move(merged));
        }
        for(const auto& [k,row]:base)if(!keys.contains(k)&&(period.empty()||k<=period))shadow["filings"].push_back(*row);
    }

    bool capital(const json& a,const json& b,json& shadow){
        const auto left=effective_shares(a,date);
        const auto right=b.contains("shares")?effective_shares(b,date):nullptr;
        const auto& x=left?*left:empty;const auto& y=right?*right:empty;
        auto day=text(left?x:y,"date");
        auto cancelled=versions(a,"shares","date",date);
        string issue;
        if(left&&right&&x.at("date")!=y.at("date"))issue="最近生效日不同，股数不可直接对照";
        else if(right&&find(cancelled,day).value("cancelled",false))issue="原股本变更已撤销";
        auto merged=compare("shares",day,x,y,{{"date","股本生效日",""},{"total","总股本","股"},
            {"a","A 股股本","股"},{"h","H 股股本","股"},{"other","其他股本","股"}},issue);
        if(!merged.empty())shadow["shares"].push_back(merged);
        return a.value("has_h",false)||(merged.contains("h")&&merged.at("h")>0);
    }

    void quotes(const json& a,const json& b,json& shadow,bool ah){
        const auto& old=dated(a,"quotes",date);
        const auto& other=dated(b,"quotes",date);
        auto normalized=[&](json q){
            if(!q.empty()){
                if(priced_quote(q))q["status"]="priced";
                else if(!q.contains("status")||q.at("status")=="missing")q["status"]=nullptr;
                if(text(q,"source").empty())q["source"]=text(a,"quote_source");
            }
            return q;
        };
        auto x=normalized(old),y=normalized(other);
        auto merged=compare("quotes",date,x,y,{{"status","交易状态",""},{"close","未复权收盘","元/股"}});
        // When a missing A quote was supplied, compare() copied the whole
        // record. Admit its H and FX legs separately only after validating both.
        if(x.empty())for(auto k:{"h_price","h_time","fx","fx_time","h_session_closed"})merged.erase(k);
        if(ah||y.contains("h_price")||y.contains("fx")){
            auto validH=[&](const json& q){
                const auto t=publication_key(text(q,"h_time"));
                return t==date+" 15:00:00"&&value(q,"h_price").is_number()&&!text(q,"source").empty();
            };
            auto validFx=[&](const json& q){
                const auto t=text(q,"fx_time");
                return t.size()>=16&&t.substr(0,10)==date&&visible(t,date)&&
                       value(q,"fx").is_number()&&!text(q,"source").empty();
            };
            string issue;
            for(auto key:{"close","status"})
                if(!value(x,key).is_null()&&!value(y,key).is_null()&&value(x,key)!=value(y,key))
                    issue="A 股行情冲突，不能试补同条记录的 H 股与汇率";
            if(value(y,"h_price").is_number()&&!validH(y))issue="未证实沪市收盘同步 H 股报价";
            if(value(y,"fx").is_number()&&!validFx(y))issue="汇率缺少当日收盘前时刻";
            if(!value(y,"h_time").is_null()&&!validH(y))issue="缺少配套的同步 H 股报价";
            if(!value(y,"fx_time").is_null()&&!validFx(y))issue="缺少配套的收盘前汇率";
            auto sync=compare("quotes",date,x,y,{{"h_price","同步 H 股价","港元/股"},{"h_time","H 股报价时刻",""},
                {"fx","港元折算汇率","元/港元"},{"fx_time","汇率时刻",""}},issue);
            if(!merged.empty()&&validH(sync)&&validFx(sync))
                for(auto key:{"h_price","h_time","fx","fx_time"})merged[key]=sync.at(key);
        }
        if(!merged.empty()){
            if(value(merged,"status").is_null())merged.erase("status");
            shadow["quotes"].push_back(std::move(merged));
        }
    }

    void dividends(const json& a,const json& b,json& shadow){
        auto start=previous_year(date);
        auto base=versions(a,"dividends","id",date),other=versions(b,"dividends","id",date);
        std::set<string> ids;
        for(auto idx:{&base,&other})for(const auto& [id,r]:*idx)
            if(r->at("ex")>start&&r->at("ex")<=date)ids.insert(id);
        for(const auto& [id,r]:base)if(!ids.contains(id))shadow["dividends"].push_back(*r);
        bool changed=false;
        std::set<string> ex_dates;
        for(const auto& [_,r]:base)if(!r->value("cancelled",false))ex_dates.insert(text(*r,"ex"));
        for(const auto& id:ids){
            const auto& x=find(base,id);const auto& y=find(other,id);
            string issue;
            if(x.empty()&&ex_dates.contains(text(y,"ex")))issue="除息日相同但编号不同，需先核实事件身份";
            if(!y.empty()&&(y.at("ex")>date||y.at("ex")<=start))issue="候选除息日已移出窗口";
            auto merged=compare("dividends",id,x,y,{
                {"year","分红财年","年"},{"ex","除息日",""},{"record","登记日",""},{"paid","发放日",""},
                {"per_ten","每十股税前派息","元"},{"dps_a","每股税前派息","元"},
                {"record_a","登记股数","股"},{"buyback_a","回购扣减","股"},{"base_a","参与分配股数","股"},
                {"cash_a","A 股派现总额","元"},{"cash_h_cny","H 股折算总额","元"}},issue);
            if(merged.empty())continue;
            if(merged!=x){
                changed=true;
                // An old sign-off never verifies a different distribution.
                merged["verified"]=y.value("verified",false);
                merged["pub"]=y.at("pub");
                merged["source"]=y.at("source");
            }
            shadow["dividends"].push_back(std::move(merged));
        }
        if(changed){
            for(auto k:{"dividend_since","dividend_until","dividend_reviews","dps_since","dps_until"})shadow.erase(k);
        }
        const auto old=dividend_review(a,date,start);
        const auto incoming=b.contains("dividends")?dividend_review(b,date,start):nullptr;
        const bool covered=old||(!text(a,"dividend_since").empty()&&text(a,"dividend_since")<=start&&text(a,"dividend_until")>=date);
        bool accepted=false;
        if(eligible&&incoming){
            const auto saved=shadow.value("dividend_reviews",json::array());
            shadow["dividend_reviews"]=json::array({*incoming});
            accepted=dividend_review(shadow,date,start)!=nullptr;
            if(!accepted)shadow["dividend_reviews"]=saved;
        }
        field("dividends","review","严格派息区间覆盖","",start+" ~ "+date,old?*old:empty,incoming?*incoming:empty,
              covered?json(true):json(nullptr),incoming?json(true):json(nullptr),
              incoming&&!accepted?"复核区间与合并事件清单不符":"");
    }

    void stock(const Market& market,const json& a,const json& candidate){
        code=text(a,"code");name=text(a,"name");
        const bool matched=candidate.empty()||a.at("listed")==candidate.at("listed");
        const auto& b=matched?candidate:empty;
        const bool member=market.member(a,date);
        const bool has_roster=market.data.contains("rosters")&&market.data.at("rosters").contains(date);
        const auto& roster=has_roster?market.data.at("rosters").at(date):empty;
        const auto& other=dated(b,"roster",date);
        field("roster","listed","上市日期","",code,a,candidate,a.at("listed"),value(candidate,"listed"),
              matched?"":"同代码上市身份不同，整股隔离");
        field("roster","member","在市身份","",date,roster,other,has_roster?json(member):json(nullptr),value(other,"member"),
              !other.empty()&&member!=other.at("member")?"在市身份不一致，需先核对名录":"");
        auto delisted=[&](const json& c)->json{
            auto end=text(c,"delisted");
            return !end.empty()&&end<=date?json(end):json(nullptr);
        };
        if(!delisted(a).is_null()||!delisted(b).is_null())
            field("roster","delisted","退市日期","",code,a,b,delisted(a),delisted(b),
                  member&&!delisted(b).is_null()?"候选已退市，需先核对名录":"");
        if(!market.in_screen(a,date))return;
        ++active;
        eligible=matched&&value(other,"member")!=false&&delisted(b).is_null();
        json shadow={{"code",code},{"name",name},{"has_h",a.value("has_h",false)}};
        for(auto k:{"quotes","shares","filings","dividends"})shadow[k]=json::array();
        for(auto k:{"dividend_reviews","dividend_since","dividend_until","dps_since","dps_until"})
            if(a.contains(k))shadow[k]=a.at(k);
        bool ah=capital(a,b,shadow);
        quotes(a,b,shadow,ah);
        filings(a,b,shadow);
        dividends(a,b,shadow);
        // An explicit quarter applies to metric coverage too. Do not count a
        // newer report or quietly fall back to an older quarter if it is absent.
        json limited;
        if(!period.empty()){
            limited={{"code",code},{"name",name},{"has_h",a.value("has_h",false)},{"filings",json::array()}};
            for(auto key:{"shares","dividends","dividend_reviews","dividend_since","dividend_until"})
                if(a.contains(key))limited[key]=a.at(key);
            limited["quotes"]=json::array();
            const auto& q=dated(a,"quotes",date);
            if(!q.empty())limited["quotes"].push_back(q);
            for(const auto& r:a.at("filings"))if(r.at("period")<=period)limited["filings"].push_back(r);
        }
        const auto& reference=period.empty()?a:limited;
        auto compute=[&](const json& source,bool whole){
            auto result=valuation(source,date,false,whole);
            if(!period.empty()&&result.at("period")!=period){
                result["pe"]=nullptr;
                result["pb"]=nullptr;
                result["status"]["pe"]="missing";
                result["status"]["pb"]="missing";
            }
            return result;
        };
        const auto old=compute(reference,false);
        auto after=eligible&&!b.empty()?compute(shadow,false):old;
        metric("pe","滚动 PE",old,after);
        metric("pb","PB",old,after);
        metric("yield","严格总额股息率",old,after);
        if(ah){
            const auto whole=compute(reference,true);
            auto next=eligible&&!b.empty()?compute(shadow,true):whole;
            metric("pe","A+H 整体滚动 PE",whole,next,true);
            metric("pb","A+H 整体 PB",whole,next,true);
            metric("yield","A+H 整体股息率",whole,next,true);
        }
    }
};

// The pilot includes a delisted control. Selection is independent of which
// securities the vendor happens to supply; archive order cannot bias coverage.
std::vector<const json*> sample(const Index& stocks,const string& size){
    static const std::vector<string> pilot={
        "600900","601600","600519","600887","600031","600104","600048","688256","688472","600309",
        "600036","688001","600180","688815","600022","600000","601966","600720","688016","600193"};
    std::vector<const json*> rows;
    std::set<string> selected;
    const size_t limit=size=="all"?stocks.size():size=="20"?20:100;
    auto add=[&](const string& code){
        if(stocks.contains(code)&&rows.size()<limit&&selected.insert(code).second)rows.push_back(stocks.at(code));
    };
    for(const auto& code:pilot)add(code);
    // A repeatable, spread-out extension across both boards.
    if(rows.size()<limit&&limit<stocks.size()){
        std::vector<string> rest;
        for(const auto& [code,_]:stocks)if(!selected.contains(code))rest.push_back(code);
        auto n=limit-rows.size();
        for(size_t i=0;i<n;++i)add(rest[i*rest.size()/n]);
    }
    for(const auto& [code,_]:stocks)add(code);
    return rows;
}

// Compare only days with a complete, point-in-time identity list for the
// selected cohort. A price, a count, or today's listing is not a past roster.
struct Coverage {
    size_t roster_days=0,priced=0,suspended=0,untraded=0,missing=0;
    void quote(const json& q){
        if(!q.empty()&&priced_quote(q))++priced;
        else if(text(q,"status")=="suspended")++suspended;
        else if(text(q,"status")=="untraded")++untraded;
        else ++missing;
    }
    json report()const{
        return {{"roster_days",roster_days},{"member_sessions",priced+suspended+untraded+missing},
                {"priced",priced},{"suspended",suspended},{"untraded",untraded},{"missing",missing}};
    }
};
json historical_coverage(const Market& market,const std::vector<const json*>& selected,
                         const Index& candidates,const string& cutoff){
    const auto end=std::upper_bound(market.dates.begin(),market.dates.end(),cutoff);
    auto session=[&](const string& day){return std::binary_search(market.dates.begin(),end,day);};
    Coverage base,other;
    if(market.data.contains("rosters"))for(const auto& [day,_]:market.data.at("rosters").items()){
        if(!session(day))continue;
        ++base.roster_days;
        for(const auto* stock:selected)if(market.member(*stock,day)){
            const auto& quotes=stock->at("quotes");
            auto it=std::lower_bound(quotes.begin(),quotes.end(),day,
                [](const json& q,const string& d){return q.at("date").get_ref<const string&>()<d;});
            base.quote(it!=quotes.end()&&it->at("date")==day?*it:empty);
        }
    }
    std::map<string,size_t> counts;
    for(const auto* stock:selected){
        const auto& c=find(candidates,text(*stock,"code"));
        if(!c.contains("roster")||c.at("listed")!=stock->at("listed"))continue;
        const auto until=text(c,"delisted");
        for(const auto& r:c.at("roster")){
            const auto day=text(r,"date");
            if(r.at("member")==true&&(day<c.at("listed")||(!until.empty()&&day>=until)))continue;
            if(session(day))++counts[day];
        }
    }
    for(const auto& [_,n]:counts)if(n==selected.size())++other.roster_days;
    if(other.roster_days)for(const auto* stock:selected){
        const auto& c=find(candidates,text(*stock,"code"));
        Index quotes;
        if(c.contains("quotes"))for(const auto& q:c.at("quotes"))quotes.emplace(text(q,"date"),&q);
        for(const auto& r:c.at("roster")){
            auto day=text(r,"date");
            if(r.at("member")==true&&counts.contains(day)&&counts.at(day)==selected.size())
                other.quote(find(quotes,day));
        }
    }
    return {{"sessions",end-market.dates.begin()},{"base",base.report()},{"candidate",other.report()}};
}

// Keep the switch table local to one rehearsal. A source reference includes
// the release/manifest and the exact row, so equal values still test routing.
json rehearse(const json& report,const string& group){
    json prior=json::array(),proposed=json::array();
    int switched=0,missing=0;
    size_t offset=0;
    for(const auto& row:report.at("rows")){
        ++offset;
        if(row.at("group")!=group)continue;
        prior.push_back({offset,"base",row.at("base")});
        if(row.at("base").is_null())++missing;
        if(row.at("status")=="added"||row.at("status")=="same"){
            proposed.push_back({offset,"candidate",row.at("candidate")});
            ++switched;
        }else proposed.push_back(prior.back());
    }
    check(switched>0,"该类别没有可试用的无冲突字段，请核实候选数据或改选类别");
    json snapshot={{"release_id",report.at("release_id")},{"source","base"},{"group",group},
                   {"source_index",report.at("source_index")},{"cutoff_at",report.at("cutoff_at")},
                   {"period",report.at("period")},{"sample",report.at("sample")},{"fields",std::move(prior)}};
    auto state=snapshot;
    auto activate=[&](bool permitted,int remaining,double price){
        // All exceptional exits restore both the routing and the resolved data.
        try{
            check(permitted,"权限失效");
            check(remaining>0,"额度耗尽");
            check(price>0,"收盘价异常");
            state["source"]=report.at("candidate_sha256");
            state["source_index"]=report.at("originals");
            state["fields"]=proposed;
        }catch(const std::invalid_argument&){
            state=snapshot;
            throw;
        }
    };
    const auto before=sha256(snapshot.dump());
    activate(true,1,1);
    const auto activated=sha256(state.dump());
    json failures=json::array();
    for(int fault=0;fault<3;++fault){
        activate(true,1,1);
        check(state!=snapshot,"未切换隔离数据");
        try{
            activate(fault!=0,fault==1?0:1,fault==2?0:1);
        }catch(const std::invalid_argument& e){
            failures.push_back({{"reason",e.what()},{"restored",state==snapshot},{"missing",missing},
                                {"digest",sha256(state.dump())}});
        }
    }
    return {{"group",group},{"switched",switched},{"activated_digest",activated},
            {"failures",failures},{"restored",state==snapshot&&failures.size()==3&&activated!=before},
            {"before",{{"release_id",report.at("release_id")},{"source","base"},{"digest",before},
                       {"source_index",report.at("source_index")}}}};
}
}
}

json source_trial(const Market& market,const json& request){
    using namespace trial;
    const auto day=text(request,"date"),size=text(request,"sample"),period=request.value("period","");
    check(text(request,"release_id")==market.version,"请指定原发布版本");
    check(std::binary_search(market.dates.begin(),market.dates.end(),day),"请选择该版本中的交易日");
    check(size=="20"||size=="100"||size=="all","请指定 20、100 或全部样本");
    check(period.empty()||(quarter(period)&&period<=day),"报告期应为不晚于对照日的季末");
    const json absent=nullptr;
    const auto& input=request.contains("candidate")?request.at("candidate"):absent;
    json out={{"release_id",market.version},{"date",day},{"cutoff_at",day+" 15:00:00"},{"sample",size},
              {"period",period},{"provider",""},{"rows",json::array()},{"warnings",json::array()},
              {"summary",json::array()},{"metrics",json::array()},
              {"source_index",{{"release_id",market.version},{"source",text(market.data,"source")}}}};
    if(market.data.contains("evidence_files"))out["source_index"]["evidence_files"]=market.data.at("evidence_files");
    const auto candidates=validate_input(input,out);
    Index stocks;
    for(const auto& c:market.data.at("securities"))stocks.emplace(text(c,"code"),&c);
    const auto chosen=sample(stocks,size);
    out["history"]=historical_coverage(market,chosen,candidates,day);
    Comparison c{out,day,period,!input.is_null()};
    for(const auto* stock:chosen)c.stock(market,*stock,find(candidates,text(*stock,"code")));
    auto& warnings=out["warnings"];
    if(!market.data.contains("rosters")||!market.data.at("rosters").contains(day))
        warnings.push_back("该日缺少完整逐股名录，在市范围仅供样本核对。");
    if(c.active<int(chosen.size()))warnings.push_back("退市、当日不在市或尚无历史覆盖的证券仅核对身份。");
    for(const auto& [code,r]:candidates)if(size=="all"&&!stocks.contains(code)){
        c.code=code;c.name="候选独有";
        c.field("roster","listed","上市日期","",code,empty,*r,nullptr,r->at("listed"),"原发布无此证券，待核身份");
    }
    out["count"]=chosen.size();
    out["active"]=c.active;
    for(const auto& [_,s]:c.summary)out["summary"].push_back(s.report());
    for(const auto& [_,m]:c.metrics)out["metrics"].push_back(m.report());
    // Bind the exact release's row keys to their original references, even
    // if the collector directory was archived after publishing.
    std::string references;
    for(const auto& row:out.at("rows")){
        if(row.at("base").is_null())continue;
        references+=json::array({row.at("code"),row.at("group"),row.at("field"),row.at("key"),
            row.at("base_pub"),row.at("base_source"),text(row,"base_raw_path")}).dump()+"\n";
    }
    out["source_index"]["references_sha256"]=sha256(references);
    if(c.conflicts)warnings.push_back("冲突项保留双方依据，需用原始公告裁定，不能直接切换。");
    if(c.lost)warnings.push_back("试补后部分原有指标失去计算依据，须逐笔复核。");
    if(input.is_null())out["decision"]="继续使用免费源。先核对缺项，再用已授权的同样本数据评估。";
    else{
        warnings.push_back("仅在隔离副本试补。指标覆盖按收盘时可用记录复算，经营数据暂不评估预测误差。");
        if(out.at("terms").at("annual_cny")!=0)
            out["decision"]="继续使用免费源。年费未知或超出当前 0 元预算。";
        else if(c.lost)out["decision"]="继续使用免费源。试补造成原有指标缺失，暂不切换。";
        else if(!c.added)out["decision"]="继续使用免费源。同样本没有可补充的新字段。";
        else if(c.conflicts)out["decision"]="保留免费主源，待冲突裁定后再评估局部补充。";
        else if(c.improved)out["decision"]="建议局部补充。保留免费主源，新增可算项须逐笔核实并由本人确认。";
        else out["decision"]="继续使用免费源。候选有新增字段，尚未增加可计算的估值指标。";
    }
    if(request.contains("drill")){
        check(!input.is_null()&&request.value("confirmed",false),"回退演练需要候选数据及本人确认");
        const auto group=request.at("drill").get<string>();
        auto drill=rehearse(out,group);
        // Route just the confirmed category through the same comparison and
        // valuation logic. Other candidate tables must not improve its result.
        json isolated={{"rows",json::array()}};
        Comparison routed{isolated,day,period,true};
        for(const auto* stock:chosen){
            const auto& candidate=find(candidates,text(*stock,"code"));
            json subset=json::object();
            for(const auto* key:{"code","listed","delisted","roster"})
                if(candidate.contains(key))subset[key]=candidate.at(key);
            if(candidate.contains(group))subset[group]=candidate.at(group);
            if(group=="dividends"&&candidate.contains("dividend_reviews"))
                subset["dividend_reviews"]=candidate.at("dividend_reviews");
            routed.stock(market,*stock,subset);
            isolated["rows"].clear();
        }
        drill["metrics"]=json::array();
        for(const auto& [_,m]:routed.metrics)drill["metrics"].push_back(m.report());
        out["drill"]=std::move(drill);
    }
    return out;
}
}
