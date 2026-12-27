#include "research/service.hpp"
#include "platform.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

using J=nlohmann::json;
using std::string;
namespace fs=std::filesystem;

static void check(bool ok,const char* reason){
    if(!ok)throw std::runtime_error(reason);
}
static bool near(double a,double b){return std::abs(a-b)<1e-8;}

// Always retain the chosen candidate index. A document and the market
// snapshot may offer different figures for the same field.
static J select(const J& draft,const J& wanted){
    J inputs=J::object();
    const auto& items=draft.at("items");
    for(const auto& [name,value]:wanted.items()){
        for(size_t i=0;i<items.size();++i){
            if(items[i].at("field")==name&&near(items[i].at("value"),value)){
                inputs[name]={{"value",value},{"index",i}};
                break;
            }
        }
        if(!inputs.contains(name))throw std::runtime_error("missing extracted value for "+name);
    }
    return inputs;
}

int main() try {
    const auto dir=fs::temp_directory_path()/("cs-stat-"+cs::random_token().substr(0,16));
    check(fs::create_directory(dir),"isolated statistics directory");
    struct Scratch {
        fs::path dir;
        ~Scratch(){std::error_code ec;fs::remove_all(dir,ec);}
    } cleanup{dir};
    J state=J::object();
    const string path="/research/statistics",code="600900",day="2026-10-30";
    const J market={{"code",code},{"name","样本一"},{"release_id","test-1"},{"date",day},
                    {"price",15},{"shares",100},{"shares_date","2026-03-01"}};
    // Only local text documents and mock research, never an external API.
    auto call=[&](const string& route,const J& body,const string& method="POST",const J& context=nullptr){
        return cs::research(state,method,route,body,dir.string(),{},context);
    };
    auto read=[&](){return call(path,{{"code",code}},"GET");};
    auto document=[&](string filename,string text){
        const auto doc=call("/documents",{{"filename",filename},{"content",text}});
        check(doc.at("status")=="ready","text extraction");
        return doc.at("id").get<string>();
    };
    auto extract=[&](string source,string id,string period="2025-12-31"){
        return call(path,{{"action","extract"},{"code",code},{"date",day},{"period",period},
                          {"source",source},{"id",id},{"unit","元"}}, "POST",market);
    };
    auto save=[&](const J& draft,const J& inputs,bool confirmed=true){
        return call(path,{{"action","save"},{"code",code},{"id",draft.at("id")},{"confirmed",confirmed},
            {"inputs",inputs},{"kind","reported"},{"note","人工核对"}});
    };
    check(read().at("records").empty()&&read().at("draft").is_null(),"empty archive");
    const auto report=document("合并年报.txt",
        "证券代码 600900\n单位 万元\n营业总收入 5,000,000\n归属于母公司股东的净利润 3,000 百万元\n"
        "合并净利润 400,000\n资产总计 1,500 亿元\n负债合计 750 亿元\n归母净资产 600 亿元\n"
        "经营活动产生的现金流量净额 （200,000）\n总股本 8,000,000,000 股\n每10股派发现金红利 6 元\n"
        "净利润同比增长 30%\n扣非归母净利润 999 亿元\n");
    const auto foreign=document("其他公司.txt","股票代码 601600\n营业收入 888 亿元");
    check(extract("report",foreign).contains("error"),"foreign document rejected");
    check(extract("report",report,"2026-06-01").contains("error"),"not quarter end");
    check(extract("report",report,"2026-12-31").contains("error"),"no future actuals");
    auto annual=extract("report",report);
    check(annual.at("kind")=="reported"&&annual.at("source_id")==report&&annual.at("matched")==9,"annual report candidate set");
    check(read().at("draft")==annual&&read().at("records").empty(),"no automatic approval");
    auto inputs=select(annual,{{"revenue",500},{"parent",30},{"total",40},{"assets",1500},{"liabilities",750},
                              {"equity",600},{"cashflow",-20},{"shares",80},{"dps",.6},{"price",15}});
    check(save(annual,inputs,false).contains("error"),"explicit approval required");
    auto swapped=inputs;
    swapped["parent"]["index"]=inputs.at("total").at("index");
    check(save(annual,swapped).contains("error"),"wrong evidence field rejected");
    swapped["parent"]["index"]=9000;
    check(save(annual,swapped).contains("error"),"invalid source index rejected");
    swapped=inputs;
    swapped["shares"]["value"]=0;
    check(save(annual,swapped).contains("error"),"invalid shares rejected");
    check(read().at("draft")==annual,"failed review preserves draft");
    inputs["shares"]=select(annual,{{"shares",100}}).at("shares");
    inputs["revenue"]["value"]=400;
    const auto record=save(annual,inputs);
    check(record.at("release_id")=="test-1"&&record.at("evidence").at("revenue").at("edited")==true&&
          record.at("evidence").at("shares").at("edited")==false,"review preserves provenance and human revisions");
    const auto& metrics=record.at("metrics");
    check(metrics.at("cap")==1500&&metrics.at("pe")==50&&metrics.at("pb")==2.5&&near(metrics.at("yield"),4),"annual valuation");
    check(near(metrics.at("eps"),.3)&&metrics.at("bps")==6&&metrics.at("debt")==50&&
          metrics.at("margin")==10&&metrics.at("conversion")==-50,"parent EPS and consolidated ratios");
    check(save(annual,inputs).contains("error")&&read().at("records")==J::array({record}),"no repeated approval");
    check(call(path,{{"code","601600"}},"GET").at("records").empty(),"archive scoped to stock");

    auto interim=document("半年报.md","公司代码 600900\n归母净利润 −2 千元\n净利润 250,000,000 元\n总股本 120,000 万股\n");
    auto stale=extract("report",interim,"2026-06-30");
    auto quarter=extract("report",interim,"2026-06-30");
    auto selected=select(quarter,{{"parent",-.00002},{"total",2.5},{"shares",12},{"price",15}});
    selected["dps"]={{"value",.6}};
    check(save(stale,selected).contains("error"),"superseded draft cannot be approved");
    const auto half=save(quarter,selected);
    check(half.at("metrics").at("eps")<0&&half.at("evidence").at("dps").at("edited")==true,"signed earnings and manual entry");
    check(!half.at("metrics").contains("pe")&&!half.at("metrics").contains("yield"),"no interim annualization");
    auto estimate=document("估算.txt","证券代码 600900\n预测归母净利润 8 亿元\n");
    check(extract("report",estimate).at("kind")=="estimate","predicted values stay estimates");
    auto exported=document("项目.json",R"({"code":"600900","ytd_parent":300000000,"ytd_total":400000000})");
    auto imported=extract("export",exported);
    check(imported.at("kind")=="estimate"&&select(imported,{{"parent",3},{"total",4}}).size()==2,"external project values");
    auto csv=document("表格.csv","单位,亿元\n营业收入,100,200\n合并净利润,,50\n归母净利润,\"1,250\",300\n");
    auto paired=extract("report",csv);
    check(paired.at("matched")==2&&select(paired,{{"revenue",100},{"parent",1250}}).size()==2,
        "preserve quoted thousands, reject missing current values and ignore prior period");

    // Reuse one run for three revisions so selecting by run or latest result
    // would produce the wrong figures for the middle request.
    auto create=[&](string symbol){
        auto run=call("/research",{{"code",symbol},{"year",2026},{"cutoff",day},{"quarters",3},
                                    {"skill_id",symbol==code?"hydro":"aluminum"}});
        return "/research/"+run.at("id").get<string>();
    };
    auto simulate=[&](const string& route,const string& id,int power){
        const auto preview=call(route+"/preview",{{"mode","mock"}});
        const auto result=call(route+"/send",{{"request_id",id},{"fingerprint",preview.at("fingerprint")},{"confirmed",true}});
        check(result.at("mode")=="mock","only offline mock calculations");
        if(power){
            auto assumptions=result.at("assumptions");
            assumptions["power"]=power;
            auto revision=call(route+"/calculate",{{"confirmed",true},{"inputs",assumptions}});
            check(revision.at("request_id")==id,"calculation linked to request");
        }
    };
    simulate(create("601600"),"foreign",0);
    const auto project=create(code);
    simulate(project,"first",200);
    simulate(project,"middle",300);
    simulate(project,"last",400);
    check(read().at("projects").size()==3,"only current stock projects");
    check(extract("project","foreign").contains("error"),"foreign project rejected");
    check(extract("project","missing").contains("error"),"unknown project rejected");
    auto prediction=extract("project","middle","2026-12-31");
    check(prediction.at("matched")==2&&prediction.at("mode")=="mock"&&prediction.at("source_id")=="middle","specific project version");
    auto predicted=save(prediction,select(prediction,{{"parent",132},{"total",140}}));
    check(predicted.at("kind")=="estimate"&&predicted.at("mode")=="mock","mock cannot be promoted to reported");
    const auto cumulative=extract("project","middle","2026-09-30");
    auto ytd=save(cumulative,select(cumulative,{{"parent",84},{"total",90},{"shares",100},{"price",15}}));
    check(ytd.at("metrics").at("cap")==1500&&!ytd.at("metrics").contains("pe"),"no PE even for profitable quarter");
    auto wrongPeriod=extract("project","middle","2026-03-31");
    check(wrongPeriod.at("matched")==0,"no cumulative figures from another period");
    check(call(path,{{"code",code},{"action","discard"},{"id",wrongPeriod.at("id")}}).at("deleted")==true,"discard draft");
    check(read().at("records").size()==4&&read().at("draft").is_null(),"separate durable records");
    check(call(path,{{"code","601600"},{"action","delete"},{"id",record.at("id")}}).contains("error"),"no cross-stock deletion");
    check(call(path,{{"code",code},{"action","delete"},{"id",record.at("id")}}).at("deleted")==true,"delete by stock and record");
    check(read().at("records").size()==3,"unrelated records retained");
    // Exercise the billable flow through an injected, local-only transport.
    const string secret="offline-only-test";
    cs::integrations(dir,{{"action","save"},{"provider","deepseek"},{"key",secret}});
    const auto live=create(code);
    const auto selectedDoc=J::array({{{"id",report},{"indices",J::array({2})}}});
    const J request={{"mode","live"},{"selections",selectedDoc}};
    const auto old=call(live+"/preview",request);
    cs::integrations(dir,{{"action","save"},{"provider","deepseek"},{"key",secret+"2"}});
    int sent=0;
    cs::ProviderCall fake=[&](const string& api,const J& packet)->J{
        ++sent;
        check(api=="chat/completions"&&packet.at("model")=="deepseek-flash","model and endpoint");
        check(packet.dump().find("营业总收入")!=string::npos&&packet.dump().find("合并净利润 400,000")==string::npos,"only selected excerpt");
        J fact={{"period","2025-12-31"},{"field","revenue"},{"value",500},{"quote","营业总收入 5,000,000"}};
        J invalid=fact;invalid["quote"]="捏造的数字 42";
        J answer={{"analysis","核对原文"},{"statistics",J::array({fact,invalid})}};
        return {{"usage",{{"prompt_tokens",200},{"completion_tokens",40}}},
                {"choices",J::array({{{"message",{{"content",answer.dump()}}}}})}};
    };
    auto send=[&](const J& p,bool confirmed){
        J data={{"confirmed",confirmed},{"request_id","live-test"},{"fingerprint",p.at("fingerprint")}};
        return cs::research(state,"POST",live+"/send",data,dir.string(),[]{},nullptr,fake);
    };
    check(send(old,true).contains("error")&&sent==0,"changed credentials invalidate preview");
    const auto current=call(live+"/preview",request);
    check(send(current,false).contains("error")&&sent==0,"explicit send consent");
    auto answer=send(current,true);
    check(answer.at("statistics").size()==1&&send(current,true)==answer&&sent==1,"unmatched quotes ignored, send once");
    const auto fromProject=extract("project","live-test");
    check(fromProject.at("mode")=="live"&&fromProject.at("matched")==1&&
        select(fromProject,{{"revenue",500}}).size()==1&&sent==1,"reuse statistics without another call");
    check(state.dump().find(secret)==string::npos,"no API key in user state");
    return 0;
}catch(const std::exception& e){
    std::cerr<<e.what()<<"\n";
    return 1;
}
