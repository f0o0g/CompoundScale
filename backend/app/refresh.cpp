#include "app/app.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

namespace cs {
namespace {
using std::string;
using namespace std::chrono;

sys_seconds local_stamp(const string& date){
    const auto day=sys_days{year{std::stoi(date.substr(0,4))}/std::stoi(date.substr(5,2))/std::stoi(date.substr(8,2))};
    return day+hours{std::stoi(date.substr(11,2))}+minutes{std::stoi(date.substr(14,2))}+
        seconds{std::stoi(date.substr(17,2))};
}
string plus_seconds(const string& date,int seconds_to_add){
    const auto stamp=local_stamp(date)+seconds{seconds_to_add};
    const auto whole=floor<days>(stamp);
    const auto d=year_month_day{whole};
    const auto t=hh_mm_ss{stamp-whole};
    char out[36];
    std::snprintf(out,sizeof out,"%04d-%02u-%02u %02d:%02d:%02d",int(d.year()),unsigned(d.month()),unsigned(d.day()),
        int(t.hours().count()),int(t.minutes().count()),int(t.seconds().count()));
    return out;
}
void require(bool test,const char* message){
    if(!test)throw std::invalid_argument(message);
}
fs::path directory(const Store& store,const string& id){
    require(id.size()==16&&id.find_first_not_of("0123456789abcdef")==string::npos,"任务编号无效");
    return store.dir/"batches"/id;
}
json read_progress(const fs::path& file){
    try{
        if(fs::is_regular_file(file)&&fs::file_size(file)<=256*1024){
            auto value=json::parse(read_file(file));
            if(value.is_object())return value;
        }
    }catch(const std::exception&){}
    return json::object();
}
void progress(const Store& store,json& job){
    if(job.at("status")!="running")return;
    auto state=read_progress(directory(store,job.at("id"))/"status.json");
    if(state.contains("progress")&&state.at("progress").is_string())job["progress"]=state.at("progress");
    if(state.contains("sources")&&state.at("sources").is_array())job["sources"]=state.at("sources");
}

json quote_counts(const Market& m){
    const auto& day=m.dates.back();
    int priced=0,suspended=0,untraded=0,missing=0;
    for(const auto& stock:m.data.at("securities")){
        if(!m.member(stock,day))continue;
        const auto& q=stock.at("quotes");
        if(q.empty()||q.back().at("date")!=day){++missing;continue;}
        const auto& last=q.back();
        if(priced_quote(last))++priced;
        else if(last.value("status","")=="suspended")++suspended;
        else if(last.value("status","")=="untraded")++untraded;
        else ++missing;
    }
    return {{"priced",priced},{"suspended",suspended},{"untraded",untraded},{"missing",missing}};
}
void validate_daily(const Market& base,const Market& next){
    const auto& old=base.data;
    const auto& data=next.data;
    require((scope()!="sse_a"&&old.value("universe","")!="sse_a")||data.value("universe","")=="sse_a",
        "缺少完整沪市 A 股清单");
    require(next.dates.back()>=base.dates.back()&&data.at("securities").size()>=old.at("securities").size(),
        "行情日期倒退或范围缩小");
    if(old.contains("rosters")){
        for(const auto& [date,roster]:old.at("rosters").items())
            require(data.contains("rosters")&&data.at("rosters").contains(date)&&data.at("rosters").at(date)==roster,
                "日常刷新丢失或改变了已核实的在市名单");
    }
    if(old.contains("calendar")){
        const auto& earlier=old.at("calendar").at("dates");
        const auto& dates=data.at("calendar").at("dates");
        require(std::includes(dates.begin(),dates.end(),earlier.begin(),earlier.end()),"日常刷新丢失已核实的交易日");
    }
    if(old.value("universe","")=="sse_a"){
        std::map<string,const json*> by_code;
        for(const auto& stock:data.at("securities"))by_code[stock.at("code").get<string>()]=&stock;
        for(const auto& stock:old.at("securities")){
            auto found=by_code.find(stock.at("code").get_ref<const string&>());
            require(found!=by_code.end()&&found->second->at("listed")==stock.at("listed"),"旧证券身份丢失或上市日期变化");
            // A daily quote can be restated for its own session only.
            const auto& quotes=found->second->at("quotes");
            auto it=quotes.begin();
            for(const auto& previous:stock.at("quotes")){
                if(previous.at("date")==next.dates.back())continue;
                while(it!=quotes.end()&&it->at("date")<previous.at("date"))++it;
                require(it!=quotes.end()&&*it==previous,"日更不能覆盖历史行情或已核实的停牌记录");
            }
        }
    }
}
json retry_task(const json& old,const string& trigger){
    json task={{"trigger",trigger},{"phase",old.at("phase")},{"target_date",old.at("target_date")},
               {"retry_of",old.at("id")},{"attempt",old.value("attempt",1)+1}};
    if(old.contains("first_failure_at"))task["first_failure_at"]=old.at("first_failure_at");
    if(old.contains("scheduled_at"))task["scheduled_at"]=old.at("scheduled_at");
    return task;
}
void record_success(json& journal,json& job,const string& stamp){
    job["status"]="success";
    job["retryable"]=false;
    job["message"]=job.value("changed",false)?"收盘数据已校验并发布":"已是最新，检查完成，未重复发布";
    const string date=job.at("actual_date");
    if(!journal.at("arrivals").contains(date))journal["arrivals"][date]=stamp;
    journal["last_checked_at"]=stamp;
    if(job.contains("gaps"))for(const auto& gap:job.at("gaps"))
        journal["gaps"][gap.get<string>()]=job.at("id");
}
void record_failure(json& job,const string& now,const string& reason,const string& message,bool automatic,int wait){
    job["status"]="failed";
    job["reason"]=reason;
    job["message"]=message;
    job["retryable"]=true;
    if(!job.contains("first_failure_at"))job["first_failure_at"]=now;
    if(!automatic||(reason!="transient"&&reason!="stale"&&reason!="interrupted"))return;
    const int intervals[]={300,900,1800};
    const auto attempt=job.at("attempt").get<int>();
    if(attempt<1||attempt>3){
        job["message"]=message+"。已达到重试上限，请手动核查";
        return;
    }
    auto next=plus_seconds(job.at("first_failure_at"),intervals[attempt-1]);
    // A long outage must not cause retries to run back to back.
    if(next<=now)next=plus_seconds(now,300);
    if(wait>0)next=std::max(next,plus_seconds(now,wait));
    job["next_retry_at"]=next;
    job["status"]="waiting";
}

string delay_reason(const json* job,const string& checkpoint){
    if(!job)return "检查点前无任务记录，停机或调度原因待核";
    const auto reason=job->value("reason","");
    if(reason=="interrupted")return "服务中断，采集未完成";
    if(job->at("status")=="running"||job->value("finished_at","")>checkpoint)return "检查点时任务尚未完成";
    if(reason=="stale")return "来源尚未提供目标日收盘";
    if(reason=="auth")return "来源拒绝访问";
    if(reason=="transient")return job->contains("not_before")?"来源要求延后重试":"网络或来源暂时不可用";
    if(reason=="invalid")return "采集、校验或发布失败";
    if(job->at("status")=="success")return "收盘仍有待核缺价或缺少覆盖依据";
    return "未按时发布，原因待核";
}

json source_observation(const TradingCalendar& calendar,const string& stamp,const json& journal){
    // Walk backwards via plan so a gap in the verified calendar ends the window.
    struct Evidence {
        const json* last=nullptr; // last attempt started no later than the checkpoint
        string arrival,release;
        bool skipped=false;
    };
    std::map<string,Evidence,std::greater<>> window;
    const auto observed=journal.at("observed_from").get<string>(),universe=scope();
    auto cursor=stamp.substr(0,10)+" 20:00:00";
    if(cursor>stamp)cursor=plus_seconds(cursor,-86400);
    while(window.size()<20){
        const auto day=calendar.plan(cursor,"").at("expected_date").get<string>();
        if(day.empty())break;
        // The global gap map can also contain omissions from a different
        // universe. Only matching jobs below can establish a missed session.
        window.try_emplace(day);
        cursor=plus_seconds(day+" 20:00:00",-86400);
    }
    // A startup snapshot or historical backfill in arrivals alone says
    // nothing about the scope and completeness of a daily feed at 20:00.
    for(const auto& job:journal.at("jobs")){
        if(job.value("scope","")!=universe||job.at("started_at")>stamp)continue;
        if(job.at("status")=="success"&&job.contains("gaps")){
            for(const auto& gap:job.at("gaps")){
                auto it=window.find(gap.get_ref<const string&>());
                if(it!=window.end())it->second.skipped=true;
            }
        }
        const auto& day=job.at("target_date").get_ref<const string&>();
        auto it=window.find(day);
        if(it==window.end())continue;
        auto& proof=it->second;
        if(job.at("started_at")<=day+" 20:00:00"&&!proof.last)proof.last=&job;
        if(job.at("status")!="success"||job.value("actual_date","")!=day||!job.contains("counts")||
           job.at("counts").value("missing",-1)!=0||job.at("counts").value("priced",0)<=0)continue;
        const auto at=job.value("published_at",job.value("finished_at",""));
        if(at.size()!=19||at<day+" 15:00:00"||at>stamp||(!proof.arrival.empty()&&proof.arrival<=at))continue;
        proof.arrival=at;
        proof.release=job.value("release_id","");
    }
    json rows=json::array();
    int days=0,on_time=0,recovered=0;
    for(const auto& [day,proof]:window){
        const auto checkpoint=day+" 20:00:00";
        json row={{"date",day},{"status","unknown"},{"arrived_at",""},{"delay_seconds",nullptr},
                  {"reason",checkpoint<observed?"检查点时尚未开始监测":"无当日任务或跨日缺口记录"}};
        if(checkpoint>=observed&&(proof.last||proof.skipped||!proof.arrival.empty())){
            ++days;
            row["status"]="missing";
            row["reason"]=delay_reason(proof.last,checkpoint);
            if(proof.last)row["job_id"]=proof.last->at("id");
            if(!proof.arrival.empty()){
                const bool timely=proof.arrival<=checkpoint;
                if(timely){++on_time;row["reason"]="按时发布";}
                else ++recovered;
                row["status"]=timely?"on_time":"recovered";
                row["arrived_at"]=proof.arrival;
                row["release_id"]=proof.release;
                row["delay_seconds"]=timely?0:(local_stamp(proof.arrival)-local_stamp(checkpoint)).count();
            }
        }
        rows.push_back(std::move(row));
    }
    return {{"observed_from",observed},{"scope",universe},{"days",days},{"on_time",on_time},{"late",days-on_time},
        {"recovered",recovered},{"unknown",window.size()-days},{"complete",days==20},{"review",days-on_time>=2},
        {"rows",std::move(rows)}};
}
}
void App::persist_updates(){
    atomic_write(store.dir/"refresh-jobs.json",updates.dump());
}
void App::recover_updates(){
    const auto path=store.dir/"refresh-jobs.json";
    const auto stamp=refresh_now();
    updates={{"jobs",json::array()},{"observed_from",stamp},{"arrivals",json::object()},{"gaps",json::object()}};
    if(fs::exists(path)){
        try{
            auto saved=json::parse(read_file(path));
            require(saved.at("jobs").is_array()&&saved.at("arrivals").is_object()&&saved.at("gaps").is_object()&&
                valid_date(saved.at("observed_from").get<string>().substr(0,10)),"更新记录格式异常");
            for(const auto& job:saved.at("jobs")){
                directory(store,job.at("id"));
                require(job.at("status").is_string()&&job.at("target_date").is_string()&&job.at("phase").is_string()&&
                    job.at("started_at").is_string()&&job.at("attempt").is_number_integer(),"任务记录不完整");
            }
            updates=std::move(saved);
        }catch(const std::exception&){
            atomic_write(store.dir/("refresh-jobs-damaged-"+random_token().substr(0,12)+".json"),read_file(path));
            updates["warning"]="已保留异常任务记录，运行统计从本次启动重新开始";
        }
    }
    auto& jobs=updates.at("jobs");
    if(!jobs.empty()){
        auto& last=jobs.front();
        if(last.at("status")=="running"){
            last["finished_at"]=stamp;
            last["updated_at"]=stamp;
            if(last.value("candidate_id","")==current->version&&last.value("actual_date","")==current->dates.back()){
                last["release_id"]=current->version;
                last["published_at"]=current->updated;
                record_success(updates,last,current->updated);
                last["message"]="已核实中断前的发布结果，无需重复采集";
            }else{
                record_failure(last,stamp,"interrupted","服务中断，保留上次行情",automatic,0);
                if(automatic&&last.at("status")=="waiting")last["next_retry_at"]=stamp;
            }
        }else if(last.at("status")=="waiting"&&!automatic){
            last["status"]="failed";last.erase("next_retry_at");
            last["message"]="已停用自动更新，可手动重试";
        }
    }
    if(!updates.at("arrivals").contains(current->dates.back()))
        updates["arrivals"][current->dates.back()]=current->updated;
    reconcile_gaps();
    persist_updates();
}

void App::reconcile_gaps(){
    std::lock_guard guard(job_mutex);
    auto& gaps=updates.at("gaps");
    if(gaps.empty())return;
    const auto snapshot=market();
    bool changed=false;
    for(auto it=gaps.begin();it!=gaps.end();){
        const auto day=it.key();
        bool complete=true,found=false;
        for(const auto& stock:snapshot->data.at("securities")){
            if(!snapshot->member(stock,day))continue;
            found=true;
            const auto& quotes=stock.at("quotes");
            auto row=std::lower_bound(quotes.begin(),quotes.end(),day,[](const json& q,const string& d){
                return q.at("date")<d;
            });
            if(row==quotes.end()||row->at("date")!=day||(!priced_quote(*row)&&
               row->value("status","")!="suspended"&&row->value("status","")!="untraded")){
                complete=false;break;
            }
        }
        if(complete&&found){
            if(!updates.at("arrivals").contains(day))updates["arrivals"][day]=refresh_now();
            it=gaps.erase(it);
            changed=true;
        }else ++it;
    }
    if(changed)persist_updates();
}

json App::start_refresh(const string& stamp,const json& plan,json task){
    auto& jobs=updates.at("jobs");
    if(!jobs.empty()&&jobs.front().at("status")=="running")return jobs.front();
    const auto id=random_token().substr(0,16);
    task.update({{"id",id},{"status","running"},{"scope",scope()},{"started_at",stamp},{"updated_at",stamp},
        {"message","正在采集并校验原始记录"},{"attempt",task.value("attempt",1)},{"retryable",false},
        {"gaps",plan.at("gaps")},{"calendar_source",plan.at("source")}});
    // Only one collection owns the publication lock. Keep earlier attempts
    // for audit, but never replay an obsolete close over a later session.
    json prior;
    if(!jobs.empty()){
        prior=jobs.front();
        auto& old=jobs.front();
        old["retryable"]=false;
        if(old.at("status")=="waiting"){
            old["status"]="failed";
            old.erase("next_retry_at");
            old["replaced_by"]=id;
        }
    }
    jobs.insert(jobs.begin(),task);
    try{
        persist_updates();
        worker=std::jthread([this,id]{collect(id);});
    }catch(...){
        jobs.erase(jobs.begin());
        if(!jobs.empty())jobs.front()=std::move(prior);
        persist_updates();
        throw;
    }
    return task;
}

json App::refresh(const string& retry_id){
    std::lock_guard lock(job_mutex);
    auto& jobs=updates.at("jobs");
    const auto stamp=refresh_now();
    const auto plan=calendar.plan(stamp,market()->dates.back());
    if(!jobs.empty()&&jobs.front().at("status")=="running")return jobs.front();
    if(!retry_id.empty()){
        require(!jobs.empty()&&jobs.front().at("id")==retry_id&&jobs.front().value("retryable",false),
            "只能重试最近一次未完成的更新");
        const auto& last=jobs.front();
        require(last.at("target_date")==plan.at("expected_date"),"目标交易日已改变，请刷新最新行情");
        require(last.value("not_before","")<=stamp,"来源要求稍后再试");
        return start_refresh(stamp,plan,retry_task(last,"manual"));
    }
    if(!jobs.empty()&&jobs.front().value("not_before","")>stamp)
        throw std::invalid_argument("来源要求稍后再试");
    return start_refresh(stamp,plan,{{"trigger","manual"},{"target_date",plan.at("expected_date")},{"phase","manual"}});
}

void App::schedule(){
    std::lock_guard lock(job_mutex);
    const auto stamp=refresh_now();
    const auto& jobs=updates.at("jobs");
    if(!jobs.empty()&&jobs.front().at("status")=="running")return;
    const auto snapshot=market();
    const auto plan=calendar.plan(stamp,snapshot->dates.back());
    if(!plan.at("known").get<bool>()||plan.at("expected_date")<snapshot->dates.back())return;
    if(!jobs.empty()){
        const auto& last=jobs.front();
        if(last.value("not_before","")>stamp)return;
        if(last.at("status")=="waiting"&&last.at("target_date")==plan.at("expected_date")){
            if(last.at("next_retry_at")<=stamp)
                start_refresh(stamp,plan,retry_task(last,"retry"));
            return;
        }
    }
    for(const auto& due:plan.at("due")){
        // If both phases were missed and the correct session is already
        // published, one late verification suffices.
        if(due.at("phase")=="close"&&plan.at("due").size()>1&&due.at("target_date")==snapshot->dates.back())continue;
        const auto& time=due.at("scheduled_at");
        bool done=false;
        for(const auto& item:jobs){
            if(item.at("started_at")<time)break;
            if(item.at("scope")!=scope()||item.at("target_date")!=due.at("target_date"))continue;
            if(item.at("phase")==due.at("phase")||item.at("phase")=="manual"){done=true;break;}
        }
        if(done)continue;
        auto task=due;
        task["trigger"]=stamp.substr(0,16)==time.get<string>().substr(0,16)?"scheduled":"catchup";
        start_refresh(stamp,plan,task);
        break;
    }
}

json App::latest_locked(const string& stamp){
    const auto snapshot=market();
    const auto& day=snapshot->dates.back();
    const auto plan=calendar.plan(stamp,day);
    const auto& jobs=updates.at("jobs");
    json latest=jobs.empty()?json{{"status","idle"},{"scope",scope()},{"message","等待刷新"}}:jobs.front();
    latest.update({{"market_date",day},{"auto_refresh",automatic},{"calendar_known",plan.at("known")},
        {"calendar_source",plan.at("source")},{"expected_date",plan.at("expected_date")},
        {"stale",plan.at("known")==true&&plan.at("expected_date")>day},
        {"last_checked_at",updates.value("last_checked_at","")},{"last_published_at",snapshot->updated},
        {"current_release_id",snapshot->version},{"next_run_at",automatic?plan.at("next_run_at"):json("")}});
    if(plan.contains("warning"))latest["calendar_warning"]=plan.at("warning");
    if(updates.contains("warning"))latest["journal_warning"]=updates.at("warning");
    if(latest.contains("target_date")&&latest.at("target_date")!=plan.at("expected_date"))
        latest["retryable"]=false;
    if(latest.value("not_before","")>stamp)latest["retryable"]=false;
    if(latest.contains("next_retry_at")&&automatic&&
       (latest.at("next_run_at")==""||latest.at("next_retry_at")<latest.at("next_run_at")))
        latest["next_run_at"]=latest.at("next_retry_at");
    std::set<string> gaps=plan.at("gaps").get<std::set<string>>();
    for(const auto& [date,_]:updates.at("gaps").items())gaps.insert(date);
    latest["gaps"]=gaps;
    latest["current_counts"]=quote_counts(*snapshot);
    progress(store,latest);
    return latest;
}
json App::latest(){
    std::lock_guard lock(job_mutex);
    return latest_locked(refresh_now());
}
json App::find_job(const string& id){
    std::lock_guard lock(job_mutex);
    for(const auto& job:updates.at("jobs"))if(job.at("id")==id){
        auto result=job;
        progress(store,result);return result;
    }
    return nullptr;
}

json App::jobs(int page,int size){
    std::lock_guard lock(job_mutex);
    const auto stamp=refresh_now(),month=stamp.substr(0,7);
    const auto begin=std::max(month+"-01",updates.at("observed_from").get<string>().substr(0,10));
    const auto end=stamp.substr(0,10);
    const auto& jobs=updates.at("jobs");
    const auto& arrivals=updates.at("arrivals");
    auto latest=latest_locked(stamp);
    int days=0,on_time=0,recovered=0,failed=0,finished=0;
    double duration=0;
    for(const auto& date:calendar.sessions(begin,end)){
        const auto day=date.get<string>(),limit=day+" 20:00:00";
        if(limit>stamp||limit<updates.at("observed_from"))continue;
        ++days;
        if(arrivals.contains(day)){
            if(arrivals.at(day)<=limit)++on_time;else ++recovered;
        }
    }
    json list=json::array();
    int index=0;
    for(const auto& item:jobs){
        if(index>=(page-1)*size&&index<page*size){
            list.push_back(item);
            if(index==0){
                list.back()["retryable"]=latest.value("retryable",false);
                progress(store,list.back());
            }
        }
        ++index;
        if(!item.at("started_at").get_ref<const string&>().starts_with(month))continue;
        if(item.at("status")=="failed"||item.at("status")=="waiting")++failed;
        if(item.contains("duration_seconds")){duration+=item.at("duration_seconds").get<double>();++finished;}
    }
    const json summary={{"month",month},{"period_start",begin},{"period_end",end},{"days",days},{"on_time",on_time},
        {"late",days-on_time},{"recovered",recovered},{"failed",failed},{"missing",latest.at("current_counts").at("missing")},
        {"avg_duration_seconds",finished?duration/finished:0}};
    return {{"page",page},{"page_size",size},{"total",jobs.size()},{"jobs",std::move(list)},
        {"latest",std::move(latest)},{"summary",summary},{"observation",source_observation(calendar,stamp,updates)}};
}
void App::collect(string id){
    const auto started=steady_clock::now();
    json task;
    {std::lock_guard lock(job_mutex);task=updates.at("jobs").front();}
    const auto dir=directory(store,id);
    string failure="invalid",message="采集进程未完成，请检查 Python 环境及采集日志";
    bool success=false;
    int wait=0;
    try{
        std::lock_guard publish(publication_mutex);
        string previous;
        {std::lock_guard lock(market_mutex);previous=source;}
        auto old=market();
        task["release_id"]=old->version;
        const string target=task.at("target_date");
        bool full=old->data.value("universe","")=="sse_a";
        bool manifest=fs::is_regular_file(fs::path(previous)/"manifest.json");
        require(!full||manifest,"前次全市场批次缺少清单，无法安全增量刷新");
        require(target.empty()||target>=old->dates.back(),"目标交易日早于已发布版本");
        std::vector<string> args={"--output",dir.string(),"--universe",scope(),"--phase",task.at("phase").get<string>()};
        if(!target.empty())args.insert(args.end(),{"--target-day",target});
        if(manifest&&previous!="samples/real")args.insert(args.end(),{"--previous",previous});
        fs::create_directories(dir);
        if(full&&!task.at("gaps").empty()){
            atomic_write(dir/"schedule.json",json{{"gaps",task.at("gaps")},{"source",task.at("calendar_source")}}.dump());
        }else if(!full)task["gaps"]=json::array();
        const bool ok=run_collector("collector",std::move(args));
        const auto report=read_progress(dir/"refresh-result.json");
        for(auto key:{"actual_date","changes","sources","counts"})if(report.contains(key))task[key]=report.at(key);
        if(!ok||report.value("kind","success")!="success"){
            failure=report.value("kind","invalid");
            wait=std::max(0,report.value("retry_after_seconds",0));
            message=report.value("message",message);
            throw std::runtime_error("采集未通过");
        }
        auto next=std::make_shared<Market>(import_batch(dir),refresh_now(),"real");
        auto actual=next->dates.back();
        task["actual_date"]=actual;
        if(!target.empty()&&actual<target){
            failure="stale";
            message="来源尚未返回目标日行情，已保留上次发布";
            throw std::runtime_error("收盘数据尚未到齐");
        }
        require(target.empty()||actual==target,"来源交易日与任务不一致");
        require(report.value("actual_date","").empty()||report.at("actual_date")==actual,"来源与批次日期冲突");
        validate_daily(*old,*next);
        task["counts"]=quote_counts(*next);
        task["roster_count"]=next->data.value("roster_count",next->data.at("securities").size());
        const bool changed=next->version!=old->version;
        task["changed"]=changed;
        if(changed){
            // Persist the proposed release before the atomic switch so an
            // interrupted worker can reconcile it against the active snapshot.
            task["candidate_id"]=next->version;
            {std::lock_guard lock(job_mutex);updates.at("jobs").front()=task;persist_updates();}
            store.publish(*next,dir.string());
            {std::lock_guard lock(market_mutex);current=next;source=dir.string();}
            task["published_at"]=refresh_now();
            if(!sync_watch())task["watch_warning"]=true;
        }
        task["release_id"]=next->version;
        success=true;
    }catch(const std::invalid_argument& e){
        message=string("未发布，")+e.what();
    }catch(const std::exception& e){
        if(failure=="invalid"&&task.contains("candidate_id"))message="版本发布未完成，请检查存储与日志";
        std::cerr<<"采集失败 "<<id<<": "<<e.what()<<"\n";
    }
    std::lock_guard lock(job_mutex);
    const auto stamp=refresh_now();
    task["duration_seconds"]=duration_cast<milliseconds>(steady_clock::now()-started).count()/1000.;
    task["finished_at"]=stamp;
    task["updated_at"]=stamp;
    if(success)record_success(updates,task,stamp);
    else{
        if(wait>0)task["not_before"]=plus_seconds(stamp,wait);
        record_failure(task,stamp,failure,message,automatic,wait);
    }
    updates.at("jobs").front()=task;
    try{persist_updates();}
    catch(const std::exception& e){
        updates["warning"]="任务记录未能写入，请检查存储";
        std::cerr<<"更新状态写入失败 "<<e.what()<<"\n";
    }
}
} // namespace cs
