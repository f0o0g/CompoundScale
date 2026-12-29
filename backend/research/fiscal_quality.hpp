#pragma once
#include "research/fiscal.hpp"
#include <chrono>
#include <set>

namespace cs::fiscal_impl {
// Operational quality is separate from accuracy. Count all archived attempts,
// including failed analyses and historical exercises, but never mock traffic.
inline json quality(const json& state,const string& code){
    struct Rate {
        size_t n=0,total=0;
        void add(bool problem){n+=problem;++total;}
        json report()const{
            return {{"count",n},{"total",total},{"pct",total?json(n*100./total):json(nullptr)}};
        }
    };
    Rate wrong,ai_missing,confirmed_missing,edited;
    auto missing=[](const json& forecast,Rate& rate){
        const auto& scenarios=list(forecast,"scenarios");
        const auto& base=list(scenarios,"base");
        for(auto key:{"revenue","net_profit","profit","parent_margin","net_margin","eps","cash","dps"})
            rate.add(!base.contains(key)||!base.at(key).is_number());
    };
    size_t unknown_refs=0;
    auto citations=[&](const json& row){
        for(const auto& ref:list(row,"refs")){
            if(ref.contains("invalid")&&ref.at("invalid").is_boolean())wrong.add(ref.at("invalid")==true);
            else ++unknown_refs;
        }
    };
    std::map<string,const json*> analyses;
    std::set<string> snapshots;
    size_t valid=0,plans=0;
    for(const auto& ai:list(state,"fiscal_ai")){
        if(ai.value("code","")!=code||ai.value("mode","")!="live")continue;
        snapshots.insert(ai.at("snapshot_id").get<string>());
        if(ai.at("purpose")=="plan"){++plans;continue;}
        analyses.emplace(ai.at("id").get<string>(),&ai);
        valid+=ai.value("valid",false);
        missing(list(ai,"forecast"),ai_missing);
        for(const auto& suggestion:list(ai,"suggestions"))citations(suggestion);
        citations(list(ai,"pe"));
    }
    for(const auto& run:list(state,"fiscal_ai_runs"))
        if(run.value("code","")==code)snapshots.insert(run.at("snapshot_id").get<string>());

    auto timestamp=[](const string& t){
        using namespace std::chrono;
        auto date=year{std::stoi(t.substr(0,4))}/unsigned(std::stoi(t.substr(5,2)))/unsigned(std::stoi(t.substr(8,2)));
        return sys_days{date}+hours{std::stoi(t.substr(11,2))}+minutes{std::stoi(t.substr(14,2))}+seconds{std::stoi(t.substr(17,2))};
    };
    size_t confirmed=0,timed=0;
    double elapsed=0;
    std::set<string> reviewed;
    for(const auto& v:list(state,"fiscal_versions")){
        if(v.at("code")!=code)continue;
        ++confirmed;
        missing(v.at("result"),confirmed_missing);
        const auto id=v.at("draft").value("ai_id","");
        if(!analyses.contains(id))continue;
        const auto& ai=*analyses.at(id);
        // Count the first confirmation of this original. Copying a version or
        // revisiting the same advice must not multiply review time or edits.
        if(ai.at("snapshot_id")!=v.at("snapshot_id")||!reviewed.insert(id).second)continue;
        const auto start=ai.value("saved_at",""),end=v.value("saved_at","");
        if(start.size()==19&&end.size()==19&&published(start)&&published(end)){
            auto duration=timestamp(end)-timestamp(start);
            if(duration.count()>=0){elapsed+=double(duration.count());++timed;}
        }
        const auto& review=v.at("review");
        for(const auto& s:list(ai,"suggestions")){
            if(s.at("status")!="valid")continue;
            auto key=s.at("scenario").get<string>()+"."+s.at("field").get<string>();
            if(!review.contains(key))continue;
            const auto& decision=review.at(key);
            auto action=decision.at("action");
            if((action=="adopt"||action=="edit")&&decision.contains("final")&&decision.at("final").is_number())
                edited.add(action=="edit");
        }
    }

    // The shared ledger uses micro-yuan. Frozen answers have the amount at
    // response time, which may since have changed during reconciliation.
    json fees=json::array();
    size_t settled=0,estimated=0,pending=0;
    double charged=0;
    for(const auto& r:list(state,"requests")){
        if(!r.contains("snapshot_id")||r.value("mode","")!="live")continue;
        if(r.contains("code")?r.at("code")!=code:!snapshots.contains(r.at("snapshot_id").get<string>()))continue;
        const auto status=r.value("status","");
        const auto amount=number(r,"charged",1e6);
        if(status=="settled"&&amount.is_number()){++settled;charged+=amount.get<double>();}
        else if(status=="estimated"&&amount.is_number())++estimated;
        else ++pending;
        fees.push_back({{"time",r.value("time","")},{"purpose",r.at("purpose")},{"status",status},
                        {"amount",status=="pending"?json(nullptr):amount}});
    }
    return {{"plans",plans},{"analyses",analyses.size()},{"valid",valid},{"confirmed",confirmed},
            {"bad_refs",wrong.report()},{"unknown_refs",unknown_refs},{"ai_missing",ai_missing.report()},
            {"confirmed_missing",confirmed_missing.report()},{"edited",edited.report()},
            {"reviewed",reviewed.size()},{"timed",timed},{"mean_seconds",timed?json(elapsed/timed):json(nullptr)},
            {"fees",std::move(fees)},{"settled",settled},{"estimated",estimated},{"pending",pending},
            {"mean_cost",settled?json(charged/settled):json(nullptr)}};
}
}
