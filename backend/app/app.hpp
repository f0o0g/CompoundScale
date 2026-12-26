#pragma once
#include "storage/store.hpp"
#include <mutex>
#include <thread>
namespace cs {
using Snapshot=std::shared_ptr<const Market>;
class App {
    std::mutex market_mutex,job_mutex;
    std::mutex portfolio_mutex;
    bool sync_watch() noexcept;
    Snapshot current;
    std::string source;
    json job={{"status","idle"},{"message","等待刷新"}};
    std::jthread worker,timer;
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
    json portfolio(const std::string& section,const json& change=nullptr);
};
int serve(App& app,int port);
}
