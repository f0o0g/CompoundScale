#include "research/integrations.hpp"
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using J=nlohmann::json;
using std::string;
namespace fs=std::filesystem;

static void check(bool ok,const char* reason){
    if(!ok)throw std::runtime_error(reason);
}
static void rejected(auto operation){
    try{operation();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("invalid request accepted");
}
static void environment(const char* name,const char* value){
#ifdef _WIN32
    check(_putenv_s(name,value)==0,"set process environment");
#else
    check(setenv(name,value,1)==0,"set process environment");
#endif
}
static J table(J columns,J rows){
    return {{"code",0},{"data",{{"fields",columns},{"items",rows}}}};
}

int main() try {
    environment("CS_DEEPSEEK_KEY","");
    environment("CS_TUSHARE_TOKEN","");
    const auto dir=fs::temp_directory_path()/("cs-api-"+cs::random_token().substr(0,16));
    check(fs::create_directory(dir),"isolated test directory");
    struct Scratch {
        fs::path dir;
        ~Scratch(){std::error_code ec;fs::remove_all(dir,ec);}
    } cleanup{dir};

    // Supply a fake transport even to configuration operations, so a regression
    // cannot contact any external service during the test.
    J calls=J::array(),replies=J::object();
    const cs::ProviderCall offline=[&](const string& name,const J& body){
        calls.push_back({{"name",name},{"body",body}});
        if(!replies.contains(name))throw std::runtime_error("private-fixture-transport-error");
        return replies.at(name);
    };
    auto redacted=[](const J& data){
        check(data.dump().find("private-fixture")==string::npos,"credential or provider error exposed");
    };
    auto settings=[&](const J& body=J::object()){
        auto response=cs::integrations(dir,body,offline);
        redacted(response);
        return response;
    };
    auto lookup=[&](string code="601600",string day="2026-10-30",string period="2026-09-30"){
        auto response=cs::tushare_lookup(dir,code,day,period,offline);
        redacted(response);
        return response;
    };
    const J testModel={{"provider","deepseek"},{"action","test"}};
    const J testData={{"provider","tushare"},{"action","test"}};
    const J enable={{"provider","tushare"},{"action","save"},{"enabled",true}};
    const J clearModel={{"provider","deepseek"},{"action","clear"}};
    const J clearData={{"provider","tushare"},{"action","clear"}};
    const auto initial=settings();
    check(initial.at("deepseek").at("configured")==false&&initial.at("tushare").at("enabled")==false,"opt-in only");
    rejected([&]{settings(testModel);});
    rejected([&]{settings(enable);});
    rejected([&]{settings({{"provider","unknown"},{"action","test"}});});
    rejected([&]{settings({{"provider","deepseek"},{"action","save"},{"key","invalid\nkey"}});});
    const string token="private-fixture-data";
    const J saveData={{"provider","tushare"},{"action","save"},{"key",token}};
    settings({{"provider","deepseek"},{"action","save"},{"key","private-fixture-model"}});
    auto first=cs::credentials(dir,"deepseek");
    check(first.source=="file"&&!first.revision.empty(),"assigned private revision");
    auto status=settings(saveData);
    check(status.at("tushare").at("configured")==true&&status.at("tushare").at("enabled")==false,"saving token does not enable queries");
    rejected([&]{lookup();});
    check(calls.empty(),"status, changes and unauthorized calls stay offline");
#ifndef _WIN32
    auto shared=fs::perms::group_all|fs::perms::others_all;
    check((fs::status(dir).permissions()&shared)==fs::perms::none,"private directory is owner-only");
#endif

    const string model=status.at("deepseek").at("model");
    replies["models"]={{"data",J::array({J{{"id","other"}},J{{"id",model}}})}};
    check(settings(testModel).at("test").at("ok")==true,"configured model found");
    check(calls.size()==1&&calls[0]["name"]=="models"&&calls[0]["body"].empty(),"test requests only models");
    replies["models"]["data"].erase(1);
    check(settings(testModel).at("test").at("ok")==false,"missing model");
    replies.erase("models");
    check(settings(testModel).at("test").at("ok")==false,"transport failure");
    settings({{"provider","deepseek"},{"action","save"},{"key","private-fixture-updated"}});
    check(cs::credentials(dir,"deepseek").revision!=first.revision,"replacing a key changes revision");

    calls.clear();
    replies["daily"]=table({"ts_code","trade_date","close"},{{"600900.SH","20261030",21.75}});
    replies["income"]={{"code",-2001},{"msg","private-fixture-upstream-denied"}};
    check(settings(testData).at("test").at("ok")==false,"partial permissions reported");
    replies["income"]=table({"ts_code","end_date","n_income_attr_p"},{{"600900.SH","20260930",0}});
    check(settings(testData).at("test").at("ok")==true,"test both endpoints without enabling");
    check(calls.size()==4&&!cs::credentials(dir,"tushare").enabled,"test has no enable side effects");
    redacted(calls);
    calls.clear();
    settings(enable);
    check(cs::credentials(dir,"tushare").key==token,"toggle retains credential");
    rejected([&]{lookup("000001");});
    rejected([&]{lookup("601600","2026-02-29");});
    rejected([&]{lookup("601600","2026-09-30");});
    check(calls.empty(),"invalid lookups rejected before transport");

    // Deliberately reorder fields and mix unrelated securities, dates, revisions
    // and report types. Only information known before the requested close applies.
    replies["daily"]=table({"close","ts_code","trade_date"},{
        {900,"600900.SH","20261030"},{800,"601600.SH","20261029"},{8.25,"601600.SH","20261030"}});
    replies["income"]=table({"ts_code","end_date","report_type","ann_date","f_ann_date","n_income_attr_p","revenue","n_income"},{
        {"601600.SH","20260930","1","20261029","20261030",1,1,1},
        {"601600.SH","20260930","1","20261031","20261027",2,2,2},
        {"601600.SH","20260930","2","20261029","20261029",3,3,3},
        {"601600.SH","20260630","1","20261029","20261029",4,4,4},
        {"601600.SH","20260930",1,"20261026","20261028",-50000000,500000000,0},
        {"601600.SH","20260930",1,"20261027",nullptr,5,5,5}});
    replies["balancesheet"]=table({"ts_code","end_date","report_type","ann_date","total_liab","total_assets","total_hldr_eqy_exc_min_int"},
        {{"601600.SH","20260930","1","20261023",400000000,600000000,150000000}});
    replies["cashflow"]=table({"ts_code","end_date","report_type","ann_date","n_cashflow_act"},
        {{"601600.SH","20260930","1","20261021",125000000}});
    const auto complete=lookup();
    check(calls.size()==4&&complete.at("warnings").empty(),"all four data interfaces available");
    redacted(calls);
    for(const auto& call:calls){
        const auto& body=call.at("body");
        const auto& params=body.at("params");
        check(body.at("api_name")==call.at("name")&&params.at("ts_code")=="601600.SH","request code");
        if(call.at("name")=="daily")check(params.at("trade_date")=="20261030","request trading day");
        else check(params.at("period")=="20260930"&&params.at("report_type")=="1","consolidated period");
    }
    J values=J::object();
    for(const auto& item:complete.at("items")){
        string field=item.at("field");
        values[field]=item.at("value");
        if(field=="parent")check(item.at("location")=="income · 2026-10-28","latest eligible revision");
    }
    check(values==J{{"price",8.25},{"revenue",5},{"parent",-0.5},{"total",0},{"assets",6},
                    {"liabilities",4},{"equity",1.5},{"cashflow",1.25}},"field mapping and units");
    replies["cashflow"]["data"]["items"][0][3]="20261030";
    replies["daily"]["data"]["items"][2][0]=0;
    replies["balancesheet"]["data"]["items"][0].erase(0);
    auto partial=lookup();
    check(partial.at("warnings").size()==3&&partial.at("items").size()==3,"exclude same-day disclosures, zero quote, malformed rows");
    replies["income"]={{"code",-1},{"msg","private-fixture-upstream-denied"}};
    check(lookup().at("items").empty(),"denied data remain missing");

    environment("CS_DEEPSEEK_KEY","private-fixture-env-model");
    environment("CS_TUSHARE_TOKEN","private-fixture-env-data");
    check(settings().at("deepseek").at("source")=="environment"&&cs::credentials(dir,"tushare").key=="private-fixture-env-data","environment wins");
    rejected([&]{settings(clearModel);});
    rejected([&]{settings(saveData);});
    settings({{"provider","tushare"},{"action","save"},{"enabled",false}});
    rejected([&]{lookup();});
    environment("CS_DEEPSEEK_KEY","");
    environment("CS_TUSHARE_TOKEN","");
    check(cs::credentials(dir,"tushare").key==token,"environment secret never persisted");
    settings(clearData);
    settings(clearModel);
    check(settings()==initial,"clear both providers");
    cs::atomic_write(dir/"integrations.json","{");
    rejected([&]{settings();});
    return 0;
}catch(const std::exception& e){
    std::cerr<<e.what()<<"\n";
    return 1;
}
