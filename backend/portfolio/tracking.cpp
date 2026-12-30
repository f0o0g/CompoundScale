#include "portfolio/tracking.hpp"
#include "portfolio/impact.hpp"
#include "portfolio/watch.hpp"
#include <algorithm>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace cs {
namespace {
using std::string;
void require(bool ok,const char* why){if(!ok)throw std::invalid_argument(why);}
string display_price(const json& value){
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s<<std::fixed<<std::setprecision(4)<<value.get<double>();
    auto text=s.str();
    while(text.back()=='0'&&text.size()-text.find('.')>3)text.pop_back();
    return text;
}
void validate_code(const string& code){
    require(code.size()==6&&code.front()=='6'&&code.find_first_not_of("0123456789")==string::npos,
            "请选择沪市 A 股证券");
}
const json& lookup(const json& state,const string& key,const string& id){
    if(state.contains(key))for(const auto& r:state.at(key))if(r.at("id")==id)return r;
    throw std::invalid_argument("找不到对应的单财年估值或预测，请重新读取");
}
const json* account(const json& book,const string& code){
    return book.contains("tracking")&&book.at("tracking").contains(code)?&book.at("tracking").at(code):nullptr;
}
void log_action(json& group,const string& action,const string& reason=""){
    group.at("actions").push_back({{"valuation_id",group.at("current")},{"action",action},
                                   {"reason",reason},{"created_at",now_cn()}});
}
json public_track(const json& track){
    auto out=tracking_summary(track);
    out["changes"]=track.at("changes");
    out["fields"]=operating_fields(track.at("_basis"));
    return out;
}
json bind_version(const Market& market,const json& state,const json& body){
    const auto& price=lookup(state,"fiscal_valuations",body.at("valuation_id").get<string>());
    const auto& forecast=lookup(state,"fiscal_versions",price.at("forecast_id"));
    require(price.at("confirmed_by")=="owner"&&forecast.at("confirmed_by")=="owner"&&
            price.at("prices").at("ex_dividend")==true&&price.at("code")==body.at("code")&&
            price.at("forecast_id")==body.at("forecast_id")&&price.at("review_hash")==body.at("review_hash"),
            "请按已确认的原估值和预测版本绑定提醒");
    for(auto key:{"code","review_id","review_hash","date","period","listed","target_year","release_id","snapshot_id"})
        require(price.at(key)==forecast.at(key),"估值与预测的证券、日期或审核版本不符");
    require(price.at("share_class")==forecast.at("context").at("share_class")&&
            price.at("date")<=market.dates.back(),"估值股类不符或估值日晚于最新行情");
    require(price.at("prices").at("target_date")>=market.dates.back(),"估值目标日已过，请另存新估值");
    const auto& values=price.at("valuation");
    json track={{"valuation_id",price.at("id")},{"forecast_id",forecast.at("id")},
                {"target_date",price.at("prices").at("target_date")},{"bound_at",now_cn()},
                {"buy",values.at("buy_limit")},{"review",values.at("reduce_price")},{"exit",values.at("exit_price")},
                {"pending",false},{"invalid",false},{"active",json::array()},{"changes",json::array()},
                {"_basis",fiscal_basis(forecast,price)},{"_inside",json::object()}};
    for(auto key:{"code","listed","share_class","period","date","target_year","release_id","saved_at"})
        track[key]=price.at(key);
    // A base estimate alone never establishes a buy threshold.
    if(!values.at("bear_price").is_number())track["buy"]=nullptr;
    for(auto key:{"buy","review","exit"})
        if(!track.at(key).is_number()||track.at(key)<=0)track[key]=nullptr;
    return track;
}
void notify(const Market& m,const json& company,const json& track,json& alerts,const string& day,
            const string& kind,const string& title,const string& message,const json& value=nullptr,
            const json& limit=nullptr){
    alerts.push_back({{"id",random_token().substr(0,32)},{"kind",kind},{"title",title},{"message",message},
                      {"date",day},{"created_at",now_cn()},{"release_id",m.version},{"name",company.at("name")},
                      {"code",company.at("code")},{"value",value},{"threshold",limit},{"basis","rolling"},
                      {"valuation_id",track.at("valuation_id")},{"forecast_id",track.at("forecast_id")},{"read",false}});
}
// Keep the evidence with the exact version. Leaving and later rebinding the
// same version must not clear an unresolved review or duplicate its notice.
bool append_changes(const Market& market,const json& company,json& track,json& alerts,
                    const string& day,const json& changes,bool enabled){
    bool changed=false;
    json ids=json::array();
    string reason;
    auto& saved=track.at("changes");
    for(auto change:changes){
        if(std::any_of(saved.begin(),saved.end(),[&](const json& row){return row.at("id")==change.at("id");}))continue;
        change["detected_on"]=day;
        change["release_id"]=market.version;
        if(change.at("impact")==true||change.at("invalid")==true){
            if(reason.empty()){
                auto label=change.at("label").get<string>();
                if(change.at("kind")=="filing")label=label.substr(0,label.find(" · "));
                reason=label+" · "+change.at("affected").get<string>();
            }
            track["pending"]=true;
            track["active"]=json::array();
            if(change.at("invalid")==true)track["invalid"]=true;
            ids.push_back(change.at("id"));
        }
        saved.push_back(std::move(change));
        changed=true;
    }
    if(enabled&&!ids.empty()){
        notify(market,company,track,alerts,day,"fiscal_pending","单财年估值待复核",
               reason+"。已暂停该版本的价格提醒，请核对变化和原假设。");
        alerts.back()["change_ids"]=std::move(ids);
    }
    return changed;
}
}

