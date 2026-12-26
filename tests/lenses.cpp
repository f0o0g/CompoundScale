#include "research/lenses.hpp"
#include <iostream>
#include <map>
#include <stdexcept>

using namespace cs;
using std::string;
namespace {
void check(bool value,const char* why){
    if(!value)throw std::runtime_error(why);
}
template<typename C>void reject(C call){
    try{call();}catch(const std::runtime_error&){return;}
    throw std::runtime_error("expected lens validation error");
}
void unknown(const json& a){
    check(a.at("side")=="unknown"&&a.at("quote")==""&&a.at("evidence_id")=="","unverified citation escaped");
    check(!a.at("verify").get<string>().empty(),"missing follow-up");
}
}

int main()try{
    const auto skills=research_lenses();
    std::map<string,json> byId;
    const string text=string(125,'a')+"验证营业收入。　经营现金流下滑，需追踪回款。"+string(500,'b');
    json docs=json::array({
        {{"id","E1"},{"title","教学季报"},{"text",text},{"source","选区 1"}},
        {{"id","E2"},{"title","第二页"},{"text","销量持平。"},{"source","选区 2"}}
    });
    check(skills.size()==9&&lens_instructions().find("evidence_id")!=string::npos,"catalog schema");
    for(const auto& s:skills){
        check(byId.emplace(s.at("id").get<string>(),s).second,"duplicate lens");
        check(s.at("kind")=="lens"&&s.at("version")==1&&s.at("questions").size()==3,"catalog metadata");
        auto mock=lens_result(s,json::array(),nullptr);
        check(mock.at("analysis").get<string>().find("本地模拟")!=string::npos,"mock disclosure");
        check(mock.at("arguments").size()==3,"empty material handling");
        for(const auto& a:mock.at("arguments"))unknown(a);
    }
    for(auto id:{"graham","schloss","buffett","munger","lynch","cycle","dividend","devil","forensic"})
        check(byId.count(id)==1,"missing lens");
    const auto& buffett=byId.at("buffett");
    const auto& devil=byId.at("devil");
    auto mock=lens_result(buffett,docs,nullptr);
    const auto& local=mock.at("arguments").at(1);
    check(local.at("side")=="unknown"&&local.at("evidence_id")=="E1"&&
          text.find(local.at("quote").get<string>())!=string::npos,"mock snippet");
    auto wide=docs;
    string paragraph;
    for(int i=0;i<150;++i)paragraph+="研😀";
    wide[0]["text"]=paragraph+"经营现金流"+paragraph;
    auto utf=lens_result(buffett,wide,nullptr);
    check(json::parse(utf.dump()).at("arguments")[1]["quote"].get<string>().find("经营现金")!=string::npos,"UTF-8 excerpt");
    auto custom=json{{"id","skill-new"},{"kind","lens"},{"name","研究"},{"content","检验客户流失"},
                     {"questions",json::array({"能否验证留存率？"})}};
    auto user=lens_result(custom,docs,nullptr);
    check(user.at("arguments")[0]["point"]=="能否验证留存率？","custom question ignored");
    custom.erase("questions");
    check(!lens_result(custom,json::array(),nullptr).at("questions").empty(),"custom fallback");

    json a={{"side","against"},{"point","回款不及预期可能影响现金余额。"},{"verify","跟踪下季回款和经营现金流。"},
            {"quote","经营现金流下滑"},{"evidence_id","E1"}};
    json reply={{"analysis","逐项复核回款。"},{"arguments",json::array({a})},{"questions",json::array({"账期是否延长？"})}};
    auto live=lens_result(devil,docs,reply);
    check(live==reply&&lens_result(custom,docs,reply)==reply,"valid argument changed");
    auto b=a;b["side"]="support";b["quote"]="销量持平";b["evidence_id"]="E2";
    reply["arguments"]=json::array({b});
    live=lens_result(devil,docs,reply);
    check(live.at("arguments").size()==2&&live.at("arguments")[0]==b,"no opposing challenge");
    unknown(live.at("arguments")[1]);

    for(json bad: {json{{"evidence_id","E2"}},json{{"evidence_id","E9"}},json{{"quote","经营现金...下滑"}},
                   json{{"quote",""}},json{{"quote"," "}},json{{"quote","　"}},json{{"quote",42}},json{{"side","buy"}},json{{"verify",""}}}){
        auto invalid=a;
        invalid.update(bad);
        reply["arguments"]=json::array({invalid,b});
        live=lens_result(buffett,docs,reply);
        unknown(live.at("arguments").at(0));
        check(live.at("arguments").at(1)==b&&live.at("analysis")!=reply.at("analysis"),"invalid reference not isolated");
    }
    auto noDocs=lens_result(devil,json::array(),reply);
    for(const auto& item:noDocs.at("arguments"))unknown(item);
    reject([&]{lens_result(devil,json::object(),reply);});
    reject([&]{lens_result(devil,docs,json::object());});
    reject([&]{lens_result(devil,json::array({docs[0],docs[0]}),nullptr);});
    reply["arguments"]=json(9,a);
    reject([&]{lens_result(devil,docs,reply);});
    std::cout<<"Research lenses, local rehearsal and source verification passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
