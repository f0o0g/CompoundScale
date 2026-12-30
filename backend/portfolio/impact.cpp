#include "portfolio/impact.hpp"
#include "market/records.hpp"
#include "research/fiscal.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>

namespace cs {
namespace {
using std::string;
using fiscal_impl::field;
using fiscal_impl::list;
using fiscal_impl::number;
using fiscal_impl::require;

json change(const json& basis,const string& kind,const string& key,const string& label,
            const string& period,const string& pub,const json& old,const json& value,
            const string& unit,const string& source,const string& affected,string missing={},
            bool impact=true,bool invalid=false){
    // No observation time, quote or current release ID in the event identity.
    // A restart, a new daily release and a restore must recognize the same event.
    const auto id=sha256(json::array({basis.at("code"),basis.at("listed"),kind,key}).dump());
    json delta=nullptr,pct=nullptr;
    if(old.is_number()&&value.is_number()){
        const double from=old.get<double>(),diff=value.get<double>()-from;
        if(std::isfinite(diff)){
            delta=diff;
            const double relative=from!=0?100.*diff/std::abs(from):0;
            if(from!=0&&std::isfinite(relative))pct=relative;
        }
    }
    if(source.empty())missing+=(missing.empty()?"":"；")+string("原件出处待核");
    return {{"id",id},{"kind",kind},{"label",label},{"period",period},{"pub",publication_key(pub)},
            {"old",old},{"value",value},{"unit",unit},{"delta",delta},{"pct",pct},{"source",source},
            {"affected",affected},{"missing",missing},{"impact",impact},{"invalid",invalid},{"field",""}};
}

string month(int year,int m){
    return std::to_string(year)+(m<10?"-0":"-")+std::to_string(m);
}
std::pair<string,string> months(const string& period){
    const auto start=period.substr(0,7);
    const auto end=period.size()==15?period.substr(8):start;
    require((period.size()==7||(period.size()==15&&period[7]=='~'))&&valid_date(start+"-01")
            &&valid_date(end+"-01")&&start<=end,"经营期间请填 YYYY-MM 或 YYYY-MM~YYYY-MM");
    return {start,end};
}

json fields(const json& forecast){
    const auto& x=forecast.at("draft").at("scenarios").at("base");
    const auto& result=forecast.at("result").at("scenarios").at("base");
    const int year=forecast.at("target_year");
    const auto report=forecast.at("period").get<string>();
    const auto period=month(year,std::stoi(report.substr(5,2))%12+1)+"~"+month(year,12);
    json options=json::array();
    auto add=[&](const string& key,const string& label,const string& unit,const string& scope,
                 const json& value,const string& affected,bool writable=true){
        if(!value.is_number())return;
        options.push_back({{"field","base."+key},{"label",label},{"period",period},{"unit",unit},
            {"scope",scope},{"value",value},{"affected",affected},{"writable",writable}});
    };
    const string income="营业收入、归母净利润与每股收益";
    const string profit="营业成本、归母净利润与每股收益";
    const string group="合并口径";
    if(x.value("method","margin")=="industry"){
        const auto& op=result.at("operations");
        const bool hydro=forecast.at("code")=="600900";
        const bool direct=x.at("mode")==0;
        const bool split=number(x,"known_months")>0;
        // Derived volume and settlement prices can be compared but must never
        // be pasted into a different path or added on top of known months.
        if(hydro){
            add("power","售电量","亿千瓦时","合并口径 · 对外售电",number(op,"power"),income,direct&&!split);
            add("tariff","平均结算电价","元/千瓦时","合并口径 · 对外售电不含税",number(x,"tariff"),income);
        }else{
            add("volume","原铝外销量","万吨","合并口径 · 原铝对外销售",number(op,"volume"),income,!split);
            add("price","原铝结算价","元/吨","合并口径 · 原铝不含税结算",number(op,"realized_price"),income,direct);
            add("power_price","综合用电成本","元/千瓦时","外购不含税与自备电加权",number(x,"power_price"),profit);
        }
    }else{
        add("revenue","营业收入","亿元",group,number(x,"revenue"),income);
        if(x.value("method","margin")=="margin"){
            add("parent_margin","归母净利率","%",group,number(x,"parent_margin"),"归母净利润与每股收益");
            add("net_margin","合并净利率","%",group,number(x,"net_margin"),"合并净利润与少数股东损益");
        }else add("cost","营业成本","亿元",group,number(x,"cost"),profit);
    }
    if(x.value("method","margin")!="margin"){
        for(const auto& [key,label]:std::map<string,string>{{"expenses","税金及其他期间费用"},{"finance","财务费用"},
                {"other","其他净收益"},{"minority","少数股东损益"},{"tax_adjustment","所得税调整额"}})
            add(key,label,"亿元",group,number(x,key),"归母净利润与每股收益");
        add("tax_pct","实际所得税率","%",group,number(x,"tax_pct"),"所得税与归母净利润");
    }
    return options;
}

string sources(const json& r){
    string out;
    std::set<string> seen;
    for(const auto& src:list(r,"sources")){
        const auto s=src.get<string>();
        if(!s.empty()&&seen.insert(s).second)out+=(out.empty()?"":"、")+s;
    }
    return out;
}

void reports(const json& b,const json& c,const string& day,json& out){
    const string year=std::to_string(b.at("target_year").get<int>());
    const auto& refs=b.at("reports");
    for(const auto& [period,history]:fiscal_impl::disclosures(c,day)){
        const auto& [pub,r]=*history.rbegin();
        const bool linked=refs.contains(period);
        const bool annual=period==year+"-12-31";
        const bool forward=period>b.at("period")&&period.starts_with(year+"-");
        if(!linked&&!forward)continue;
        // The original context may have included a manual override. Compare
        // the filing to its *published* baseline before comparing to the model.
        const auto prior=linked?refs.at(period):json::object();
        const auto initial=prior.value("pub","");
        if(!initial.empty()&&pub<publication_key(initial))continue;
        // A manually filled report can later acquire a published version in
        // a backfill. Its original publication timestamp can predate the
        // forecast even though the frozen evidence did not include it.
        if(initial.empty()&&visible(pub,b.at("date"))&&(!linked||r.at("cancelled")==true))continue;
        const auto current=fiscal_impl::facts(r);
        const auto previous=prior.value("values",json::object());
        if(linked&&!initial.empty()&&current==previous&&!r.at("cancelled").get<bool>()&&
           r.at("conflicts").empty())continue;
        const auto reference=linked?prior.value("adopted",previous):annual?b.at("annual"):json::object();
        const bool cancelled=r.at("cancelled")==true;
        const bool conflict=!r.at("conflicts").empty();
        if(!initial.empty()&&pub==publication_key(initial)&&current==previous&&
           prior.value("conflicts",json::object())==r.at("conflicts")&&!cancelled)continue;
        string missing;
        if(cancelled)missing="原披露已撤销，待核替代版本";
        else if(conflict)missing="同一时点披露冲突，冲突项留空";
        else if(!linked&&!annual)missing="累计期间与全年预测不同，不直接相减";
        const auto event=sha256(json::array({period,pub,current,cancelled,r.at("conflicts")}).dump());
        const auto source=sources(r);
        const string title=cancelled?"财报撤销":linked?"财报更正":annual?"年报披露":"新一期财报";
        json details=json::array();
        string affected;
        // One notification per publication, preserving all changed fields.
        for(const auto& [key,label]:std::initializer_list<std::pair<string,string>>{
                {"profit","归母净利润"},{"revenue","营业收入"},{"net_profit","合并净利润"},{"eps","基本 EPS"}}){
            const auto before=number(reference,key),after=number(current,key);
            if(!cancelled&&!r.at("conflicts").contains(key)&&
               ((linked&&(initial.empty()?before:number(previous,key))==after)||(before.is_null()&&after.is_null())))continue;
            if(before.is_null()&&after.is_null()&&!r.at("conflicts").contains(key))continue;
            const auto unit=key=="eps"?"元/股":"亿元";
            string gap=missing;
            if(!cancelled&&after.is_null()&&gap.empty())gap="新版本缺少该项目";
            if(!affected.empty())affected+="、";
            affected+=label;
            details.push_back(change(b,"filing",event,title+" · "+label,period,pub,before,after,unit,source,label,gap));
        }
        if(details.empty()&&linked&&!cancelled&&!conflict)continue;
        if(details.empty())details.push_back(change(b,"filing",event,title,period,pub,nullptr,nullptr,"",source,
            "报告期实绩",missing.empty()?"缺少可核对的同口径数值":missing));
        auto entry=details.front();
        entry["affected"]=(affected.empty()?string("报告期实绩"):affected)+"，请核对剩余期假设、每股收益和估值依据";
        entry["details"]=std::move(details);
        out.push_back(std::move(entry));
    }
}

void shares(const json& b,const json& c,const string& day,json& out){
    if(!c.contains("shares"))return;
    const auto start=b.at("date").get<string>();
    const auto* initial=effective_shares(c,start);
    const auto* current=effective_shares(c,day);
    if(initial==current)return;
    const json blank=json::object();
    const auto& old=initial?*initial:blank;
    const auto& fresh=current?*current:blank;
    const bool rollback=initial&&(!current||current->at("date")<initial->at("date"));
    const auto* cause=current;
    if(rollback){
        cause=nullptr;
        for(const auto& row:c.at("shares"))if(row.at("date")==initial->at("date")&&visible(row.at("pub"),day)
            &&(!cause||publication_key(row.at("pub"))>publication_key(cause->at("pub"))))cause=&row;
    }
    if(!cause)return;
    const bool total=number(old,"total")!=number(fresh,"total");
    const auto key=total?"total":"a";
    const auto before=number(old,key,1e8),after=number(fresh,key,1e8);
    if(before==after&&!rollback)return;
    auto pub=publication_key(cause->at("pub"));
    auto id=sha256(json::array({cause->at("date"),pub,key,after,rollback}).dump());
    out.push_back(change(b,"shares",id,rollback?"股本记录撤销":total?"总股本变化":"A 股股本变化",
        cause->at("date"),pub,before,after,"亿股",cause->value("source",""),
        "请核对加权股数、每股收益及参与分配股数，期末股本不能直接替换加权股数",
        after.is_null()?"缺少有效股本":before.is_null()?"原股本待核":""));
}

json per_share(const json& r){
    auto dps=number(r,"dps_a");
    const auto ten=number(r,"per_ten",10),total=number(r,"cash_a"),base=number(r,"base_a");
    if(ten.is_number()){
        if(dps.is_number()&&std::abs(dps.get<double>()-ten.get<double>())>1e-9)return nullptr;
        dps=ten;
    }
    if(total.is_number()&&base.is_number()&&base>0){
        if(dps.is_number()&&std::round(dps.get<double>()*base.get<double>()*100)!=std::round(total.get<double>()*100))
            return nullptr;
        if(dps.is_null())dps=total.get<double>()/base.get<double>();
    }
    return dps.is_number()&&dps>=0?dps:json(nullptr);
}

void payments(const json& b,const json& c,const string& day,json& out){
    // Keep cancelled events until rights have been checked. A cancellation
    // must not make the original planned ex-date spring back into force.
    RecordIndex latest;
    for(const auto& r:list(c,"dividends")){
        if(!visible(r.at("pub"),day)||b.at("share_class")!=r.value("share_class","A"))continue;
        auto& prior=latest[r.at("id").get<string>()];
        if(!prior||publication_key(r.at("pub"))>publication_key(prior->at("pub")))prior=&r;
    }
    const auto date=b.at("date").get<string>();
    auto planned=b.at("flows");
    auto known=b.at("payments");
    // A later release may link the vendor period ID to the reviewed event.
    // Apply that explicit mapping to the lookup only, leaving old evidence intact.
    if(c.contains("dividend_aliases"))for(const auto& [from,to]:c.at("dividend_aliases").items()){
        for(auto& flow:planned)if(flow.at("id")==from)flow["id"]=to;
        if(known.contains(from))known[to.get<string>()]=known.at(from);
    }
    std::set<string> expired;
    for(const auto& flow:planned){
        const auto id=flow.at("id").get<string>();
        const auto* r=latest.contains(id)?latest.at(id):nullptr;
        if(r&&r->value("cancelled",false))continue;
        // When the forecast has no ex-date the disclosed event takes
        // precedence. A payment already made is also no longer receivable.
        auto effective=r?r->value("ex",""):flow.value("ex_date","");
        const bool ex=!effective.empty();
        if(!ex)effective=flow.value("pay_date","");
        if(effective.empty()||effective>day||!expired.insert(id).second)continue;
        auto source=r?r->value("source",""):string("已确认估值 · ")+id;
        const string pub=r?publication_key(r->at("pub")):"";
        out.push_back(change(b,"ex",id+"|"+effective,ex?"已计入股息到达除息日":"已计入股息到达付款日",
            effective,pub,flow.at("dps"),nullptr,"元/股",source,
            "原估值日 "+date+" · "+id+" 收息权已变化，请另存估值",{},true,true));
    }
    for(const auto& [id,ptr]:latest){
        const auto& r=*ptr;
        const auto pub=publication_key(r.at("pub"));
        if(visible(pub,date)||expired.contains(id))continue;
        auto flow=std::find_if(planned.begin(),planned.end(),[&](const json& x){return x.at("id")==id;});
        const bool included=flow!=planned.end();
        const bool cancelled=r.value("cancelled",false);
        if(cancelled&&!included&&!known.contains(id))continue;
        const auto ex=r.at("ex").get<string>();
        if(r.at("year")!=b.at("target_year")&&!included&&!(ex>date&&ex<=b.at("target_date")))continue;
        const auto prior=known.value(id,json::object());
        bool same=!prior.empty();
        json data=json::object();
        for(auto k:{"ex","paid","record","cash_a","per_ten","base_a","dps_a","cancelled"}){
            if(r.contains(k))data[k]=r.at(k);
            if(r.contains(k)!=prior.contains(k)||(r.contains(k)&&r.at(k)!=prior.at(k)))same=false;
        }
        if(same)continue;
        const auto before=included?flow->at("dps"):per_share(prior);
        const auto after=cancelled?json(nullptr):per_share(r);
        auto key=sha256(json::array({id,pub,data}).dump());
        string affected="派息 "+id+" · 请核对现金额、每股股息与收息权";
        if(included){
            auto old=flow->value("ex_date","");
            affected+="，原除息日 "+(old.empty()?"待核":old);
            if(r.contains("paid"))affected+="，新付款日 "+r.at("paid").get<string>();
        }
        out.push_back(change(b,"dividend",key,cancelled?"分红撤销":"派息公告更新",ex,pub,before,after,
            "元/股",r.value("source",""),affected,cancelled?"原公告已撤销":after.is_null()?"每股金额缺失或口径冲突，待核":"",
            true,cancelled&&included));
    }
}

// Optional structured observations in a local publication. An end date
// alone does not tell us whether the value is monthly, quarterly or YTD.
void operations(const json& basis,const json& company,const string& day,json& out){
    if(!company.contains("operations")||!company.at("operations").is_array())return;
    RecordIndex latest;
    for(const auto& row:company.at("operations")){
        if(!row.is_object())continue;
        bool valid=true;
        for(const auto* key:{"field","period","scope","source","locator","pub","unit"})
            if(row.contains(key)&&!row.at(key).is_string())valid=false;
        if(!valid||(row.contains("cancelled")&&!row.at("cancelled").is_boolean())||
           (row.contains("code")&&row.at("code")!=company.at("code")))continue;
        const auto field=row.value("field",""),pub=row.value("pub","");
        if(field.empty()||!published(pub)||!visible(pub,day)||visible(pub,basis.at("date")))continue;
        const auto key=json::array({field,row.value("period",""),row.value("scope","")}).dump();
        auto& prev=latest[key];
        if(!prev||publication_key(pub)>publication_key(prev->at("pub")))prev=&row;
    }
    for(const auto& [_,ptr]:latest){
        const auto& row=*ptr;
        string key=row.at("field"),period=row.value("period","");
        if(key=="volume"&&company.at("code")=="600900")key="power";
        if(key=="price"&&company.at("code")=="600900")key="tariff";
        if(key=="aluminum_price")key="price";
        if(key=="energy_price")key="power_price";
        if(!key.starts_with("base."))key="base."+key;
        const auto& options=basis.at("fields");
        const auto it=std::find_if(options.begin(),options.end(),[&](const json& opt){return opt.at("field")==key;});
        if(it==options.end())continue;
        const auto [from,to]=months(it->at("period"));
        string source=row.value("source",""),gap;
        if(!source.empty()&&!row.value("locator","").empty())source+=" · "+row.at("locator").get<string>();
        const bool cancelled=row.value("cancelled",false);
        const bool end_only=valid_date(period);
        if(end_only){
            if(period.substr(0,7)<from||period.substr(0,7)>to||period>day)continue;
            gap="仅有截止日，缺经营期间起点，不可直接比较";
        }else{
            try{
                const auto [start,end]=months(period);
                if(end<from||start>to||end>day.substr(0,7))continue;
            }catch(const std::invalid_argument&){gap="经营期间不明确，待核";}
        }
        if(cancelled)gap="已撤销，请核对替代资料";
        if(gap.empty()){
            auto input=row;
            input["field"]=key;
            input["source"]=source;
            try{
                out.push_back(operating_change(basis,input));
                continue;
            }catch(const std::invalid_argument& e){gap=e.what();}
        }
        auto item=change(basis,"operations",sha256(row.dump()),it->at("label"),period,row.at("pub"),
                         it->at("value"),cancelled?json(nullptr):number(row,"value"),row.value("unit",""),
                         source,it->at("affected"),gap,cancelled&&it->at("period")==period&&
                         it->at("scope")==row.value("scope","")&&it->at("unit")==row.value("unit",""));
        item.update({{"field",""},{"delta",nullptr},{"pct",nullptr},{"input_field",key},
                     {"scope",row.value("scope","")},{"old_period",it->at("period")},
                     {"old_unit",it->at("unit")},{"old_scope",it->at("scope")}});
        out.push_back(std::move(item));
    }
}
}

json fiscal_basis(const json& forecast,const json& price){
    const auto& ctx=forecast.at("context");
    const auto& base=forecast.at("result").at("scenarios").at("base");
    json b={{"fields",fields(forecast)},{"reports",json::object()},{"flows",json::array()},
            {"payments",json::object()},{"target_date",price.at("prices").at("target_date")}};
    for(auto key:{"code","listed","share_class","date","period","target_year"})b[key]=ctx.at(key);
    for(auto k:{"revenue","net_profit","profit","eps"})b["annual"][k]=number(base,k);
    const auto anchor=ctx.at("period").get<string>();
    auto& refs=b["reports"];
    refs[anchor]={{"adopted",ctx.at("actual")}};
    std::set<string> cited;
    for(const auto& review:list(forecast,"review"))
        for(const auto& id:list(review,"evidence_ids"))cited.insert(id.get<string>());
    for(const auto& card:list(ctx,"cards")){
        if(card.contains("event")){
            const auto& event=card.at("event");
            b["payments"][event.at("id").get<string>()]=event;
        }
        if(!card.contains("values")||card.value("group","")!="filings")continue;
        const auto period=card.at("period").get<string>();
        if(period!=anchor&&!cited.contains(card.at("id").get<string>()))continue;
        refs[period]["values"]=card.at("values");
        refs[period]["pub"]=card.at("pub");
        refs[period]["conflicts"]=card.value("conflicts",json::object());
    }
    // Every price level has to remain valid, including a binding bear cap.
    for(const auto& [name,scenario]:price.at("valuation").at("scenarios").items()){
        if(name!="base"&&!(name=="bear"&&price.at("valuation").at("buy_limit").is_number()))continue;
        for(const auto& flow:list(scenario,"flows")){
            if(!flow.value("included",false))continue;
            json entry;
            for(auto k:{"id","dps","ex_date","pay_date"})
                if(flow.contains(k)&&!flow.at(k).is_null())entry[k]=flow.at(k);
            b["flows"].push_back(std::move(entry));
        }
    }
    return b;
}

json fiscal_changes(const json& basis,const json& company,const std::string& day){
    auto out=json::array();
    if(day<basis.at("date"))return out;
    if(company.at("code")!=basis.at("code")||company.at("listed")!=basis.at("listed")){
        out.push_back(change(basis,"identity",company.at("listed"),"证券上市身份变化",company.at("listed"),
            "",nullptr,nullptr,"","证券名录","原估值不适用于当前证券身份",{},true,true));
        return out;
    }
    if(day>basis.at("target_date"))
        out.push_back(change(basis,"expired",basis.at("target_date"),"估值目标日已过",basis.at("target_date"),
            "",nullptr,nullptr,"","已确认估值","持有期结束，请另存估值",{},true,true));
    reports(basis,company,day,out);
    shares(basis,company,day,out);
    payments(basis,company,day,out);
    operations(basis,company,day,out);
    return out;
}

json operating_fields(const json& basis){
    return basis.at("fields");
}

json operating_change(const json& basis,const json& body){
    const auto key=field(body,"field",128),period=field(body,"period",15),scope=field(body,"scope",256);
    const auto source=field(body,"source",1024),unit=field(body,"unit",64),pub=publication_key(field(body,"pub",19));
    const auto [start,end]=months(period);
    require(published(pub)&&end<=pub.substr(0,7),"请核对披露时间，经营期间不能晚于披露月份");
    require(!body.contains("code")||body.at("code")==basis.at("code"),"资料与当前证券不符");
    const auto& options=basis.at("fields");
    auto it=std::find_if(options.begin(),options.end(),[&](const json& x){return x.at("field")==key;});
    require(it!=options.end(),"找不到对应的已确认经营假设");
    const auto& prior=*it;
    const auto [from,to]=months(prior.at("period"));
    const auto value=number(body,"value");
    require(value.is_number()&&std::abs(value.get<double>())<=1e12,"请填写有效数值，缺少资料时不能用零代替");
    string gap;
    auto note=[&](const string& s){gap+=(gap.empty()?"":"；")+s;};
    if(start!=from||end!=to){
        note("期间不一致");
        string missing;
        const int year=basis.at("target_year");
        for(int i=1;i<=12;++i){
            const auto m=month(year,i);
            if(m>=from&&m<=to&&(m<start||m>end))missing+=(missing.empty()?"":"、")+m;
        }
        if(!missing.empty())note("缺 "+missing);
    }
    if(prior.at("unit")!=unit)note("单位不一致");
    if(prior.at("scope")!=scope)note("业务范围或含税口径不一致");
    const bool comparable=gap.empty();
    if(comparable){
        if(key=="base.power"||key=="base.volume"||key=="base.tariff"||key=="base.price"||
            key=="base.power_price"||key=="base.cost")require(value>=0,"请核对经营量、价格或成本的正负号");
        if(key=="base.tax_pct")require(value>=0&&value<=100,"税率需在 0 到 100 之间");
    }else note("不可直接比较，保留原假设");
    const auto event=sha256(json::array({key,period,pub,unit,scope,value,source}).dump());
    const bool changed=comparable&&prior.at("value")!=value;
    auto row=change(basis,"operations",event,prior.at("label"),period,pub,prior.at("value"),value,unit,
        source,prior.at("affected"),gap,changed);
    if(!comparable){row["delta"]=nullptr;row["pct"]=nullptr;}
    if(changed&&prior.at("writable")==true)row["field"]=key;
    if(changed&&prior.at("writable")==false)
        row["missing"]="原值为推算结果或已含实绩月份，请核对计算路径，不能直接替换";
    row.update({{"input_field",key},{"old_period",prior.at("period")},{"old_scope",prior.at("scope")},
                {"old_unit",prior.at("unit")},{"scope",scope}});
    return row;
}
}
