#include "research/fiscal_ai.hpp"
#include "research/service.hpp"
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using J=cs::json;
using std::string;
namespace fs=std::filesystem;
static void check(bool ok,const char* why){
    if(!ok)throw std::runtime_error(why);
}

int main()try{
#ifdef _WIN32
    _putenv_s("CS_DEEPSEEK_KEY","");
    _putenv_s("CS_TUSHARE_TOKEN","");
#else
    unsetenv("CS_DEEPSEEK_KEY");
    unsetenv("CS_TUSHARE_TOKEN");
#endif
    auto dir=fs::temp_directory_path()/("cs-fiscal-"+cs::random_token().substr(0,16));
    check(fs::create_directory(dir),"test isolation");
    struct Cleanup{
        fs::path dir;
        ~Cleanup(){std::error_code ec;fs::remove_all(dir,ec);}
    } cleanup{dir};

    J ctx={{"code","600900"},{"name","合成水电"},{"period","2026-09-30"},{"date","2026-10-30"},
           {"target_year",2026},{"release_id","fixture"},{"snapshot_id","fixture-q3"},
           {"actual",{{"profit",900}}},{"notes","private-note"},{"close",9999.99}};
    auto add=[&](string id,string group,string text,string status="verified"){
        ctx["cards"].push_back({{"id",id},{"title",id},{"body",text},{"source","合成公告"},{"group",group},
            {"status",status},{"pub","2026-10-29"},{"period","2026-09-30"},{"reason","private-reason"}});
    };
    add("report","filings","前三季度累计营业收入60亿元，归母净利润8亿元。");
    ctx["cards"][0]["values"]={{"revenue",60},{"profit",8},{"net_profit",9}};
    add("pe_history","reference","历史滚动 PE 中位数为 10 倍。");
    add("hidden","reference","private-unselected");
    add("notes","notes","private-note");
    add("key","reference","private-key-first");
    add("doc","reference","手动选段未核实","pending");
    J state=J::object(),reply,wire,reservation;
    int calls=0;
    bool timeout=false;
    // Every live-mode exercise is injected at the fixed-host boundary. No
    // branch in this test may transmit data even on a configured workstation.
    cs::ProviderCall offline=[&](const string& path,const J& payload)->J{
        ++calls;
        check(path=="chat/completions"&&payload.at("model")=="deepseek-flash","fixed provider");
        check(reservation==state.at("requests").back()&&reservation.at("status")=="pending","reserve before send");
        check(payload.dump().find("private-")==string::npos,"unselected text or credentials transmitted");
        wire=payload;
        if(timeout)throw std::runtime_error("private-transport-message");
        return {{"usage",{{"prompt_tokens",400},{"completion_tokens",100}}},
            {"choices",J::array({{{"message",{{"content",reply.is_string()?reply.get<string>():reply.dump()}}}}})}};
    };
    auto save_key=[&](string key){
        cs::integrations(dir,{{"provider","deepseek"},{"action","save"},{"key",key}},offline);
    };
    save_key("private-key-first");
    auto api=[&](const string& action,const J& body=J::object()){
        auto result=cs::fiscal_ai(state,action,body,ctx,dir.string(),[&]{
            reservation=state.at("requests").back();
        },offline);
        check(result.dump().find("private-")==string::npos,"secret reflected to browser");
        return result;
    };
    auto budget=[&](string method="GET",const J& body=J::object()){
        return cs::research(state,method,method=="POST"?"/budget/reconcile":"/budget",body,dir.string(),{},nullptr,offline);
    };
    const J selected=J::array({"report","pe_history"});
    const J options={{"purpose","analysis"},{"method","margin"},{"mode","live"},{"card_ids",selected}};
    auto preview=[&](J extra=J::object()){
        J body=options;
        body.update(extra);
        return api("preview",body);
    };
    auto send=[&](const J& p,string id,J extra=J::object()){
        J body={{"confirmed",true},{"request_id",id},{"fingerprint",p.at("fingerprint")}};
        body.update(extra);
        return api("send",body);
    };
    auto local=api("checklist");
    check(local.at("skill_id")=="hydro"&&local.at("items")[0].at("known")==J::array({"report"})&&
          local.dump().find("来水")!=string::npos&&calls==0,"local industry checklist");
    for(auto id:{"notes","key","unknown"})
        check(preview({{"card_ids",J::array({id})}}).contains("error"),"reject private, secret or unknown card");
    auto p=preview({{"notes","private-note"},{"api_key","private-key-first"}});
    check(p.at("estimate")>0&&p.at("prompt").get<string>().find("9999.99")==string::npos,"no current-price inference");
    check(send(p,"no",{{"confirmed",false}}).contains("error")&&send(p,"no").contains("error"),"refusal consumed");
    p=preview();
    check(api("cancel",{{"fingerprint",p.at("fingerprint")}}).at("cancelled")&&send(p,"cancel").contains("error"),"cancel");
    p=preview();
    preview({{"purpose","plan"}});
    check(send(p,"other-purpose").contains("error"),"new purpose requires fresh preview");
    p=preview();
    ctx["snapshot_id"]="other";
    check(send(p,"changed").contains("error"),"snapshot mismatch");
    ctx["snapshot_id"]="fixture-q3";
    check(send(p,"changed").contains("error"),"old authorization no longer usable");
    p=preview();
    ctx["cards"][0]["body"]="changed";
    check(send(p,"different-text").contains("error"),"evidence rechecked on send");
    ctx["cards"][0]["body"]="前三季度累计营业收入60亿元，归母净利润8亿元。";
    check(send(preview(),"model",{{"model","unreviewed"}}).contains("error"),"changed model");
    check(send(preview(),"cards",{{"card_ids",J::array()}}).contains("error"),"changed scope");
    p=preview();
    save_key("private-key-second");
    check(send(p,"credentials").contains("error"),"changed credentials");
    budget("PUT",{{"limit",0}});
    p=preview();
    check(send(p,"budget").contains("error"),"insufficient budget");
    budget("PUT",{{"limit",20}});
    check(send(p,"budget").contains("error")&&calls==0,"budget recovery requires new confirmation");
    auto mock=send(preview({{"mode","mock"}}),"teaching");
    check(mock.at("mode")=="mock"&&!mock.at("first_valid").get<bool>()&&mock.at("charged")==0&&
        mock.at("forecast").at("scenarios").at("base").at("eps")==1.04&&calls==0,"isolated synthetic preview");
    auto industry=send(preview({{"mode","mock"},{"method","industry"},{"industry_mode",2}}),"hydro");
    check(industry.at("forecast").at("scenarios").at("base").at("operations").at("inflow")==640,"industry schema");

    timeout=true;
    p=preview();
    check(send(p,"timeout").contains("error")&&calls==1&&budget().at("reserved")>0,"timeout keeps reservation");
    state=J::parse(state.dump());
    check(send(p,"timeout").contains("error")&&preview().contains("error")&&calls==1,"restart cannot resend pending request");
    timeout=false;
    check(budget("POST",{{"request_id","timeout"},{"actual",0}}).at("pending").empty(),"shared reconciliation");
    check(send(p,"timeout-retry").contains("error"),"reconciliation does not renew confirmation");
    reply={{"code","600900"},{"target_year",2026},{"period","2026-09-30"},{"analysis","合成样例"},
           {"items",J::array({{{"key","water"},{"source","https://untrusted.invalid"},{"command","untrusted"}},
                              {{"key","untrusted"}}})}};
    p=preview({{"purpose","plan"},{"excluded",J::array({"power"})}});
    check(p.at("prompt").get<string>().find("实际售电量")==string::npos,"cancel individual search item");
    auto plan=send(p,"plan");
    check(plan.at("items").size()==1&&plan.dump().find("untrusted")==string::npos&&
          plan.at("suggestions").empty()&&!plan.at("first_valid").get<bool>(),"fixed-source plan is not an analysis");
    check(wire.at("messages")[0].at("content")==p.at("prompt")&&calls==2,"exact preview sent once");
    reply="not JSON";
    check(!send(preview(),"malformed").at("valid").get<bool>(),"broken response retained for review");

    auto ref=[](string id,string quote){return J::array({{{"id",id},{"quote",quote}}});};
    auto suggestion=[&](string key,string unit,double value,bool full=false){
        return J{{"field",key},{"scenario","base"},{"unit",unit},{"value",value},
            {"period",full?"2026-01-01/2026-12-31":"2026-10-01/2026-12-31"},
            {"reason","教学外推"},{"counter","成本可能上涨"},{"invalid_if","新一期报告披露"},
            {"refs",ref("report","归母净利润8亿元")}};
    };
    const J valid={{"code","600900"},{"target_year",2026},{"period","2026-09-30"},{"analysis","离线验证"},
        {"suggestions",J::array({suggestion("revenue","亿元",20),suggestion("parent_margin","%",12),
            suggestion("shares_yi","亿股",10,true),suggestion("preference","亿元",0,true)})},
        {"pe",{{"low",9},{"base",10},{"high",12},{"basis","forward"},{"method","fundamentals"},
               {"history","历史中位数 10"},{"peers","合成同业样本"},{"quality","现金覆盖"},{"cycle","中段"},
               {"deviation","靠近中位数"},{"differences","滚动数据仅供参照"},{"reason","教学"},
               {"refs",ref("pe_history","历史滚动 PE 中位数为 10 倍")}}},
        {"totals",{{"base",{{"profit",10.4},{"eps",1.04}}}}}};
    reply=valid;
    reply["target_year"]=2027;
    auto wrong=send(preview(),"year");
    check(!wrong.at("valid").get<bool>()&&wrong.at("suggestions")[0].at("status")=="invalid","wrong year");
    reply=valid;
    reply["code"]="601600";
    check(send(preview(),"symbol").at("pe").at("status")=="invalid","wrong security");
    reply=valid;
    auto& rows=reply.at("suggestions");
    rows[0]["refs"]=ref("hidden","not selected");
    rows[1]["refs"]=ref("report","虚构的原文");
    rows[2]["unit"]="万股";
    rows.push_back(suggestion("net_margin","%",13));
    rows[4]["period"]="2026-01-01/2026-12-31";
    rows.push_back(suggestion("dividend_total","亿元",2,true));
    rows[5]["refs"]=J::array();
    rows.push_back(suggestion("capex","亿元",1,true));
    rows[6]["refs"]=ref("doc","手动选段未核实");
    rows.push_back(suggestion("operating_cash","亿元",1,true));
    rows[7]["value"]=nullptr;
    rows[7]["reason"]="";
    rows.push_back(suggestion("debt_due","亿元",1,true));
    rows[8]["value"]=nullptr;
    rows.push_back(suggestion("safety_pct","%",1,true));
    reply["pe"]["low"]=13;
    auto audit=send(preview({{"card_ids",J::array({"report","pe_history","doc"})}}),"audit");
    const auto& checked=audit.at("suggestions");
    check(checked[0].at("refs")[0].at("invalid")==true&&checked[1].at("refs")[0].at("invalid")==true&&
          checked[3].at("refs")[0].at("invalid")==false,"count citation errors separately");
    for(int i:{0,1,2,4,7,9})check(checked.at(i).at("status")=="invalid","per-field citation, unit, range or reason");
    check(checked[3].at("status")=="valid"&&checked[5].at("status")=="review"&&checked[6].at("status")=="review"&&
          checked[8].at("status")=="missing"&&audit.at("pe").at("status")=="invalid","partial adoption and missing values");
    reply=valid;
    reply["pe"]["base"]=15;
    check(send(preview(),"outside").at("pe").at("status")=="invalid","PE outside interval");
    reply=valid;
    reply["pe"]["basis"]="rolling";
    check(send(preview(),"ttm").at("pe").at("status")=="invalid","rolling is not forward PE");
    reply=valid;
    reply["pe"]["method"]="current_price_over_eps";
    check(send(preview(),"reverse").at("pe").at("status")=="invalid","reject price inversion");
    reply=valid;
    reply["totals"]["base"]["eps"]=4;
    auto math=send(preview(),"arithmetic");
    check(!math.at("valid").get<bool>()&&math.at("errors").dump().find("base.eps")!=string::npos,"arithmetic located");
    reply=valid;
    p=preview();
    auto first=send(p,"original");
    const auto count=calls;
    check(first.at("first_valid")==true&&first.at("valid")==true&&first.at("pe").at("status")=="valid"&&
          first.at("forecast").at("scenarios").at("base").at("profit")==10.4&&first.at("charged")==0.0016,
          "first valid live-mode fixture and model-only recomputation");
    check(send(p,"original")==first&&calls==count&&send(p,"another").contains("error"),"idempotency");
    reply["pe"]={{"low",nullptr},{"base",nullptr},{"high",nullptr},{"reason","可比样本不足"}};
    auto later=send(preview(),"later");
    check(!later.at("first_valid").get<bool>()&&later.at("valid")==true&&later.at("pe").at("status")=="missing",
          "no cherry-picking and explicit abstention");
    state=J::parse(state.dump());
    auto history=api("history").at("runs");
    check(history[0]==later&&history[1]==first&&calls==count+1,"read-only local replay");
    budget("POST",{{"request_id","original"},{"actual",0.002}});
    check(state.at("fiscal_ai").at("original").at("charged")==0.002&&state.at("runs").empty(),
          "billed amount reconciled without mixing legacy projects");
    ctx["snapshot_id"]="next";
    check(api("history").at("runs").empty(),"snapshot isolation");
    std::cout<<"Fiscal checklist, consent, ledger, evidence, PE and replay checks passed offline\n";
    return 0;
}catch(const std::exception& e){
    std::cerr<<e.what()<<'\n';
    return 1;
}
