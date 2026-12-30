#include "app/app.hpp"
#include "market/quotes.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <set>
#include <stdexcept>

namespace cs {
namespace {
using std::string;
void require(bool ok,const char* why){if(!ok)throw std::invalid_argument(why);}
fs::path folder(const Store& store,const string& id){
    require(id.size()==16&&id.find_first_not_of("0123456789abcdef")==string::npos,"历史任务编号无效");
    return store.dir/"batches"/id;
}
void persist(const Store& store,const json& job){
    atomic_write(store.dir/"history-job.json",job.dump());
}
void progress(const fs::path& dir,json& job){
    try{
        const auto file=dir/"history-status.json";
        if(!fs::exists(file))return;
        const auto status=json::parse(read_file(file));
        for(auto key:{"done","failed","progress"})job[key]=status.at(key);
    }catch(const std::exception&){ /* An advisory progress file cannot authorize publication. */ }
}

// A job may have downloaded against an older version. Its offline merge
// must preserve the identities, sessions and closes in the locked daily
// release, even when the count of securities and the latest day agree.
void verify_merge(const Market& base,const Market& next){
    const auto& before=base.data;
    const auto& after=next.data;
    require(next.dates.back()==base.dates.back()&&after.value("universe","")=="sse_a"&&
            after.at("securities").size()==before.at("securities").size(),
            "历史任务不可替换当前证券范围或收盘日");
    if(before.contains("rosters")){
        for(const auto& [day,roster]:before.at("rosters").items())
            require(after.contains("rosters")&&after.at("rosters").contains(day)&&
                    after.at("rosters").at(day)==roster,"历史任务不可改写已核实的在市名录");
    }
    if(before.contains("calendar")){
        const auto& old=before.at("calendar").at("dates");
        const auto& days=after.at("calendar").at("dates");
        require(std::includes(days.begin(),days.end(),old.begin(),old.end()),"历史任务不可删除已核实的交易日");
    }
    for(const auto& old:before.at("securities")){
        const auto* found=next.find_security(old.at("code").get_ref<const string&>());
        require(found,"历史任务不可移除原有证券");
        const auto& company=*found;
        for(auto key:{"listed","delisted","absence_observed"})
            require(old.value(key,json(nullptr))==company.value(key,json(nullptr)),"历史任务不可改写原有上市区间");
        const auto& quotes=company.at("quotes");
        auto it=quotes.begin();
        for(const auto& q:old.at("quotes")){
            while(it!=quotes.end()&&it->at("date")<q.at("date"))++it;
            require(it!=quotes.end()&&it->at("date")==q.at("date"),"历史任务不可删除原有行情");
            // 只允许补齐历史缺口，最新收盘和已确认的停牌、无成交记录均不可覆盖。
            if(q.at("date")==base.dates.back()||quote_status(&q)!=QuoteStatus::missing)
                require(*it==q,"历史任务不可改写已发布的行情或停牌记录");
            ++it;
        }
    }
}

json prepare(const Market& m,const json& body,const string& id,const fs::path& dir){
    require(m.data.value("universe","")=="sse_a","历史补采需要已发布的沪市全市场批次");
    require(body.at("release_id")==m.version,"行情版本已更新，请重新核对区间");
    const auto start=body.at("start").get<string>(),end=body.at("end").get<string>();
    require(valid_date(start)&&valid_date(end)&&start>="1990-01-01"&&start<=end&&end<=m.dates.back(),
            "请选择不晚于已发布收盘日的有效区间");
    const auto& codes=body.at("codes");
    require(codes.is_array()&&codes.size()<=m.data.at("securities").size(),"补采证券范围无效");
    std::set<string> requested;
    for(const auto& code:codes)
        require(code.is_string()&&requested.insert(code.get<string>()).second,"补采代码无效或重复");
    json tasks=json::object();
    for(const auto& c:m.data.at("securities")){
        const auto& code=c.at("code").get_ref<const string&>();
        if(!codes.empty()&&!requested.erase(code))continue;
        if(c.at("listed")>end||(c.contains("delisted")&&c.at("delisted").is_string()&&c.at("delisted")<=start)||
           (c.contains("absence_observed")&&c.at("absence_observed").is_string()&&c.at("absence_observed")<=start)){
            require(codes.empty(),"所选证券不在补采日期区间内");
            continue;
        }
        tasks[code]=c.at("listed");
    }
    require(requested.empty()&&!tasks.empty(),"所选区间内没有对应证券");
    fs::create_directories(dir);
    const auto total=tasks.size();
    json request={{"as_of",m.dates.back()},{"start",start},{"end",end},{"release_id",m.version}};
    request["tasks"]=std::move(tasks);
    atomic_write(dir/"request.json",request.dump());
    return {{"id",id},{"status","running"},{"codes",codes},{"start",start},{"end",end},
            {"release_id",m.version},{"done",0},{"failed",0},{"total",total},{"message","正在下载历史资料"}};
}
}

void App::recover_history(){
    const auto path=store.dir/"history-job.json";
    if(!fs::exists(path))return;
    try{
        history_job=json::parse(read_file(path));
        if(history_job.at("status")!="running")return;
        const auto dir=folder(store,history_job.at("id"));
        progress(dir,history_job);
        if(dir.string()==source){
            history_job["status"]=history_job.value("failed",0)?"partial":"success";
            history_job["release_id"]=current->version;
            history_job["message"]="已恢复上次发布的历史任务";
        }else{
            history_job["status"]="paused";
            history_job["message"]="服务中断，继续补采可复用已校验原件";
        }
        persist(store,history_job);
    }catch(const std::exception&){
        history_job={{"status","failed"},{"message","历史任务记录异常，请重新核对后启动"}};
    }
}

void App::request_history_pause(){
    // Only existence is observed. Directory creation is atomic and cannot
    // leave a temporary file handle inherited by a starting collector on Windows.
    fs::create_directory(folder(store,history_job.at("id"))/"pause");
}

json App::history_jobs(const json& change){
    std::lock_guard guard(history_mutex);
    if(change.is_null()){
        auto result=history_job;
        if(result.at("status")=="running")progress(folder(store,result.at("id")),result);
        return result;
    }
    const auto action=change.at("action").get<string>();
    json next;
    if(action=="start"){
        require(history_job.at("status")!="running"&&history_job.at("status")!="paused","已有未完成的历史任务");
        const auto id=random_token().substr(0,16);
        next=prepare(*market(),change,id,folder(store,id));
    }else{
        require((action=="pause"||action=="resume")&&history_job.contains("id")&&
                change.at("id")==history_job.at("id"),"历史操作或任务编号无效");
        const auto dir=folder(store,history_job.at("id"));
        if(action=="pause"){
            require(history_job.at("status")=="running"&&!history_job.value("publishing",false),"当前阶段无法暂停");
            request_history_pause();
            history_job["message"]="正在等待在途请求完成后暂停";
            return history_job;
        }
        require(history_job.at("status")=="paused"&&fs::is_regular_file(dir/"request.json"),"没有可恢复的历史任务");
        fs::remove(dir/"pause"); // Also accepts the old file marker.
        next=history_job;
        next["status"]="running";
        next["message"]="继续补采，正在校验已有原件";
        next.erase("publishing");
    }
    const auto id=next.at("id").get<string>();
    persist(store,next);
    history_job=std::move(next);
    try{history_worker=std::jthread([this,id]{backfill(id);});}
    catch(...){
        history_job["status"]="failed";
        history_job["message"]="无法启动补采进程";
        persist(store,history_job);
        throw;
    }
    return history_job;
}

void App::backfill(string id){
    const auto dir=folder(store,id);
    string status="failed",message="历史补采失败，未替换已发布数据，请检查采集日志",release;
    try{
        if(!run_collector("collector.history",{"--output",dir.string()}))
            throw std::runtime_error("历史下载进程终止");
        // Daily refreshes take precedence while network requests are in flight.
        // Re-read the active snapshot only after all downloads have finished.
        std::unique_lock publish(publication_mutex,std::defer_lock);
        while(!fs::exists(dir/"pause")&&!publish.try_lock())
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        {
            std::lock_guard guard(history_mutex);
            if(!publish.owns_lock()||fs::exists(dir/"pause")){
                status="paused";
                message="已暂停，继续时复用已下载原件";
            }else{
                history_job["publishing"]=true;
                history_job["message"]="正在合并到最新批次并校验";
            }
        }
        if(status!="paused"){
            auto base=market();
            const auto input=dir/"base.json";
            atomic_write(input,base->data.dump());
            std::vector<string> args{"--output",dir.string(),"--merge"};
            if(base->data.contains("evidence_files"))args.insert(args.end(),{"--previous",source});
            const bool merged=run_collector("collector.history",std::move(args));
            std::error_code ec;
            fs::remove(input,ec);
            if(!merged)throw std::runtime_error("历史合并未完成");
            const auto report=json::parse(read_file(dir/"history-status.json"));
            if(!report.value("usable",false)){
                message="未取得可用历史资料，已保留上次数据。"+report.value("progress","");
            }else{
                auto next=std::make_shared<Market>(import_batch(dir),now_cn(),"real");
                verify_merge(*base,*next);
                if(next->version!=base->version){
                    store.publish(*next,dir.string());
                    {
                        std::lock_guard guard(market_mutex);
                        release=next->version;
                        current=std::move(next);
                        source=dir.string();
                    }
                    if(!sync_watch())std::cerr<<"历史发布后的自选提醒将在读取时重试\n";
                    try{reconcile_gaps();}
                    catch(const std::exception&){std::cerr<<"历史缺口将在重启时重新核对\n";}
                }else release=base->version;
                status=report.at("failed")==0?"success":"partial";
                message=status=="success"?"历史资料已核验，请查看覆盖情况":"已合并可用资料，部分证券仍需核对";
            }
        }
    }catch(const std::exception& e){std::cerr<<"历史补采失败 "<<id<<": "<<e.what()<<"\n";}
    std::lock_guard guard(history_mutex);
    progress(dir,history_job);
    history_job.erase("publishing");
    history_job["status"]=status;
    history_job["message"]=message;
    if(!release.empty())history_job["release_id"]=release;
    try{persist(store,history_job);}catch(const std::exception& e){std::cerr<<"历史状态写入失败: "<<e.what()<<"\n";}
}
}
