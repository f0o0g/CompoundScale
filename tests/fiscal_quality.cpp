#include "research/fiscal_quality.hpp"
#include <stdexcept>

using cs::json;
using cs::fiscal_impl::quality;
static void check(bool ok,const char* reason){
    if(!ok)throw std::runtime_error(reason);
}

int main(){
    json state=json::object();
    auto none=quality(state,"600900");
    check(none.at("mean_cost").is_null()&&none.at("mean_seconds").is_null()&&
          none.at("edited").at("pct").is_null(),"unknown denominators must remain empty");

    json forecast={{"scenarios",{{"base",{{"revenue",120},{"profit",0},{"eps",0},{"cash",nullptr}}}}}};
    json ai={{"id","private-id"},{"code","600900"},{"snapshot_id","s1"},{"purpose","analysis"},
             {"mode","live"},{"saved_at","2026-10-30 23:59:30"},{"valid",false},{"forecast",forecast},
             {"pe",{{"refs",json::array({{{"invalid",true},{"quote","private-quote"}}})}}}};
    ai["suggestions"]=json::array({
        {{"scenario","base"},{"field","revenue"},{"status","valid"},{"refs",json::array({{{"invalid",false}}})}},
        {{"scenario","base"},{"field","preference"},{"status","valid"},{"refs",json::array({{{"id","old"}}})}},
        {{"scenario","base"},{"field","capex"},{"status","invalid"}}
    });
    state["fiscal_ai"]["private-id"]=ai;
    state["fiscal_ai"]["teaching"]={{"code","600900"},{"mode","mock"}};
    state["fiscal_ai"]["other"]={{"code","601600"},{"mode","live"}};
    state["fiscal_ai"]["plan"]={{"code","600900"},{"snapshot_id","s1"},{"mode","live"},{"purpose","plan"}};
    json version={{"code","600900"},{"draft",{{"ai_id","private-id"}}},{"snapshot_id","s1"},
                  {"saved_at","2026-10-31 00:01:30"},{"result",forecast}};
    version["review"]={{"base.revenue",{{"action","edit"},{"final",118},{"reason","private-note"}}},
                       {"base.preference",{{"action","adopt"},{"final",0}}},
                       {"base.capex",{{"action","edit"},{"final",5}}}};
    state["fiscal_versions"]=json::array({version,version,{{"code","601600"}}});
    state["requests"]=json::array({
        {{"mode","live"},{"purpose","analysis"},{"snapshot_id","s1"},{"status","settled"},{"charged",12000},
         {"preview","private-prompt"}},
        {{"mode","live"},{"purpose","analysis"},{"snapshot_id","s1"},{"status","estimated"},{"charged",38000}},
        {{"mode","live"},{"purpose","plan"},{"code","600900"},{"snapshot_id","s2"},{"status","pending"},{"reserved",58000}},
        {{"mode","live"},{"snapshot_id","s3"},{"code","601600"},{"status","settled"},{"charged",99999}},
        {{"mode","mock"},{"snapshot_id","s1"},{"status","mock"}},
        {{"mode","live"},{"status","settled"},{"charged",12345}}
    });
    auto q=quality(state,"600900");
    check(q.at("analyses")==1&&q.at("plans")==1&&q.at("valid")==0,"isolate live operations by stock");
    check(q.at("bad_refs").at("pct")==50&&q.at("unknown_refs")==1,"PE and field references");
    check(q.at("ai_missing").at("pct")==62.5&&q.at("confirmed_missing").at("count")==10,"null differs from zero");
    check(q.at("edited").at("pct")==50&&q.at("edited").at("total")==2&&q.at("reviewed")==1,"first review only");
    check(q.at("mean_seconds")==120&&q.at("timed")==1,"review interval across midnight");
    check(q.at("fees").size()==3&&q.at("mean_cost")==.012&&q.at("fees")[2].at("amount").is_null()&&
          q.at("estimated")==1&&q.at("pending")==1,"shared ledger separates charge, estimate and pending");
    check(q.dump().find("private-")==std::string::npos,"report cannot echo private material");
    state["fiscal_ai"]["private-id"]["saved_at"]="2026-10-30";
    state["requests"][0]["charged"]=0;
    q=quality(state,"600900");
    check(q.at("mean_seconds").is_null()&&q.at("mean_cost")==0,"inexact times excluded, settled zero retained");
}
