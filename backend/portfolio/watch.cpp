#include "portfolio/watch.hpp"
#include "portfolio/tracking.hpp"
#include "valuation/forecast.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>

namespace cs {
namespace {
using std::string;
struct Rule {
    const char *key,*metric,*title,*label,*unit;
    bool at_most;
    double maximum;
};
constexpr Rule rules[]={
    {"buy","close","触及买入观察价","收盘价","元",true,1e9},
    {"review","close","触及减仓复核价","收盘价","元",false,1e9},
    {"exit","close","触及退出复核价","收盘价","元",false,1e9},
    {"pe_max","pe","市盈率达到观察条件","市盈率","倍",true,1e9},
    {"pb_max","pb","市净率达到观察条件","市净率","倍",true,1e9},
    {"yield_min","yield","股息率达到观察条件","股息率","%",false,10000}
};
void require(bool ok,const char* why){if(!ok)throw std::invalid_argument(why);}
string text(const json& obj,const char* key,size_t max=128){
    require(obj.contains(key)&&obj.at(key).is_string(),"缺少自选字段或字段类型不正确");
    const auto s=obj.at(key).get<string>();
    require(s.size()<=max&&s.find('\0')==string::npos,"自选字段过长或含无效字符");
    const auto first=s.find_first_not_of(" \t\r\n");
    return first==string::npos?"":s.substr(first,s.find_last_not_of(" \t\r\n")-first+1);
}
const json* company(const Market& market,const string& code){
    const auto* stock=market.find_security(code);
    return stock&&market.member(*stock,market.dates.back())?stock:nullptr;
}
json reports(const json& c,const string& day){
    json result=json::object();
    for(auto key:{"filings","earnings","financials"})if(c.contains(key)){
        for(const auto& row:c.at(key)){
            const auto& period=row.at("period").get_ref<const string&>();
            const auto& pub=row.at("pub").get_ref<const string&>();
            if(period<=day&&visible(pub,day)&&(!result.contains(period)||
               publication_key(result.at(period))<publication_key(pub)))result[period]=pub;
        }
    }
    return result;
}
void configure(json& item,const json& body,const string& day){
    auto& state=item.at("_state");
    if(body.contains("group"))item["group"]=text(body,"group",120);
    if(body.contains("note"))item["note"]=text(body,"note",3000);
    for(auto key:{"enabled","reports"})if(body.contains(key)){
        require(body.at(key).is_boolean(),"提醒开关无效");
        if(item.at(key)!=body.at(key)){
            // A newly enabled filing rule observes subsequent disclosures only.
            state.erase("reports");
            if(string(key)=="enabled"){
                state["inside"]=json::object();
                // Resuming establishes a new observation window at today's
                // close. Never replay conditions that occurred while paused.
                state.erase("day");
            }
        }
        item[key]=body.at(key);
    }
    const string basis=body.contains("basis")?text(body,"basis"):item.at("basis").get<string>();
    require(basis=="rolling"||basis=="annual","请选滚动或年报口径");
    const bool basis_changed=item.at("basis")!=basis;
    item["basis"]=basis;
    const string plan_id=body.contains("plan_id")?text(body,"plan_id"):item.at("plan_id").get<string>();
    if(body.contains("plan_id")){
        if(plan_id.empty()){
            item["plan_id"]="";item["plan_date"]="";item["plan_saved_at"]="";
            item.erase("_inputs");
        }else{
            require(body.contains("plan")&&body.at("plan").is_object(),"找不到估值记录");
            const auto& plan=body.at("plan");
            require(plan.at("id")==plan_id&&plan.at("code")==item.at("code")&&
                    valid_date(plan.at("date").get<string>())&&plan.at("date")<=day,"估值记录与自选证券或日期不符");
            // Snapshot the approved valuation, not the editable browser fields.
            const auto result=forecast(plan.at("inputs"));
            item["plan_id"]=plan_id;item["plan_date"]=plan.at("date");item["plan_saved_at"]=plan.at("saved_at");
            item["_inputs"]=plan.at("inputs");
            const auto& base=result.at("scenarios").at("base");
            const json levels={{"buy",result.at("discipline").at("ceiling")},
                               {"review",base.at("review_price")},{"exit",base.at("exit_price")}};
            for(auto key:{"buy","review","exit"}){
                if(item.at(key)!=levels.at(key))state["inside"].erase(key);
                item[key]=levels.at(key);
            }
        }
    }
    for(const auto& rule:rules){
        const bool price=string(rule.metric)=="close";
        if(price&&!plan_id.empty())continue;
        if(basis_changed&&!price)state["inside"].erase(rule.key);
        if(!body.contains(rule.key))continue;
        const auto& field=body.at(rule.key);
        if(!field.is_null()){
            require(field.is_number(),"提醒阈值必须填数字或留空");
            const double v=field.get<double>();
            require(std::isfinite(v)&&v<=rule.maximum&&(v>0||(v==0&&string(rule.key)=="yield_min")),
                    "股息率下限应为 0 至 10000%，其他手填阈值须大于 0 且不超过 10 亿");
        }
        if(item.at(rule.key)!=field)state["inside"].erase(rule.key);
        item[rule.key]=field;
    }
    double lower=0;
    for(auto key:{"buy","review","exit"})if(item.at(key).is_number()){
        const double v=item.at(key).get<double>();
        require(v>=lower,"请按买入观察价 ≤ 减仓复核价 ≤ 退出复核价设置");
        lower=v;
    }
}
bool matches(const json& row,const json& item,const Rule& rule){
    const auto& v=row.at(rule.metric);
    const auto& limit=item.at(rule.key);
    return v.is_number()&&limit.is_number()&&(rule.at_most?v<=limit:v>=limit);
}
string number(const json& v){
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s<<std::setprecision(9)<<v.get<double>();
    return s.str();
}
// Keep event generation separate from delivery. An external channel could
// consume these stable event IDs later without re-evaluating the rules.
bool evaluate(const Market& market,const json& c,json& item,json& alerts,const string& day,json* track){
    auto& state=item["_state"];
    auto notify=[&](const string& kind,const string& title,const string& message,const json& value,const json& threshold){
        alerts.push_back({{"id",random_token().substr(0,32)},{"kind",kind},{"title",title},{"message",message},
            {"date",day},{"created_at",now_cn()},{"release_id",market.version},{"name",c.at("name")},
            {"code",c.at("code")},{"value",value},{"threshold",threshold},{"basis",item.at("basis")},{"read",false}});
    };
    const bool annual=item.at("basis")=="annual";
    const auto row=valuation(c,day,annual,false);
    // Resolve new evidence before looking at any close on this trading day.
    const bool tracked=track&&tracking_close(market,c,*track,alerts,day,row.at("close"),true);
    for(const auto& rule:rules){
        const auto& v=row.at(rule.metric);
        const auto& limit=item.at(rule.key);
        // A missing quote, loss, or missing dividend record is neither a
        // trigger nor a confirmed departure from the previous condition.
        if(!v.is_number()||!limit.is_number())continue;
        const bool inside=matches(row,item,rule);
        if(inside&&!state["inside"].value(rule.key,false)){
            const string prefix=string(rule.metric)=="close"?"":(annual?"年报":"滚动");
            notify(rule.key,rule.title,prefix+rule.label+" "+number(v)+rule.unit+
                   (rule.at_most?" ≤ ":" ≥ ")+number(limit)+rule.unit,v,limit);
        }
        state["inside"][rule.key]=inside;
    }
    if(item.at("reports").get<bool>()){
        const auto current=reports(c,day);
        if(state.contains("reports")){
            auto& seen=state.at("reports");
            const auto previous=seen.empty()?string{}:seen.rbegin().key();
            for(const auto& [period,pub]:current.items()){
                const bool known=seen.contains(period);
                if(known&&publication_key(seen.at(period))>=publication_key(pub))continue;
                // Backfilling old years does not count as new publication.
                if((known||period>previous)&&(!track||!tracking_report(*track,period,pub)))
                    notify("report",known?"财报披露版本更新":"新增可见财报",
                           period+" 报告期 · 披露或修订 "+pub.get<string>(),nullptr,nullptr);
                seen[period]=pub;
            }
        }else state["reports"]=current;
    }
    state["day"]=day;
    return tracked;
}
}

void watch_change(const Market& market,json& book,const json& body){
    auto action=text(body,"action");
    if(action=="read"||action=="read_all"){
        const string id=action=="read"?text(body,"id"):"";
        if(book.contains("alerts"))for(auto& alert:book.at("alerts")){
            if(action=="read_all"||alert.at("id")==id){
                alert["read"]=true;
                if(action=="read")return;
            }
        }
        require(action=="read_all","找不到这条提醒");
        return;
    }
    require(action=="add"||action=="update"||action=="remove","不支持的自选操作");
    const auto code=text(body,"code");
    if(book.contains("items")){
        auto& items=book.at("items");
        for(auto it=items.begin();it!=items.end();++it)if(it->at("code")==code){
            require(action!="add","已在自选股中");
            if(action=="remove"){
                detach_tracking(book,code);
                items.erase(it);
            }
            else{
                auto item=*it;
                configure(item,body,market.dates.back());
                if(item.at("enabled")!=it->at("enabled")){
                    if(auto* track=active_tracking(book,code)){
                        track->at("_inside").clear();
                        track->at("active").clear();
                    }
                }
                *it=std::move(item);
            }
            return;
        }
    }
    require(action=="add","未找到该自选股");
    const auto* c=company(market,code);
    require(c,"最新批次中没有该在市证券");
    json item={{"code",code},{"name",c->at("name")},{"industry",c->value("industry","")},
               {"group",""},{"note",""},{"added_at",now_cn()},{"reports",true},{"enabled",true},
               {"basis","rolling"},{"plan_id",""},{"plan_date",""},{"plan_saved_at",""},
               {"_state",{{"inside",json::object()}}}};
    for(const auto& rule:rules)item[rule.key]=nullptr;
    configure(item,body,market.dates.back());
    if(!book.contains("items"))book["items"]=json::array();
    book.at("items").insert(book.at("items").begin(),item);
}

bool watch_refresh(const Market& market,json& book){
    if(!book.contains("items")||book.at("items").empty())return false;
    bool changed=false;
    if(!book.contains("alerts")){book["alerts"]=json::array();changed=true;}
    for(auto& item:book.at("items")){
        const bool enabled=item.at("enabled").get<bool>();
        auto* track=active_tracking(book,item.at("code"));
        if(!enabled&&!track)continue;
        const auto* c=market.find_security(item.at("code"));
        if(!c||!market.member(*c,market.dates.back())){
            if(track&&!track->at("active").empty()){
                track->at("active").clear();
                changed=true;
            }
            if(!c||!track)continue;
        }
        auto& state=item.at("_state");
        const auto last=state.value("day","");
        if(last>market.dates.back())continue;
        const auto before=state;
        auto& alerts=book.at("alerts");
        const auto count=alerts.size();
        auto check_day=[&](const string& day){
            if(enabled&&market.member(*c,day)){
                changed=evaluate(market,*c,item,alerts,day,track)||changed;
            }else if(track){
                // Muting the watch stops notifications, not the evidence audit.
                // Never compare stale or absent quotes to a threshold.
                changed=tracking_close(market,*c,*track,alerts,day,nullptr,enabled)||changed;
                state["day"]=day;
            }
        };
        // Replay newly received closes in chronological order after downtime.
        // A new watch starts today, never on the first day of its history.
        if(!last.empty()&&last<market.dates.back()){
            auto begin=std::upper_bound(market.dates.begin(),market.dates.end(),last);
            for(auto d=begin;d!=market.dates.end();++d)check_day(*d);
        }else check_day(market.dates.back());
        changed=changed||state!=before||count!=alerts.size();
    }
    return changed;
}

json watch_view(const Market& market,const json& book){
    const auto& day=market.dates.back();
    json items=json::array(),alerts=book.contains("alerts")?book.at("alerts"):json::array();
    std::reverse(alerts.begin(),alerts.end());
    std::stable_sort(alerts.begin(),alerts.end(),[](const json& a,const json& b){return a.at("date")>b.at("date");});
    size_t unread=0;
    for(const auto& event:alerts)if(!event.at("read").get<bool>())++unread;
    if(book.contains("items"))for(const auto& item:book.at("items")){
        json view=item;
        view.erase("_state");view.erase("_inputs");
        const string code=item.at("code");
        if(book.contains("tracking")&&book.at("tracking").contains(code)){
            const auto& group=book.at("tracking").at(code);
            const string id=group.at("current");
            if(!id.empty())view["fiscal"]=tracking_summary(group.at("tracks").at(id));
        }
        view["active"]=json::array();view["irr_pct"]=nullptr;view["period"]="";
        const auto* c=company(market,item.at("code"));
        if(c){
            const auto row=valuation(*c,day,item.at("basis")=="annual",false);
            for(auto key:{"name","industry","close","pe","pb","yield","reason"})view[key]=row.at(key);
            const auto periods=reports(*c,day);
            if(!periods.empty())view["period"]=periods.rbegin().key();
            if(item.at("enabled").get<bool>())for(const auto& rule:rules)
                if(matches(row,item,rule))view["active"].push_back(rule.key);
            if(item.contains("_inputs")&&row.at("close").is_number()){
                auto inputs=item.at("_inputs");
                inputs["price"]=row.at("close");
                view["irr_pct"]=forecast(inputs).at("scenarios").at("base").at("irr_pct");
            }
        }else{
            for(auto key:{"close","pe","pb","yield"})view[key]=nullptr;
            for(auto key:{"pe","pb","yield"})view["reason"][key]="最新样本未收录或已退市";
        }
        items.push_back(std::move(view));
    }
    return {{"items",std::move(items)},{"alerts",std::move(alerts)},{"unread",unread}};
}
}
