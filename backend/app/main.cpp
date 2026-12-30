#include "app/app.hpp"
#include "market/source_trial.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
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
static fs::path instance_dir(){
#ifdef _WIN32
    const auto value=_wgetenv(L"CS_HOME");
    return value&&*value?value:L".var/instance";
#else
    return env("CS_HOME",".var/instance");
#endif
}
std::string scope(){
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
// Only the test executable accepts an injected wall clock.
std::string refresh_now(){
#ifdef CS_TEST_CLOCK
    auto path=instance_dir()/"test-clock.txt";
    if(fs::exists(path))return read_file(path);
#endif
    return now_cn();
}
App::App():store(instance_dir()),calendar(store.dir),state(store.state()),password(env("CS_PASSWORD")){
    recovery=fs::exists(store.dir/".restore-offline.json");
    auto selected=env("CS_BATCH");
    if(recovery&&!selected.empty())throw std::runtime_error("隔离恢复期间禁止覆盖行情，请先清空 CS_BATCH");
    auto path=store.dir/"private"/"owner.key";
    if(password.empty()){
        if(!fs::exists(path))atomic_write(path,random_token().substr(0,24));
        password=read_file(path);
        const auto display=path.u8string();
        std::cout<<"Local owner key file: "<<reinterpret_cast<const char*>(display.c_str())<<"\n";
    }
    if(password.size()<12)throw std::runtime_error("登录密码至少 12 个字符");
    current=store.load(source);
    if(recovery&&!current)throw std::runtime_error("隔离恢复目录缺少当前发布记录，请检查备份完整性");
    if(!current||!selected.empty()){
        if(selected.empty()){
            selected="samples/real";
            for(const auto& dir:{".var/initial",".var/refined",".var/live"}){
                if(fs::exists(fs::path(dir)/"manifest.json")){selected=dir;break;}
            }
        }
        auto next=std::make_shared<Market>(import_batch(selected),refresh_now(),"real");
        store.publish(*next,selected);
        current=next;source=selected;
    }
    automatic=!recovery&&env("CS_AUTO_REFRESH","1")=="1";
    recover_history();
    recover_updates();
    if(!sync_watch())std::cerr<<"自选状态将在读取时重试\n";
    if(automatic){
        timer=std::jthread([this](std::stop_token stop){
            while(!stop.stop_requested()){
                try{schedule();}
                catch(const std::exception& e){std::cerr<<"定时任务检查失败 "<<e.what()<<"\n";}
                std::this_thread::sleep_for(std::chrono::milliseconds(
#ifdef CS_TEST_CLOCK
                    100
#else
                    1000
#endif
                ));
            }
        });
    }
}
App::~App(){
    if(timer.joinable()){timer.request_stop();timer.join();}
    if(history_worker.joinable()){
        try{
            std::lock_guard lock(history_mutex);
            if(history_job.at("status")=="running")request_history_pause();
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
    if(argc>=5&&argc<=7&&std::string(argv[1])=="--source-trial"){
        cs::Market m(cs::import_batch(argv[2]),cs::now_cn(),"real");
        cs::json request={{"release_id",m.version},{"date",argv[3]},{"sample",argv[4]}};
        if(argc>=6){
            request["candidate"]=cs::json::parse(cs::read_file(argv[5]));
            if(request.at("candidate").at("terms").at("export")!=true)
                throw std::invalid_argument("未确认导出许可，请在网页内核对");
        }
        if(argc==7){
            request["drill"]=argv[6];
            request["confirmed"]=true;
        }
        std::cout<<cs::source_trial(m,request).dump()<<"\n";
        return 0;
    }
    if(argc!=1)throw std::runtime_error("usage: compoundscale [--check batch_dir | --source-trial batch_dir date 20|100|all [candidate.json [drill_group]]]");
    int port=std::stoi(cs::env("CS_PORT","8080"));
    if(port<1||port>65535)throw std::runtime_error("端口范围无效");
    // Acquire before Store can create or modify anything. Release after App's
    // destructor joins all writers, including refresh and history workers.
    const auto home=std::filesystem::weakly_canonical(cs::instance_dir());
    if(std::filesystem::exists(home/"manifest.sha256")||
       std::filesystem::exists(home.parent_path()/"manifest.sha256"))
        throw std::runtime_error("不能直接启动备份，请先用 restore 恢复到独立的新目录");
    cs::InstanceLock lock(home);
    cs::App app;
    std::cout<<"CompoundScale V1.7 http://127.0.0.1:"<<port<<" / "<<app.market()->dates.size()<<" trading days, "
             <<app.market()->data.value("roster_count",app.market()->data.at("securities").size())<<" securities"<<std::endl;
    return cs::serve(app,port);
}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
