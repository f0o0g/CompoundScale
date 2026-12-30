#include "app/app.hpp"
#include "market/saved.hpp"
#include "market/disclosures.hpp"
#include "market/source_trial.hpp"
#include "notes/service.hpp"
#include "valuation/forecast.hpp"
#include "valuation/models.hpp"
#include "valuation/plans.hpp"
#include "valuation/liquidity.hpp"
#include "research/service.hpp"
#include "research/fiscal.hpp"
#include "research/integrations.hpp"
#include "research/statistics.hpp"
#include "research/industry.hpp"
#include "research/review.hpp"
#include "research/evidence.hpp"
#include <httplib.h>
#include <algorithm>
#include <iostream>
#include <regex>
#include <chrono>
#include <unordered_map>

namespace cs {
using Request=httplib::Request;
using Response=httplib::Response;
using Clock=std::chrono::steady_clock;

static void respond(Response& res,const json& data,int status=200){
    res.status=status;
    res.set_header("Cache-Control","no-store");
    res.set_content(data.dump(),"application/json; charset=utf-8");
}
static void error(Response& res,int status,const std::string& why){respond(res,{{"error",why}},status);}
static std::string param(const Request &r,const char *k){return r.get_param_value(k);}
static std::string token(const Request& r){
    static const std::regex re(R"((^|;[ ]*)cs_token=([a-f0-9]{64})($|;))");
    auto cookie=r.get_header_value("Cookie");std::smatch m;
    return std::regex_search(cookie,m,re)?m[2].str():"";
}
class Sessions {
    std::mutex lock;
    struct Identity { std::string user; Clock::time_point expires; };
    std::unordered_map<std::string,Identity> tokens;
    std::vector<Clock::time_point> misses;
public:
    std::string principal(const Request& r){
        std::lock_guard guard(lock);
        auto it=tokens.find(token(r));
        return it!=tokens.end()&&Clock::now()<it->second.expires?it->second.user:"";
    }
    void session(App& app,const Request& r,Response& res){
        std::string cookie="; Path=/api; HttpOnly; SameSite=Strict";
        std::string user;
        if(env("CS_HTTPS")=="1")cookie+="; Secure";
        if(r.method=="POST"){
            auto input=json::parse(r.body);
            std::lock_guard guard(lock);
            auto now=Clock::now();
            std::erase_if(misses,[&](auto t){return now-t>std::chrono::minutes(1);});
            if(misses.size()>=10)return error(res,429,"登录尝试过于频繁，请稍后重试");
            if(input.value("username","")!="owner"||input.value("password","")!=app.password){
                misses.push_back(now);return error(res,401,"用户名或密码错误");
            }
            std::erase_if(tokens,[&](auto& item){return now>=item.second.expires;});
            tokens.erase(token(r));
            user="owner";
            auto t=random_token();tokens[t]={user,now+std::chrono::hours(8)};
            res.set_header("Set-Cookie","cs_token="+t+cookie+"; Max-Age=28800");
        }else if(r.method=="DELETE"){
            std::lock_guard guard(lock);
            tokens.erase(token(r));
            res.set_header("Set-Cookie","cs_token="+cookie+"; Max-Age=0");
            return respond(res,{{"ok",true}});
        }else if(r.method!="GET"||(user=principal(r)).empty())return error(res,401,"请先登录");
        respond(res,{{"username",user},{"can_manage_notes",can_manage_notes(user)},{"demo",false},{"mode","real"},
               {"recovery",app.recovery},{"deepseek_enabled",!credentials(app.store.dir/"private","deepseek").key.empty()}});
    }
};
static json payload(const Request& r,const std::string& path){
    if(path=="/documents"&&r.method=="POST"){
        if(!r.has_file("file"))throw std::invalid_argument("请上传文件");
        const auto& f=r.files.find("file")->second;
        return {{"filename",f.filename},{"content",f.content}};
    }
    if(r.body.empty())return json::object();
    if(r.body.size()>(path=="/source-trial"?11:1)*1024*1024)throw std::invalid_argument("请求过大");
    auto j=json::parse(r.body);
    if(!j.is_object())throw std::invalid_argument("预期 JSON 对象");
    return j;
}
static void route(App& app,Sessions& sessions,const Request& r,Response& res){
    const auto path=r.path.substr(7);
    const auto origin=r.get_header_value("Origin");
    const std::string trusted=env("CS_ORIGIN");
    if(r.method!="GET"&&!origin.empty()){
        if(trusted.empty() ? (origin!="http://"+r.get_header_value("Host")&&
              origin!="https://"+r.get_header_value("Host")) : origin!=trusted)
            return error(res,403,"请求来源不一致");
    }
    if(path=="/session")return sessions.session(app,r,res);
    const auto user=sessions.principal(r);
    if(user.empty())return error(res,401,"登录已失效");
    if(path=="/recovery"){
        if(user!="owner"||!app.recovery)return error(res,404,"当前实例没有隔离恢复报告");
        if(r.method!="GET")return error(res,405,"恢复报告仅供核对");
        // Only expose counters recorded during restoration, never credentials,
        // original paths or the contents of user documents.
        const auto report=json::parse(read_file(app.store.dir/".restore-offline.json"));
        json out={{"omitted",report.at("omitted").size()}};
        for(const auto key:{"created_utc","backup_utc","version","checked_files"})
            out[key]=report.at(key);
        for(const auto side:{"original","restored"}){
            const auto& summary=report.at(side);
            for(const auto key:{"release_id","releases","securities","documents","forecasts","valuations",
                                "valuation_plans","review_notes","screens","notes","watch","unread","transactions"})
                out[side][key]=summary.at(key);
            for(const auto key:{"decisions","tracked_valuations","pending_reviews"})
                out[side][key]=summary.value(key,0LL);
        }
        return respond(res,out);
    }
    if(app.recovery&&r.method!="GET"&&(path=="/refreshes"||path.starts_with("/jobs/")||
        path=="/history/jobs"||path=="/integrations"||path=="/budget"||path=="/budget/reconcile"))
        return error(res,403,"隔离恢复期间禁止采集、外部请求、接口配置和预算变更");
    if(path=="/source-trial"){
        if(user!="owner")return error(res,403,"仅本人可评估数据源");
        if(r.method=="GET"){
            auto m=app.market(param(r,"release_id"));
            return respond(res,{{"release_id",m->version},{"dates",m->dates},{"cloud",cloud_trial()}});
        }
        if(r.method!="POST")return error(res,405,"仅支持查询和评估");
        const auto input=payload(r,path);
        auto m=app.market(input.at("release_id").get<std::string>());
        return respond(res,source_trial(*m,input));
    }
    if(path=="/integrations"){
        if(user!="owner")return error(res,403,"仅本人可配置服务");
        if(r.method!="GET"&&r.method!="POST")return error(res,405,"不支持的接口配置操作");
        if(r.body.size()>2048)return error(res,422,"请求过大");
        std::lock_guard guard(app.research_mutex);
        return respond(res,integrations(app.store.dir/"private",r.method=="GET"?json::object():payload(r,path)));
    }
    const bool admin=path=="/admin/notes"||path.starts_with("/admin/notes/");
    if(admin||path=="/notes"||path.starts_with("/notes/")){
        if(admin&&!can_manage_notes(user))return error(res,403,"仅本人可管理笔记");
        const std::string root=admin?"/admin/notes":"/notes";
        auto id=path.size()>root.size()?path.substr(root.size()+1):"";
        auto body=admin&&r.method!="GET"?payload(r,path):json::object();
        std::lock_guard guard(app.notes_mutex);
        auto result=notes(app.store,user,admin,r.method,id,body);
        return respond(res,result.body,result.status);
    }
    if(path=="/refreshes"||path=="/jobs"||path.starts_with("/jobs/")){
        if(user!="owner")return error(res,403,"仅本人可管理行情更新");
        if(r.method=="POST"&&path=="/refreshes")return respond(res,app.refresh(),202);
        if(r.method=="GET"&&path=="/jobs/latest")return respond(res,app.latest());
        if(r.method=="GET"&&path=="/jobs"){
            auto number=[&](const char* key,int fallback,int max){
                auto value=param(r,key);
                if(value.empty())return fallback;
                if(value.size()>6||value.find_first_not_of("0123456789")!=std::string::npos)
                    throw std::invalid_argument("分页参数无效");
                auto n=std::stoi(value);
                if(n<1||n>max)throw std::invalid_argument("分页参数超出范围");
                return n;
            };
            return respond(res,app.jobs(number("page",1,999999),number("page_size",10,100)));
        }
        static const std::regex daily(R"(/jobs/([0-9a-f]{16})(/retry)?)");
        std::smatch match;
        if(std::regex_match(path,match,daily)){
            const auto id=match[1].str();
            auto record=app.find_job(id);
            if(record.is_null())return error(res,404,"任务不存在");
            if(!match[2].matched&&r.method=="GET")return respond(res,record);
            if(match[2].matched&&r.method=="POST")return respond(res,app.refresh(id),202);
        }
        return error(res,404,"未找到该行情任务或操作");
    }
    if(path=="/saved-screens"||path.starts_with("/saved-screens/")){
        if(user!="owner")return error(res,403,"仅本人可管理历史选股");
        if(path=="/saved-screens"&&r.method=="POST"){
            auto body=payload(r,path);
            auto market=app.market(body.at("release_id").get<std::string>());
            std::lock_guard guard(app.screens_mutex);
            return respond(res,save_selection(app.store,*market,body));
        }
        std::lock_guard guard(app.screens_mutex);
        if(path=="/saved-screens"){
            if(r.method=="GET")return respond(res,app.store.saved_screens());
        }else{
            auto id=path.substr(15);
            if(r.method=="GET"){
                auto record=app.store.saved_screen(id);
                if(record.is_null())return error(res,404,"找不到这份历史选股");
                return respond(res,record);
            }
            if(r.method=="DELETE"){
                if(!app.store.delete_screen(id))return error(res,404,"找不到这份历史选股");
                return respond(res,{{"ok",true}});
            }
        }
        return error(res,405,"不支持的历史选股操作");
    }
    if(path=="/history/coverage"||path=="/history/jobs"){
        if(user!="owner")return error(res,403,"仅本人可访问历史数据与补采");
        if(path=="/history/coverage"&&r.method=="GET")
            return respond(res,app.market(param(r,"release_id"))->coverage(param(r,"start"),param(r,"end")));
        if(path=="/history/jobs"){
            if(r.method=="GET")return respond(res,app.history_jobs());
            if(r.method=="POST")return respond(res,app.history_jobs(payload(r,path)),202);
        }
        return error(res,405,"不支持的历史数据操作");
    }
    if(path=="/tracking"||path=="/decisions"){
        if(user!="owner")return error(res,403,"仅本人可管理估值跟踪和私人决定");
        if(r.method!="GET"&&r.method!="POST")return error(res,405,"仅支持查询和提交");
        const bool save=r.method=="POST";
        if(save&&r.body.size()>65536)return error(res,422,"请缩短跟踪或决策记录");
        auto body=save?payload(r,path):json{{"code",param(r,"code")}};
        return respond(res,path=="/tracking"?app.tracking(body,save):app.decision_log(body,save));
    }
    if(path=="/portfolio/watch"||path=="/portfolio/ledger"){
        if(user!="owner")return error(res,403,"仅本人可访问自选和持仓");
        const auto section=path.substr(11);
        if(r.method=="GET")return respond(res,app.portfolio(section));
        if(r.method=="POST"){
            if(r.body.size()>16384)return error(res,422,"组合修改请求过大");
            return respond(res,app.portfolio(section,payload(r,path)));
        }
        return error(res,405,"请使用查询或提交修改");
    }
    if(path.starts_with("/fiscal/")){
        if(user!="owner")return error(res,403,"仅本人可使用单财年研究");
        const auto action=path.substr(8);
        if(r.method!="POST"&&!(r.method=="GET"&&(action=="versions"||action=="context")))
            return error(res,405,"不支持该研究操作");
        if(action=="price"&&r.body.size()>16384)return error(res,422,"估值参数过大，请将原文留在预测记录中");
        json body=r.method=="POST"?payload(r,path):json{{"code",param(r,"code")},{"date",param(r,"date")},
            {"release_id",param(r,"release_id")},{"period",param(r,"period")}};
        if(app.recovery&&body.value("mode","")=="live")return error(res,403,"隔离恢复期间禁止外部请求");
        if(action=="save"&&body.contains("tracking"))return respond(res,app.save_trial(body));
        if(r.method=="GET"&&action=="context")body["preferred_period"]=param(r,"preferred_period");
        auto market=app.market(action=="versions"||action=="review"||action=="price"?"":body.value("release_id",""));
        std::lock_guard guard(app.research_mutex);
        auto working=app.state;
        auto persist=[&]{app.store.save(working);app.state=working;};
        auto result=fiscal(*market,working,action,body,app.store.dir/"private",persist);
        if(working!=app.state)persist();
        return respond(res,result,result.contains("error")?422:200);
    }
    if(path.starts_with("/industry/")){
        if(user!="owner")return error(res,403,"仅本人可使用行业研究");
        if(r.method=="GET"&&path=="/industry/context")
            return respond(res,industry_context(*app.market(param(r,"release_id")),param(r,"code"),param(r,"date")));
        if(r.method=="POST"&&path=="/industry/evaluate")return respond(res,industry_evaluate(payload(r,path)));
        if(path=="/industry/versions"||path=="/industry/reviews"){
            std::lock_guard guard(app.research_mutex);
            if(path=="/industry/reviews"){
                if(r.method=="GET")return respond(res,industry_reviews(*app.market(),app.state,param(r,"code")));
                if(r.method=="POST"){
                    auto working=app.state;
                    auto result=industry_review_save(*app.market(),working,payload(r,path));
                    app.store.save(working);
                    app.state=std::move(working);
                    return respond(res,result);
                }
                return error(res,405,"复盘仅支持查询和保存");
            }
            if(r.method=="GET")return respond(res,industry_versions(*app.market(),app.state,param(r,"code")));
            if(r.method=="POST"){
                auto body=payload(r,path);
                auto working=app.state;
                auto record=industry_save(*app.market(body.at("release_id").get<std::string>()),working,body);
                app.store.save(working);
                app.state=std::move(working);
                return respond(res,record,201);
            }
        }
        return error(res,404,"没有该行业研究操作");
    }
    if(r.method=="POST"&&path=="/valuation/forecast")
        return respond(res,forecast(payload(r,path)));
    if(r.method=="POST"&&path=="/valuation/models")
        return respond(res,models(payload(r,path)));
    if(path=="/valuation/plans"){
        if(user!="owner")return error(res,403,"仅本人可访问估值记录");
        const auto code=param(r,"code");
        json record;
        if(r.method=="POST"){
            if(r.body.size()>16384)return error(res,422,"估值记录过大");
            auto body=payload(r,path);
            auto release=body.at("release_id").get<std::string>();
            record=valuation_plan(*app.market(release),code,body);
        }
        std::lock_guard guard(app.plans_mutex);
        auto list=app.store.plans(code);
        if(r.method=="POST"){
            list.insert(list.begin(),record);
        }else if(r.method=="DELETE"){
            const auto id=param(r,"id");
            auto it=std::find_if(list.begin(),list.end(),[&](const json& item){return item.at("id")==id;});
            if(it==list.end())return error(res,404,"估值记录不存在或已删除");
            list.erase(it);
        }else if(r.method!="GET")return error(res,405,"估值记录仅支持新增、查询和删除");
        if(r.method!="GET")app.store.save_plans(code,list);
        return respond(res,{{"plans",std::move(list)}},r.method=="POST"?201:200);
    }
    if(r.method=="POST"&&path=="/valuation/liquidity")
        return respond(res,liquidity(payload(r,path)));
    if(r.method=="GET"&&(path=="/screens"||path.starts_with("/securities/")||path.starts_with("/metrics/"))){
        auto market=app.market(param(r,"release_id"));
        auto day=param(r,"date"),view=param(r,"view"),basis=param(r,"basis"),universe=param(r,"universe");
        if((view!=""&&view!="a"&&view!="whole")||(basis!=""&&basis!="rolling"&&basis!="annual")
          ||(universe!=""&&universe!="all"&&universe!="index"))
            return error(res,422,"未知的视角、口径或范围");
        if(path=="/screens")return respond(res,market->screens(day,basis=="annual",view=="whole",universe=="index"));
        std::smatch m;
        static const std::regex security(R"(/securities/([0-9]{6})/history)"),metric(R"(/metrics/([^/]+)/evidence)");
        if(std::regex_match(path,m,security))return respond(res,market->history(m[1],day,view=="whole"));
        static const std::regex audit(R"(/securities/([0-9]{6})/disclosures)");
        if(std::regex_match(path,m,audit))return respond(res,disclosures(*market,m[1].str(),day));
        if(std::regex_match(path,m,metric))return respond(res,market->evidence(m[1]));
    }
    if(path.starts_with("/documents")||path.starts_with("/skills")||path.starts_with("/research")||path.starts_with("/budget")){
        if(user!="owner")return error(res,403,"仅本人可使用研究资料");
        if(r.method=="GET"&&path=="/research/evidence")
            return respond(res,research_evidence(*app.market(param(r,"release_id")),param(r,"code"),param(r,"date")));
        auto body=payload(r,path);
        if(app.recovery&&(body.value("mode","")=="live"||
           (path=="/research/statistics"&&body.value("source","")=="tushare")))
            return error(res,403,"隔离恢复期间禁止外部请求");
        json evidence=nullptr;
        if(path=="/research/statistics"){
            if(r.method=="GET"){
                auto code=param(r,"code");
                auto batch=app.market(param(r,"release_id"));
                body={{"code",code}};
                evidence={{"release_id",batch->version},{"dates",batch->member_dates(code)}};
            }
            if(r.method=="POST"&&body.value("action","")=="extract")
                evidence=stats_context(*app.market(body.value("release_id","")),body.at("code"),body.at("date"));
        }
        if(path=="/research"&&r.method=="POST"&&body.value("kind","")=="lens"){
            auto batch=app.market(body.at("release_id").get<std::string>());
            evidence=research_evidence(*batch,body.at("code"),body.at("cutoff"));
        }
        if(path=="/research"&&r.method=="POST"&&body.contains("industry_mode")){
            if(user!="owner")return error(res,403,"仅本人可使用行业研究");
            // Reject unusable cutoffs before any material is selected or sent.
            auto batch=app.market(body.value("release_id",""));
            industry_context(*batch,body.at("code"),body.at("cutoff"));
            body["release_id"]=batch->version;
        }
        std::lock_guard guard(app.research_mutex);
        auto working=app.state;
        auto persist=[&]{app.store.save(working);app.state=working;};
        auto out=research(working,r.method,path,body,app.store.dir/"private",persist,evidence);
        if(working!=app.state)persist();
        return respond(res,out,out.contains("error")?422:200);
    }
    error(res,404,"接口不存在");
}
int serve(App& app,int port){
    httplib::Server server;
    Sessions sessions;
    server.set_payload_max_length(12*1024*1024);
    server.set_read_timeout(30,0);
    server.set_write_timeout(30,0);
    server.set_default_headers({{"X-Content-Type-Options","nosniff"},{"X-Frame-Options","DENY"},
        {"Referrer-Policy","no-referrer"},{"Content-Security-Policy","default-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; style-src 'self' 'unsafe-inline'; img-src 'self' data:"}});
    auto handler=[&](const Request& req,Response& res){
        try{route(app,sessions,req,res);}
        catch(const json::exception&){error(res,422,"请求格式错误或字段缺失");}
        catch(const std::invalid_argument& e){error(res,422,e.what());}
        catch(const std::exception& e){std::cerr<<e.what()<<"\n";error(res,500,"服务执行失败，请检查运行日志");}
    };
    for(auto path:{R"(/api/v1/.*)"}){
        server.Get(path,handler);server.Post(path,handler);server.Put(path,handler);server.Delete(path,handler);
    }
    if(!server.set_mount_point("/","web/dist"))std::cerr<<"Web UI not built, API only\n";
    if(!server.listen("127.0.0.1",port)){std::cerr<<"监听端口失败\n";return 1;}
    return 0;
}
}
