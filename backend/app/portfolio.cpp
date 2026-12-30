#include "app/app.hpp"
#include "portfolio/ledger.hpp"
#include "portfolio/watch.hpp"
#include "portfolio/tracking.hpp"
#include "research/fiscal.hpp"
#include "research/decisions.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace cs {
json App::tracking(const json& body,bool save){
    std::scoped_lock lock(research_mutex,portfolio_mutex,market_mutex);
    const auto code=body.at("code").get<std::string>();
    auto stored=store.portfolio("watch");
    auto& book=stored.at("data");
    auto revision=stored.at("revision").get<long long>();
    if(!book.empty()&&watch_refresh(*current,book)){
        store.save_portfolio("watch",revision++,book);
    }
    if(save){
        if(!body.at("revision").is_number_integer()||body.at("revision")!=revision||
           body.at("release_id")!=current->version)
            throw std::invalid_argument("行情、提醒或跟踪版本已更新，请刷新后重新核对");
        tracking_change(*current,book,state,body);
        watch_refresh(*current,book);
        store.save_portfolio("watch",revision++,book);
    }
    return tracking_view(*current,book,code,revision);
}

json App::decision_log(const json& body,bool save){
    std::scoped_lock lock(research_mutex,portfolio_mutex,market_mutex);
    const auto ledger=store.portfolio("ledger");
    if(!save)return decisions(*current,state,ledger.at("data"),body,false);
    auto next=state;
    auto out=decisions(*current,next,ledger.at("data"),body,true);
    if(next!=state){
        store.save(next);
        state=std::move(next);
    }
    return out;
}

json App::save_trial(const json& body){
    std::scoped_lock lock(research_mutex,portfolio_mutex,market_mutex);
    const auto token=fiscal_impl::field(body,"request_id");
    for(const auto& old:fiscal_impl::list(state,"fiscal_versions"))
        if(old.at("request_id")==token){
            fiscal_impl::require(old.at("request_hash")==sha256(body.dump()),"提交内容已改变，请重新核对");
            return old;
        }
    auto stored=store.portfolio("watch");
    if(watch_refresh(*current,stored.at("data"))){
        store.save_portfolio("watch",stored.at("revision"),stored.at("data"));
        throw std::invalid_argument("跟踪依据已更新，请重新核对");
    }
    check_tracking_source(*current,stored,body);
    auto next=state;
    auto out=fiscal(*current,next,"save",body,store.dir/"private");
    store.save(next);
    state=std::move(next);
    return out;
}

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
