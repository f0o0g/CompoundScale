#include "app/app.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <signal.h>
#include <cerrno>
extern char** environ;
#endif

namespace cs {
static std::string scope(){
    const auto value=env("CS_UNIVERSE","sse_a");
    if(value!="sse_a"&&value!="pilot")throw std::invalid_argument("CS_UNIVERSE 只支持 sse_a 或 pilot");
    return value;
}
bool run_collector(const std::string& module,std::vector<std::string> args){
#ifdef _WIN32
    auto exe=env("CS_PYTHON","python");
#else
    auto exe=env("CS_PYTHON","python3");
#endif
    args.insert(args.begin(),{exe,"-m",module});
#ifdef _WIN32
    // The Windows spawn functions join argv into a single command line.
    for(auto& a:args)if(a.find_first_of(" \t")!=std::string::npos)a="\""+a+"\"";
#endif
    std::vector<char*> argv;
    for(auto& a:args)argv.push_back(a.data());
    argv.push_back(nullptr);
#ifdef _WIN32
    return _spawnvp(_P_WAIT,exe.c_str(),argv.data())==0;
#else
    pid_t child{};
    if(posix_spawnp(&child,exe.c_str(),nullptr,nullptr,argv.data(),environ))return false;
    int status{};
    while(waitpid(child,&status,0)<0)if(errno!=EINTR)return false;
    return WIFEXITED(status)&&WEXITSTATUS(status)==0;
#endif
}
static bool collect_batch(const std::string &dir,const std::string& previous){
    std::vector<std::string> args{"--output",dir,"--universe",scope()};
    if(!previous.empty()&&fs::is_regular_file(fs::path(previous)/"manifest.json")&&
        previous!="samples/real"){
        args.push_back("--previous");args.push_back(previous);
    }
    return run_collector("collector",std::move(args));
}
App::App():store(env("CS_HOME",".var/instance")),state(store.state()),password(env("CS_PASSWORD")){
    auto path=store.dir/"private"/"owner.key";
    if(password.empty()){
        if(!fs::exists(path))atomic_write(path,random_token().substr(0,24));
        password=read_file(path);
        std::cout<<"Local owner key file: "<<path.string()<<"\n";
    }
    if(password.size()<12)throw std::runtime_error("登录密码至少 12 个字符");
    current=store.load(source);
    auto selected=env("CS_BATCH");
    if(!current||!selected.empty()){
        if(selected.empty()){
            selected="samples/real";
            for(const auto& dir:{".var/initial",".var/refined",".var/live"}){
                if(fs::exists(fs::path(dir)/"manifest.json")){selected=dir;break;}
            }
        }
        auto next=std::make_shared<Market>(import_batch(selected),now_cn(),"real");
        store.publish(*next,selected);
        current=next;source=selected;
    }
    job["updated_at"]=current->updated;
    job["scope"]=scope();
    recover_history();
    if(!sync_watch())job["watch_warning"]=true;
    if(env("CS_AUTO_REFRESH","1")=="1"){
        timer=std::jthread([this](std::stop_token stop){
            std::string last;
            while(!stop.stop_requested()){
                auto minute=now_cn().substr(0,16);
                using namespace std::chrono;
                auto shanghai=system_clock::now()+hours(8);
                auto day=weekday(floor<days>(shanghai)).iso_encoding();
                bool close_check=day<=5 && minute.substr(11)=="18:30";
                bool late_check=day>=2 && day<=6 && minute.substr(11)=="02:00";
                if((close_check||late_check)&&minute!=last){
                    last=minute;
                    try{refresh();}catch(...){std::cerr<<"更新任务启动失败\n";}
                }
                for(int i=0;i<10&&!stop.stop_requested();++i)
                    std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        });
    }
}
App::~App(){
    if(timer.joinable()){timer.request_stop();timer.join();}
    if(history_worker.joinable()){
        try{
            std::lock_guard lock(history_mutex);
            if(history_job.at("status")=="running")
                atomic_write(store.dir/"batches"/history_job.at("id").get<std::string>()/"pause","1");
        }catch(...){}
        history_worker.join();
    }
    if(worker.joinable())worker.join();
}
Snapshot App::market(std::string v){
    {
        std::lock_guard lock(market_mutex);
        if(v.empty()||v==current->version)return current;
    }
    std::string ignored;
    auto snapshot=store.load(ignored,v);
    if(!snapshot)throw std::invalid_argument("发布版本不存在");
    return snapshot;
}
json App::latest(){
    json result;
    {std::lock_guard lock(job_mutex);result=job;}
    if(result.at("status")=="running"){
        const auto path=store.dir/"batches"/result.at("id").get<std::string>()/"status.json";
        try{
            if(fs::exists(path))result["progress"]=json::parse(read_file(path)).at("progress");
        }catch(const std::exception&){ /* advisory progress, never a publication signal */ }
    }
    return result;
}
json App::refresh(){
    std::lock_guard lock(job_mutex);
    if(job.at("status")=="running")return job;
    auto id=random_token().substr(0,16);
    job={{"status","running"},{"scope",scope()},{"message","正在采集并校验原始记录"},{"id",id},{"updated_at",now_cn()}};
    worker=std::jthread([this,id]{collect(id);});
    return job;
}
void App::collect(std::string id){
    auto started=std::chrono::steady_clock::now();
    bool success=false,changed=false;
    try{
        std::lock_guard publish(publication_mutex);
        std::string previous;
        {std::lock_guard lock(market_mutex);previous=source;}
        auto old=market();
        if(old->data.value("universe","")=="sse_a"&&!fs::is_regular_file(fs::path(previous)/"manifest.json"))
            throw std::runtime_error("前次全市场批次缺少清单，无法安全增量刷新");
        auto nextDir=(store.dir/"batches"/id).string();
        fs::create_directories(store.dir/"batches");
        if(!collect_batch(nextDir,previous))throw std::runtime_error("采集进程终止");
        auto m=std::make_shared<Market>(import_batch(nextDir),now_cn(),"real");
        if(scope()=="sse_a"&&m->data.value("universe","")!="sse_a")
            throw std::runtime_error("缺少完整沪市 A 股清单");
        if(old->data.value("universe","")=="sse_a"&&m->data.value("universe","")!="sse_a")
            throw std::runtime_error("全市场服务不能用试点覆盖");
        if(m->dates.back()<old->dates.back()||m->data.at("securities").size()<old->data.at("securities").size())
            throw std::runtime_error("行情日期倒退或范围缩小，未发布");
        if(old->data.contains("rosters")){
            for(const auto& [day,roster]:old->data.at("rosters").items())
                if(!m->data.contains("rosters")||!m->data.at("rosters").contains(day)||
                   m->data.at("rosters").at(day)!=roster)
                    throw std::runtime_error("日常刷新丢失或改变了已核实的在市名单");
        }
        if(old->data.contains("calendar")){
            const auto& earlier=old->data.at("calendar").at("dates");
            const auto& days=m->data.at("calendar").at("dates");
            if(!std::includes(days.begin(),days.end(),earlier.begin(),earlier.end()))
                throw std::runtime_error("日常刷新丢失了已核实的交易日");
        }
        changed=m->version!=old->version;
        store.publish(*m,nextDir);
        {std::lock_guard lock(market_mutex);current=m;source=nextDir;}
        if(!sync_watch()){
            std::lock_guard lock(job_mutex);
            job["watch_warning"]=true;
        }
        success=true;
        std::lock_guard lock(job_mutex);
        job["roster_count"]=m->data.value("roster_count",m->data.at("securities").size());
    }catch(const std::exception& e){std::cerr<<"采集失败 "<<id<<": "<<e.what()<<"\n";}
    std::lock_guard lock(job_mutex);
    auto took=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-started).count();
    job["status"]=success?"success":"failed";
    job["message"]=success?(changed?"收盘数据已校验并发布":"校验完成，暂无新数据"):"更新失败，已保留上次成功数据。请检查采集日志。";
    job["duration_seconds"]=took;job["updated_at"]=now_cn();
}
}
int main(int argc,char**argv)try{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#else
    umask(0077);
    signal(SIGPIPE,SIG_IGN);
#endif
    if(argc==3&&std::string(argv[1])=="--check"){
        cs::Market m(cs::import_batch(argv[2]),cs::now_cn(),"real");
        auto data=m.screens("",false,false,false); data.erase("dates");
        std::cout<<data.dump(2)<<"\n";return 0;
    }
    if(argc!=1)throw std::runtime_error("usage: compoundscale [--check batch_dir]");
    int port=std::stoi(cs::env("CS_PORT","8080"));
    if(port<1||port>65535)throw std::runtime_error("端口范围无效");
    cs::App app;
    std::cout<<"CompoundScale V1.0 http://127.0.0.1:"<<port<<" / "<<app.market()->dates.size()<<" trading days, "
             <<app.market()->data.value("roster_count",app.market()->data.at("securities").size())<<" securities"<<std::endl;
    return cs::serve(app,port);
}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
