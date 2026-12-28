#include "market/source_trial.hpp"
#include <algorithm>
#include <cmath>
#include <set>

namespace cs {
bool cloud_trial(){
    return env("CS_CLOUD")=="1"||env("CS_HTTPS")=="1"||!env("CS_ORIGIN").empty();
}
namespace trial {
namespace {
bool label(const string& value,size_t limit=512){
    return value.find_first_not_of(" ")!=string::npos&&value.size()<=limit&&
        std::none_of(value.begin(),value.end(),[](unsigned char ch){return ch<32;});
}
void columns(const json& obj,const std::set<string>& keys,bool row=false){
    static const std::set<string> meta={"source","raw_path","raw_sha256","locator","pub","verified","cancelled"};
    check(obj.is_object(),"候选数据应为对象");
    for(const auto& [key,_]:obj.items())
        check(keys.contains(key)||(row&&meta.contains(key)),"含未支持的字段，请使用采集适配器转换");
}
bool number(const json& row,const char* key){
    return row.contains(key)&&row.at(key).is_number();
}
void numeric(const json& row,const char* key,bool positive=false,bool integer=false){
    if(!row.contains(key)||row.at(key).is_null())return;
    const auto& v=row.at(key);
    check(v.is_number()&&std::abs(v.get<double>())<=1e16&&(!positive||v>0)&&
          (!integer||(v>=0&&std::floor(v.get<double>())==v.get<double>())),"候选数值或股数无效");
}
void quote(const json& q,const string& captured){
    const auto status=text(q,"status");
    check(status.empty()||status=="priced"||status=="normal"||status=="traded"||
          status=="untraded"||status=="missing"||status=="suspended","未知行情状态");
    for(auto k:{"close","h_price","fx"})numeric(q,k,true);
    check(q.contains("close")&&(status.empty()||q.at("close").is_null()==
          (status=="suspended"||status=="untraded"||status=="missing")),"候选收盘价与交易状态矛盾");
    for(auto k:{"h_time","fx_time"})if(q.contains(k)&&!q.at(k).is_null()){
        const auto t=text(q,k);
        check(published(t)&&publication_key(t)<=captured,"候选 H 股或汇率时刻无效或晚于采集");
    }
    check(!q.contains("h_session_closed")||q.at("h_session_closed").is_boolean(),"港股交易状态无效");
    check(!q.value("adjusted",false),"不能用复权价格对照收盘价");
}
}
void check_distribution(const json& r){
    check(label(text(r,"id"),160)&&r.at("year").is_number_integer()&&r.at("year")>=1900&&r.at("year")<=9999,
          "分红事件编号或财年无效");
    if(r.value("cancelled",false))return;
    if(r.contains("record"))check(valid_date(text(r,"record"))&&r.at("record")<=r.at("ex"),"登记日无效");
    if(!text(r,"paid").empty())check(valid_date(text(r,"paid"))&&r.at("paid")>=r.at("ex"),"发放日无效");
    for(auto k:{"record_a","buyback_a","base_a"})numeric(r,k,string(k)!="buyback_a",true);
    if(number(r,"record_a"))for(auto k:{"buyback_a","base_a"})
        check(!number(r,k)||r.at(k)<=r.at("record_a"),"参与分配或回购股数超过登记股数");
    for(auto k:{"per_ten","cash_a","cash_h_cny","dps_a"}){
        numeric(r,k);
        check(!number(r,k)||r.at(k)>=0,"派息数值不能为负");
    }
    if(number(r,"record_a")&&number(r,"buyback_a")&&number(r,"base_a"))
        check(r.at("record_a").get<double>()-r.at("buyback_a").get<double>()==r.at("base_a").get<double>(),
              "参与分配股数与登记股数扣减不符");
    if(number(r,"per_ten")&&number(r,"dps_a"))
        check(std::abs(r.at("per_ten").get<double>()/10-r.at("dps_a").get<double>())<1e-9,"每股派息金额矛盾");
    if(number(r,"base_a")&&number(r,"cash_a")&&(number(r,"per_ten")||number(r,"dps_a"))){
        auto per=number(r,"per_ten")?r.at("per_ten").get<double>()/10:r.at("dps_a").get<double>();
        check(std::round(per*r.at("base_a").get<double>()*100)==std::round(r.at("cash_a").get<double>()*100),
              "派现总额与分配股数复算不符");
    }
}
void check_capital(const json& r){
    for(auto k:{"total","a","h","other"})numeric(r,k,string(k)=="total",true);
    if(!number(r,"total"))return;
    int parts=0;
    int64_t sum=0;
    for(auto k:{"a","h","other"})if(number(r,k)){sum+=r.at(k).get<int64_t>();++parts;}
    check(parts==3?sum==r.at("total"):sum<=r.at("total"),"候选股本分项与总数不符");
}
namespace {
string validate_row(const string& table,const json& r,const json& originals,const string& captured){
    static const std::map<string,std::set<string>> fields={
        {"quotes",{"date","close","status","h_price","h_time","fx","fx_time","h_session_closed","adjusted"}},
        {"roster",{"date","member"}},{"filings",{"period","profit","equity"}},
        {"shares",{"date","total","a","h","other"}},
        {"dividends",{"id","year","ex","paid","record","record_a","buyback_a","base_a","per_ten","dps_a","cash_a","cash_h_cny"}},
        {"dividend_reviews",{"since","until","ids","zero"}},
        {"operations",{"period","field","value","unit","scope"}}
    };
    columns(r,fields.at(table),true);
    const auto path=text(r,"raw_path");
    check(label(text(r,"source"))&&label(text(r,"locator"))&&originals.contains(path)&&
          (!r.contains("raw_sha256")||r.at("raw_sha256")==originals.at(path)),"候选字段缺少来源、定位或可匹配的原件索引");
    for(auto k:{"cancelled","verified"})check(!r.contains(k)||r.at(k).is_boolean(),"候选核验或撤销标记无效");
    if(r.value("verified",false)||table=="dividend_reviews")
        check(r.contains("raw_sha256"),"候选核验记录缺少对应原件校验值");
    auto day=text(r,table=="dividend_reviews"?"since":table=="dividends"?"ex":
                    (table=="operations"||table=="filings")?"period":"date");
    check(valid_date(day),"候选业务日期无效");
    if(table=="quotes"||table=="roster"){
        check(!r.contains("pub")&&!r.value("cancelled",false),"行情和名录不接受公告修订标记");
        check(day+(table=="quotes"?" 15:00:00":"")<=captured,"候选行情或名录晚于采集");
        if(table=="quotes")quote(r,captured);
        else check(r.at("member").is_boolean(),"在市标记无效");
        return day;
    }
    const auto pub=text(r,"pub");
    check(published(pub)&&publication_key(pub)<=captured,"候选披露时间无效或晚于采集");
    string identity=day;
    if(table=="filings"){
        check(quarter(day)&&pub>=day,"候选财报期间无效");
        numeric(r,"profit");numeric(r,"equity");
    }else if(table=="shares"){
        check_capital(r);
    }else if(table=="dividends"){
        check_distribution(r);
        identity=text(r,"id");
    }else if(table=="dividend_reviews"){
        const auto until=text(r,"until");
        const auto& ids=r.at("ids");
        check(valid_date(until)&&until>=day&&ids.is_array()&&r.at("zero").is_boolean()&&
              ids.empty()==r.at("zero")&&(!ids.empty()||pub>=until)&&
              ids.get<std::set<string>>().size()==ids.size(),"分红复核区间或事件清单无效");
        for(const auto& id:ids)check(id.is_string()&&label(id.get<string>(),160),"复核事件编号无效");
        identity+=until;
    }else{
        const auto field=text(r,"field");
        check(operating_fields.contains(field)&&label(text(r,"scope"),100)&&label(text(r,"unit"),100)&&pub>=day,
              "经营指标名称、范围、单位或披露期间无效");
        if(!r.value("cancelled",false)){
            if(field=="dividend_policy")check(label(text(r,"value")),"分红政策需提供原文摘要");
            else{
                if(field=="weighted_shares")check(r.at("unit")=="shares","加权平均普通股股数须以股为单位");
                numeric(r,"value",field=="weighted_shares");
                check(number(r,"value"),"经营指标缺数值");
            }
        }
        identity+=field+"\n"+text(r,"scope");
    }
    return identity+"\n"+publication_key(pub);
}
}

Index validate_input(const json& input,json& result){
    auto& terms=result["terms"]=json::object();
    const json blank=json::object();
    const auto& supplied=input.is_null()?blank:input.at("terms");
    columns(supplied,{"personal","cloud","retention","export","multi_user","reference",
                      "annual_cny","delay_minutes","requests_per_minute","saved_minutes"});
    for(auto k:{"personal","cloud","retention","export","multi_user"}){
        terms[k]=supplied.contains(k)?supplied.at(k):json(nullptr);
        check(terms[k].is_null()||terms[k].is_boolean(),"授权应为是、否或未知");
    }
    for(auto k:{"annual_cny","delay_minutes","requests_per_minute","saved_minutes"}){
        terms[k]=supplied.contains(k)?supplied.at(k):json(nullptr);
        check(terms[k].is_null()||(terms[k].is_number()&&terms[k]>=0),"年费、时延、限额和节省时间须为非负数或未知");
    }
    terms["reference"]=text(supplied,"reference");
    Index out;
    if(input.is_null())return out;
    columns(input,{"schema","provider","terms","units","originals","securities","captured_at"});
    check(label(text(supplied,"reference"),2048),"请注明授权依据或条款出处");
    check(terms["personal"]==true&&terms["retention"]==true,"未确认个人使用及留存授权");
    check(!cloud_trial()||terms["cloud"]==true,"未确认云端使用授权");
    check(input.at("schema")==1&&label(text(input,"provider"),128)&&published(text(input,"captured_at"))&&
          text(input,"captured_at").size()==19,"试用格式、来源名或采集时间无效");
    const auto& u=input.at("units");
    const auto captured=publication_key(text(input,"captured_at"));
    columns(u,{"price","amount","shares","h_price","fx"});
    check(u.at("price")=="CNY/share"&&u.at("amount")=="CNY"&&u.at("shares")=="shares"&&
          u.at("h_price")=="HKD/share"&&u.at("fx")=="CNY/HKD","候选单位或币种错误，请先用采集适配器转换");
    const auto& files=input.at("originals");
    check(files.is_object()&&!files.empty(),"缺少原件索引");
    for(const auto& [path,value]:files.items()){
        const auto hash=value.get<string>();
        check(label(path)&&path.front()!='/'&&path.find("..")==string::npos&&path.find_first_of(":\\")==string::npos&&
              hash.size()==64&&hash.find_first_not_of("0123456789abcdef")==string::npos,"候选原件路径或校验值无效");
    }
    const auto& securities=input.at("securities");
    check(securities.is_array()&&!securities.empty(),"候选证券为空");
    for(const auto& c:securities){
        columns(c,{"code","listed","delisted","quotes","roster","filings","shares","dividends","dividend_reviews","operations"});
        const auto code=text(c,"code"),listed=text(c,"listed"),end=text(c,"delisted");
        check(code.size()==6&&code.front()=='6'&&code.find_first_not_of("0123456789")==string::npos&&
              valid_date(listed)&&(end.empty()||(valid_date(end)&&end>listed))&&out.emplace(code,&c).second,
              "候选证券身份无效或重复");
        for(const string table:{"quotes","roster","filings","shares","dividends","dividend_reviews","operations"}){
            if(!c.contains(table))continue;
            check(c.at(table).is_array(),"候选记录需为数组");
            std::set<string> keys;
            for(const auto& r:c.at(table))
                check(keys.insert(validate_row(table,r,files,captured)).second,"候选记录的业务键与披露版本重复");
        }
    }
    result["provider"]=input.at("provider");
    result["captured_at"]=input.at("captured_at");
    result["candidate_sha256"]=sha256(input.dump());
    result["originals"]=files;
    return out;
}
}
}
