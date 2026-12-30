#include "integrations.hpp"
#include "market.hpp"
#include "process.hpp"
#include <algorithm>
#include <stdexcept>

namespace cs {
namespace {
using std::string;
void require(bool condition,const char* message){
    if(!condition)throw std::invalid_argument(message);
}
json settings(const fs::path& dir){
    auto path=dir/"integrations.json";
    if(!fs::exists(path))return json::object();
    auto config=json::parse(read_file(path),nullptr,false);
    require(config.is_object(),"接口配置损坏，请恢复私有目录备份");
    return config;
}
bool valid(const string& key){
    return key.size()>=8&&key.size()<=200&&key.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~+/=")==string::npos;
}
Credentials resolve(const json& config,const string& provider){
    require(provider=="deepseek"||provider=="tushare","未知服务");
    const auto item=config.value(provider,json::object());
    const auto secret=env(provider=="deepseek"?"CS_DEEPSEEK_KEY":"CS_TUSHARE_TOKEN");
    static const string boot=random_token();
    auto key=secret.empty()?item.value("key",""):secret;
    string source=!secret.empty()?"environment":key.empty()?"none":"file";
    if(!valid(key))key.clear();
    return {key,source,secret.empty()?item.value("revision",""):boot,!key.empty()&&item.value("enabled",false)};
}
json status(const json& config){
    json out;
    for(string provider:{"deepseek","tushare"}){
        const auto c=resolve(config,provider);
        out[provider]={{"configured",!c.key.empty()},{"source",c.source}};
        if(provider=="deepseek")out[provider]["model"]="deepseek-flash";
        else out[provider]["enabled"]=c.enabled;
    }
    return out;
}
string compact(string date){
    std::erase(date,'-');
    return date;
}
string iso(const string& raw){
    if(raw.size()!=8)return {};
    const string d=raw.substr(0,4)+"-"+raw.substr(4,2)+"-"+raw.substr(6);
    return valid_date(d)?d:"";
}
json fetch(const fs::path& dir,const string& api,const string& key,json body,const ProviderCall& call){
    if(call)return call(api,body);
    std::vector<string> args={"-q","--silent","--fail","--proto","=https","--connect-timeout","6","--max-time","14"};
    string input;
    if(api=="models"){
        args.insert(args.end(),{"--header","@-","https://api.deepseek.com/models"});
        input="Authorization: Bearer "+key+"\n";
    }else{
        args.insert(args.end(),{"--header","Content-Type: application/json","--data-binary","@-","https://api.tushare.pro"});
        body["token"]=key;
        input=body.dump();
    }
    return json::parse(research_impl::tool(dir,"curl",args,1024*1024,input),nullptr,false);
}
json rows(const fs::path& dir,const string& key,const string& api,json params,const string& fields,const ProviderCall& call){
    const auto r=fetch(dir,api,key,{{"api_name",api},{"params",params},{"fields",fields}},call);
    require(r.is_object()&&r.value("code",-1)==0,"服务拒绝请求，请检查 Token、接口积分权限和频次");
    const auto& columns=r.at("data").at("fields");
    const auto& values=r.at("data").at("items");
    require(columns.is_array()&&values.is_array()&&columns.size()<=20&&values.size()<=200,"数据结构异常");
    json out=json::array();
    for(const auto& row:values){
        require(row.is_array()&&row.size()==columns.size(),"接口列数不一致");
        json entry=json::object();
        for(size_t i=0;i<columns.size();++i)entry[columns.at(i).get<string>()]=row.at(i);
        if(entry.at("ts_code")==params.at("ts_code"))out.push_back(std::move(entry));
    }
    return out;
}
}
Credentials credentials(const fs::path& dir,const string& provider){
    // Restored files can contain working provider credentials. Ignore both
    // environment and file secrets in an isolated recovery instance.
    if(fs::exists(dir.parent_path()/".restore-offline.json"))return {"","none","",false};
    return resolve(settings(dir),provider);
}
json integrations(const fs::path& dir,const json& body,const ProviderCall& call){
    if(fs::exists(dir.parent_path()/".restore-offline.json")){
        require(body.empty(),"隔离恢复期间禁止外部接口操作");
        return {{"deepseek",{{"configured",false},{"source","none"},{"model","deepseek-flash"}}},
                {"tushare",{{"configured",false},{"source","none"},{"enabled",false}}}};
    }
    auto config=settings(dir);
    if(body.empty())return status(config);
    string provider=body.at("provider"),action=body.at("action");
    auto current=resolve(config,provider);
    if(action=="save"||action=="clear"){
        bool remove=action=="clear";
        const string key=body.value("key","");
        const bool locked=current.source=="environment";
        require(!locked||(!remove&&key.empty()&&provider=="tushare"),"环境变量管理的密钥只能在服务器上修改");
        if(remove)config.erase(provider);
        else{
            require(!key.empty()?valid(key):!current.key.empty(),"请输入有效密钥，不能包含空格或换行");
            if(!key.empty())config[provider]={{"key",key},{"revision",random_token()}};
            if(provider=="tushare")config[provider]["enabled"]=body.value("enabled",key.empty()&&current.enabled);
        }
        fs::create_directories(dir);
#ifndef _WIN32
        fs::permissions(dir,fs::perms::owner_all,fs::perm_options::replace);
#endif
        atomic_write(dir/"integrations.json",config.dump());
        return status(config);
    }
    require(action=="test","请选择保存、清除或测试");
    require(!current.key.empty(),"请先保存有效密钥");
    auto out=status(config);
    bool ok=false;
    string message;
    try{
        if(provider=="deepseek"){
            const auto r=fetch(dir,"models",current.key,{},call);
            const auto& data=r.at("data");
            ok=data.is_array()&&std::any_of(data.begin(),data.end(),[](const json& m){return m.at("id")=="deepseek-flash";});
            message=ok?"可访问 deepseek-flash，未发送任何研究内容":"已连接，但未找到 deepseek-flash";
        }else{
            int hits=0;
            for(string name:{"daily","income"})try{
                const auto data=rows(dir,current.key,name,{{"ts_code","600900.SH"},{"limit",1}},
                    name=="daily"?"ts_code,trade_date,close":"ts_code,end_date,n_income_attr_p",call);
                if(!data.empty()&&data[0].at(name=="daily"?"close":"n_income_attr_p").is_number())hits|=name=="daily"?1:2;
            }catch(const std::exception&){}
            ok=hits==3;
            message=ok?"日线和利润表均可读取":hits==1?"日线可用，利润表未通过，请核对财务接口权限":
                hits==2?"利润表可用，日线未通过":"未取得日线或利润表，请检查网络、Token 和接口权限";
        }
    }catch(const std::exception&){message="连接失败，请检查网络、密钥和服务器上的 curl";}
    out["test"]={{"ok",ok},{"message",message}};
    return out;
}

json tushare_lookup(const fs::path& dir,const string& code,const string& day,const string& period,const ProviderCall& call){
    const auto c=credentials(dir,"tushare");
    require(c.enabled,"请在设置中配置并启用 Tushare Pro");
    require(code.size()==6&&code.front()=='6'&&code.find_first_not_of("0123456789")==string::npos&&
            valid_date(day)&&valid_date(period)&&period<day,"代码、收盘日或报告期无效");
    json result={{"items",json::array()},{"warnings",json::array()}};
    const string symbol=code+".SH";
    const std::map<string,std::map<string,string>> columns={
        {"daily",{{"close","price"}}},
        {"income",{{"revenue","revenue"},{"n_income","total"},{"n_income_attr_p","parent"}}},
        {"balancesheet",{{"total_assets","assets"},{"total_liab","liabilities"},{"total_hldr_eqy_exc_min_int","equity"}}},
        {"cashflow",{{"n_cashflow_act","cashflow"}}}
    };
    for(const auto& [api,fields]:columns){
        bool quote=api=="daily";
        try{
            json params={{"ts_code",symbol}};
            if(quote)params["trade_date"]=compact(day);
            else params.update({{"period",compact(period)},{"report_type","1"}});
            string cols=quote?"ts_code,trade_date":"ts_code,end_date,report_type,ann_date,f_ann_date";
            for(const auto& [name,_]:fields)cols+=","+name;
            auto data=rows(dir,c.key,api,params,cols,call);
            string latest;
            json match;
            for(const auto& row:data){
                if(quote){
                    if(row.at("trade_date")==compact(day)){latest=day;match=row;break;}
                }else{
                    if(row.at("end_date")!=compact(period)||(row.at("report_type")!="1"&&row.at("report_type")!=1))continue;
                    string pub;
                    for(auto k:{"ann_date","f_ann_date"})if(row.contains(k)&&row.at(k).is_string())
                        pub=std::max(pub,iso(row.at(k)));
                    if(pub>period&&pub<day&&pub>latest){latest=pub;match=row;}
                }
            }
            bool found=false;
            for(const auto& [name,field]:fields)if(match.contains(name)&&match.at(name).is_number()){
                double raw=match.at(name);
                if(quote&&raw<=0)continue;
                result["items"].push_back({{"field",field},{"value",raw/(quote?1:1e8)},{"location",api+" · "+latest},
                    {"excerpt",symbol+" · "+name+" = "+match.at(name).dump()+" 元"}});
                found=true;
            }
            if(!found)result["warnings"].push_back(api+" 未找到收盘前可用的对应数据");
        }catch(const std::exception&){
            result["warnings"].push_back(api+" 查询失败，请检查网络、接口权限和频次");
        }
    }
    return result;
}
}
