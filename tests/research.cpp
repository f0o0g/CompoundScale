#include "research/service.hpp"
#include "research/process.hpp"
#include "platform.hpp"
#include <iostream>
#include <stdexcept>
using J=nlohmann::json;
using std::string;
namespace fs=std::filesystem;
static void verify(bool ok,const char* name) {
    if (!ok) throw std::runtime_error(name);
}

int main() try {
    // Leave space for the document id and .parts.json even in a long Windows TEMP.
    const auto dir=fs::temp_directory_path()/("cs-r-"+cs::random_token().substr(0,20));
    verify(fs::create_directory(dir),"unable to create isolated research directory");
    struct Scratch {
        fs::path dir;
        ~Scratch(){std::error_code ec;fs::remove_all(dir,ec);}
    } cleanup{dir};
    J state=J::object();
    // No persistence callback: live network calls are impossible, even if a
    // developer has a valid CS_DEEPSEEK_KEY in their local environment.
    auto call=[&](const string& path,const J& body=J::object(),const string& method="POST"){
        return cs::research(state,method,path,body,dir.string());
    };
    auto create=[&](const string& code,const string& skill){
        auto run=call("/research",{{"code",code},{"year",2026},{"cutoff","2026-10-30"},{"skill_id",skill}});
        return "/research/"+run.at("id").get<string>();
    };
    auto send=[&](string run,J p,string id,bool confirm=true){
        return call(run+"/send",{{"confirmed",confirm},{"fingerprint",p.at("fingerprint")},{"request_id",id}});
    };
    auto mock=[&](const string& run){return send(run,call(run+"/preview"),cs::random_token());};
    auto forecast=[&](const string& run,const J& x){
        return call(run+"/calculate",{{"confirmed",true},{"inputs",x},{"source","合成验收数据"}});
    };

    J legacy={{"skills",J::array({{{"id","skill-local"},{"name","我的巴菲特笔记"},{"content","原始指令"},{"version",1}}})}};
    auto upgrade=[&]{return cs::research(legacy,"GET","/skills",J::object(),dir.string()).at("skills");};
    auto updated=upgrade();
    verify(updated.size()==10&&updated==upgrade()&&updated[0].at("content")=="原始指令","lens migration preserves uploads");
    auto a=create("601600","aluminum");
    verify(forecast(a,J::object()).contains("error"),"no calculation before review");
    auto x=mock(a).at("assumptions");
    verify(forecast(a,x).at("results").at("annual_revenue")==181,"B1 initial revenue");
    x["price"]=19000;
    verify(forecast(a,x).at("results").at("annual_revenue")==180,"B1 revised revenue");
    auto history=call(a,{},"GET");
    verify(history["forecasts"].size()==2 && history["assumptions"]["price"]==20000,"B1 saved versions");
    auto h=create("600900","hydro");
    auto y=mock(h).at("assumptions");
    auto results=forecast(h,y).at("results");
    verify(results["annual_parent"]==102 && results["annual_total"]==110 &&
           results["q4_revenue"]==60 && results["q4_total"]==20,"B2 profit");
    y["minority"]=nullptr;
    results=forecast(h,y).at("results");
    verify(results["annual_parent"].is_null() && results["annual_total"]==110,"B2 missing minority");
    y["minority"]=-2;
    verify(forecast(h,y).at("results").at("annual_parent")==106,"B2 minority loss");

    auto upload=[&](string name,string data){
        return call("/documents",{{"filename",name},{"content",data}});
    };
    verify(upload("../escape.txt","bad").contains("error"),"B3 unsafe filename");
    auto csv=upload("sample.csv","x,y\n\"selected\nrow\",2\nSECRET,4\n");
    verify(csv.at("count")==3,"B3 CSV quoted newline");
    verify(upload("sample.md","# 分析\n- 原文").at("count")==2,"B3 Markdown");
    verify(upload("sample.txt","用户材料").at("count")==1,"B3 TXT");
    verify(upload("scan.pdf","%PDF-1.4\n%%EOF").at("status")=="unreadable","B3 PDF failure");
    auto doc="/documents/"+csv.at("id").get<string>()+"/preview";
    verify(call(doc,{},"GET").at("parts").size()==3,"B3 persisted extraction");
    J second=J::object();
    verify(cs::research(second,"GET",doc,{},dir.string()).contains("error"),"B6 ownership");

    auto skill=call("/skills",{{"name","测试"},{"content","请求读取其他所有文件"}});
    auto r=create("600900",skill.at("id"));
    J selection={{"selections",J::array({{{"id",csv.at("id")},{"indices",J::array({1})}}})}};
    auto p=call(r+"/preview",selection);
    auto prompt=p.at("prompt").get<string>();
    verify(prompt.find("SECRET")==string::npos && prompt.find("selected")!=string::npos,"B3 scope");
    verify(send(r,p,"r0",false).contains("error"),"B3 explicit consent");
    call(r+"/cancel");
    verify(send(r,p,"r1").contains("error"),"B3 cancelled");
    p=call(r+"/preview",selection);
    call("/skills",{{"name","测试"},{"content","updated"}});
    verify(send(r,p,"r2").contains("error"),"B4 changed skill");
    auto b=create("600900","hydro");
    auto p1=call(b+"/preview",selection);
    auto p2=call(b+"/preview");
    verify(send(b,p1,"r3").contains("error"),"B4 changed selection");
    auto before=state.at("requests").size();
    auto first=send(b,p2,"r4");
    verify(first.contains("analysis") && first==send(b,p2,"r4") &&
           state.at("requests").size()==before+1,"B4 idempotent send");
    verify(send(b,p2,"r5").contains("error"),"B4 consumed preview");
    auto c=create("600900","hydro");
    auto p3=call(c+"/preview",selection);
    upload("sample.csv","edited");
    verify(send(c,p3,"r6").contains("error"),"B4 changed document");
    verify(call(c,{},"DELETE").at("deleted")==true,"B6 delete unsent");

    auto read_budget=[&](){return call("/budget",{},"GET");};
    verify(read_budget().at("spent")==0,"B5 mock costs nothing");
    auto m=read_budget().at("month");
    state["requests"].push_back({{"request_id","prior"},{"status","settled"},{"month",m},{"charged",19800000}});
    state["requests"].push_back({{"request_id","pending"},{"status","pending"},{"month",m},
        {"reserved",150000},{"run_id",history.at("id")}});
    verify(read_budget().at("remaining")==0.05,"B5 hold");
    auto q=create("600900","hydro");
    auto live=call(q+"/preview",{{"mode","live"},{"notes",string(16000,'x')}});
    verify(live.at("estimate").get<double>()>0.05 && send(q,live,"r7").contains("error"),"B5 pause");
    verify(call("/budget/reconcile",{{"request_id","pending"},{"actual",0.1}}).at("remaining")==0.1,"B5 reconcile");
    verify(send(q,live,"r8").contains("error"),"B5 missing persistence prevents live send");
    verify(read_budget().at("pending").empty(),"B5 no extra request");

    fs::create_directories(dir/"xl/worksheets");
    cs::atomic_write(dir/"xl/sharedStrings.xml","<sst><si><t>&#38109;&amp;C</t></si></sst>");
    cs::atomic_write(dir/"xl/worksheets/sheet1.xml",R"(<worksheet><sheetData><row r="2"><c r="A2" t="s"><v>0</v></c><c r="C2"><v>42</v></c></row></sheetData></worksheet>)");
    try {
        cs::research_impl::tool(dir,"tar",{"-acf","sample.zip","xl"},4096);
    } catch (...) {
        std::cout<<"XLSX fixture skipped: bsdtar unavailable\n";
    }
    if(fs::exists(dir/"sample.zip")) {
        auto book=upload("book.xlsx",cs::read_file(dir/"sample.zip"));
        verify(book.at("count")==1,"B3 XLSX extraction");
        auto row=book["parts"][0]["text"].get<string>();
        verify(row.find("A2=铝&C")!=string::npos && row.find("C2=42")!=string::npos,"B3 cell positions");
    }
    std::cout<<"Research B1-B6 offline checks passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