json* active_tracking(json& book,const string& code){
    auto group=account(book,code);
    if(!group||group->at("current")=="")return nullptr;
    return &book.at("tracking").at(code).at("tracks").at(group->at("current").get<string>());
}
json tracking_summary(const json& track){
    json out=json::object();
    for(auto key:{"code","valuation_id","forecast_id","period","date","target_date","target_year","listed",
                  "share_class","saved_at","bound_at","release_id","pending","invalid","active","buy","review","exit"})
        out[key]=track.at(key);
    return out;
}
json tracking_view(const Market& market,const json& book,const string& code,long long revision){
    validate_code(code);
    json out={{"code",code},{"date",market.dates.back()},{"release_id",market.version},{"revision",revision},
              {"current",nullptr},{"actions",json::array()},{"history",json::array()}};
    if(auto group=account(book,code)){
        out["actions"]=group->at("actions");
        for(const auto& [id,track]:group->at("tracks").items()){
            if(group->at("current")==id)out["current"]=public_track(track);
            else out["history"].push_back(public_track(track));
        }
    }
    return out;
}
void detach_tracking(json& book,const string& code){
    if(auto* current=active_tracking(book,code)){
        auto& group=book.at("tracking").at(code);
        current->at("active").clear();
        log_action(group,"unbind");
        group["current"]="";
    }
}
void tracking_change(const Market& market,json& book,const json& state,const json& body){
    const auto code=body.at("code").get<string>();
    validate_code(code);
    const auto action=body.at("action").get<string>(),id=body.at("valuation_id").get<string>();
    if(action=="bind"){
        auto track=bind_version(market,state,body);
        const auto* company=market.find_security(code);
        require(company&&market.member(*company,market.dates.back()),"当前行情中没有该在市公司");
        bool watched=false;
        if(book.contains("items"))for(const auto& item:book.at("items"))if(item.at("code")==code)watched=true;
        if(!watched)watch_change(market,book,{{"action","add"},{"code",code}});
        auto& group=book["tracking"][code];
        if(group.is_null())group={{"current",""},{"tracks",json::object()},{"actions",json::array()}};
        require(group.at("current")==body.at("previous_id")&&group.at("current")!=id,
                "当前绑定已改变或已是该版本，请重新核对");
        if(group.at("current")!="")detach_tracking(book,code);
        auto& tracks=group.at("tracks");
        if(!tracks.contains(id))tracks[id]=std::move(track);
        else{
            tracks.at(id)["_inside"]=json::object();
            tracks.at(id)["bound_at"]=now_cn();
        }
        group["current"]=id;
        log_action(group,"bind");
        return;
    }
    auto* track=active_tracking(book,code);
    require(track&&track->at("valuation_id")==id,"跟踪的估值已变化，请重新核对");
    auto& group=book.at("tracking").at(code);
    if(action=="unbind")return detach_tracking(book,code);
    if(action=="observe"){
        const auto* company=market.find_security(code);
        const auto& day=market.dates.back();
        auto pub=body.at("pub").get<string>();
        require(company&&published(pub)&&visible(pub,day),"请核对披露时间，资料应在最新交易日收盘时已公开");
        auto change=operating_change(track->at("_basis"),body);
        bool enabled=false;
        for(const auto& item:book.at("items"))if(item.at("code")==code)enabled=item.at("enabled").get<bool>();
        require(append_changes(market,*company,*track,book.at("alerts"),day,json::array({change}),enabled),
                "这条经营资料已经核对过");
        log_action(group,action,change.at("label"));
        return;
    }
    require(action=="confirm","未知估值跟踪操作");
    require(track->at("pending")==true&&track->at("invalid")==false,
            "当前无需复核或旧价已失效，请更新估值后重新绑定");
    const string reason=body.at("reason");
    require(reason.size()<=6000&&reason.find_first_not_of(" \r\n\t")!=string::npos&&reason.find('\0')==string::npos,
            "请记录保留原估值的复核理由");
    log_action(group,action,reason);
    auto& entry=group.at("actions").back();
    entry["date"]=market.dates.back();
    entry["release_id"]=market.version;
    entry["change_count"]=track->at("changes").size();
    (*track)["pending"]=false;
    (*track)["_inside"]=json::object();
}

