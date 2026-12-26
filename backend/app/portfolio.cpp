#include "app/app.hpp"
#include "portfolio/ledger.hpp"
#include "portfolio/watch.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace cs {
bool App::sync_watch() noexcept {
    // The same subscription is also checked on read, so an interrupted
    // publication or a temporary write failure can be retried safely.
    try {
        std::lock_guard guard(portfolio_mutex);
        auto stored=store.portfolio("watch");
        auto& book=stored.at("data");
        if(!book.empty()&&watch_refresh(*market(),book))
            store.save_portfolio("watch",stored.at("revision").get<long long>(),book);
        return true;
    } catch(const std::exception& e) {
        std::cerr<<"网页提醒未能更新，将在下次读取时重试: "<<e.what()<<"\n";
        return false;
    }
}

json App::portfolio(const std::string& section,const json& change) {
    std::lock_guard guard(portfolio_mutex);
    const auto snapshot=market();
    auto stored=store.portfolio(section);
    auto& book=stored.at("data");
    auto revision=stored.at("revision").get<long long>();
    const bool watch=section=="watch";
    const bool write=!change.is_null();
    if(write){
        if(!change.contains("revision")||!change.at("revision").is_number_integer()||change.at("revision")!=revision)
            throw std::invalid_argument("记录已在其他窗口更新，请刷新数据后再提交");
        if(change.contains("release_id")&&change.at("release_id")!=snapshot->version)
            throw std::invalid_argument("收盘行情已更新，请刷新数据后再提交");
        if(watch){
            // Recover a missed publication under the previous rules. A new
            // threshold must never be applied to a backlog of earlier closes.
            if(!book.empty()&&watch_refresh(*snapshot,book)){
                store.save_portfolio(section,revision,book);
                throw std::invalid_argument("收盘提醒已更新，请刷新数据后再提交");
            }
            json body=change;
            body.erase("plan");
            auto id=body.value("plan_id","");
            if(!id.empty()){
                auto code=body.at("code").get<std::string>();
                std::lock_guard plan_guard(plans_mutex);
                auto plans=store.plans(code);
                auto plan=std::find_if(plans.begin(),plans.end(),[&](const json& p){
                    return p.at("id")==id&&p.at("code")==code;
                });
                if(plan==plans.end())throw std::invalid_argument("找不到该公司的估值记录，请重新选择");
                body["plan"]=*plan;
            }
            watch_change(*snapshot,book,body);
        }else ledger_change(*snapshot,book,change);
    }
    bool changed=watch&&!book.empty()&&watch_refresh(*snapshot,book);
    json view=watch?watch_view(*snapshot,book):ledger_view(*snapshot,book);
    if(changed||write){
        store.save_portfolio(section,revision,book);
        ++revision;
    }
    view["revision"]=revision;
    view["release_id"]=snapshot->version;
    view["date"]=snapshot->dates.back();
    return view;
}
}
