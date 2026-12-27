#pragma once
#include "storage/store.hpp"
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
    json job={{"status","idle"},{"message","等待刷新"}};
    std::jthread worker,timer;
    // A daily refresh owns the publication lock from reading its base to
    // commit. History downloads run independently and rebase under this lock.
    std::mutex publication_mutex,history_mutex;
    json history_job={{"status","idle"}};
    std::jthread history_worker;
    void recover_history();
    void backfill(std::string id);
    void collect(std::string id);
public:
    Store store;
    std::mutex research_mutex,notes_mutex,plans_mutex;
    json state;
    std::string password;
    App();
    ~App();
    Snapshot market(std::string version={});
    json refresh();
    json latest();
    json history_jobs(const json& change=nullptr);
    json portfolio(const std::string& section,const json& change=nullptr);
};
int serve(App& app,int port);
}
