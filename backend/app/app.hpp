#pragma once
#include "storage/store.hpp"
#include "app/calendar.hpp"
#include <mutex>
#include <thread>
namespace cs {
bool run_collector(const std::string& module,std::vector<std::string> args);
using Snapshot=std::shared_ptr<const Market>;
class App {
    std::mutex market_mutex,job_mutex;
    std::mutex portfolio_mutex;
    bool sync_watch() noexcept;
    Snapshot current;
    std::string source;
    json updates;
    bool automatic=false;
    std::jthread worker,timer;
    // A daily refresh owns the publication lock from reading its base to
    // commit. History downloads run independently and rebase under this lock.
    std::mutex publication_mutex,history_mutex;
    json history_job={{"status","idle"}};
    std::jthread history_worker;
    void recover_history();
    void request_history_pause();
    void backfill(std::string id);
    void collect(std::string id);
    void recover_updates();
    void reconcile_gaps();
    void persist_updates();
    void schedule();
    json start_refresh(const std::string& now, const json& plan, json task);
    json latest_locked(const std::string& now);
public:
    bool recovery=false;
    Store store;
    TradingCalendar calendar;
    std::mutex research_mutex,notes_mutex,plans_mutex,screens_mutex;
    json state;
    std::string password;
    App();
    ~App();
    Snapshot market(std::string version={});
    json refresh(const std::string& retry_id={});
    json latest();
    json jobs(int page,int size);
    json find_job(const std::string& id);
    json history_jobs(const json& change=nullptr);
    json portfolio(const std::string& section,const json& change=nullptr);
    json tracking(const json& body,bool save);
    json decision_log(const json& body,bool save);
    json save_trial(const json& body);
};
std::string refresh_now();
std::string scope();
int serve(App& app,int port);
}