bool tracking_close(const Market& market,const json& company,json& track,json& alerts,
                    const string& day,const json& close,bool enabled){
    auto changes=fiscal_changes(track.at("_basis"),company,day);
    bool changed=append_changes(market,company,track,alerts,day,changes,enabled);
    json active=json::array();
    if(enabled&&!track.at("pending").get<bool>()&&close.is_number()){
        auto& inside=track.at("_inside");
        for(auto key:{"buy","review","exit"}){
            const json& limit=track.at(key);
            if(!limit.is_number())continue;
            const bool buy=string(key)=="buy";
            const bool hit=buy?close<=limit:close>=limit;
            if(hit){
                active.push_back(key);
                if(!inside.value(key,false)){
                    string title=buy?"买入观察价":string(key)=="review"?"减仓复核价":"退出复核价";
                    notify(market,company,track,alerts,day,"fiscal_"+string(key),"单财年估值触及"+title,
                           "收盘价 "+display_price(close)+" 元"+(buy?" ≤ ":" ≥ ")+display_price(limit)+" 元 · 估值日 "+
                           track.at("date").get<string>(),close,limit);
                }
            }
            if(inside.value(key,false)!=hit){inside[key]=hit;changed=true;}
        }
    }
    if(track.at("active")!=active){track["active"]=std::move(active);changed=true;}
    return changed;
}

bool tracking_report(const json& track,const string& period,const string& pub){
    for(const auto& row:track.at("changes"))
        if(row.at("kind")=="filing"&&row.at("impact")==true&&row.at("period")==period&&
           publication_key(row.at("pub"))==publication_key(pub))return true;
    return false;
}

void check_tracking_source(const Market& market,const json& stored,const json& body){
    const auto& ref=body.at("tracking");
    const auto group=account(stored.at("data"),body.at("code"));
    require(group&&ref.at("checked")==true&&ref.at("revision")==stored.at("revision")&&
            body.at("release_id")==market.version&&body.at("date")==market.dates.back()&&
            group->at("current")!=""&&group->at("current")==ref.at("valuation_id"),
            "行情或跟踪版本已变化，请重新核对试算依据");
    const auto& track=group->at("tracks").at(group->at("current").get<string>());
    const auto* company=market.find_security(body.at("code"));
    require(company&&company->at("listed")==track.at("listed")&&body.at("period")==track.at("period"),
            "试算公司或报告期与原预测不一致");
    const auto& ids=ref.at("change_ids");
    const auto& changes=track.at("changes");
    require(ids.is_array()&&!ids.empty()&&ids.size()<=changes.size(),"请勾选要复核的变化");
    std::set<string> selected,fields;
    for(const auto& id:ids){
        auto found=std::find_if(changes.begin(),changes.end(),[&](const json& c){return c.at("id")==id;});
        require(found!=changes.end()&&selected.insert(id.get<string>()).second,"试算引用的变化不存在或重复");
        const auto field=found->at("field").get<string>();
        require(field.empty()||fields.insert(field).second,"同一假设只能选择一个新值");
    }
}
}
