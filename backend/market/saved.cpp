#include "market/saved.hpp"
#include <algorithm>
#include <set>
#include <cmath>

namespace cs {
namespace {
using std::string;
const std::set<string> metrics{"pe","pb","yield","dps_yield","roe","roic","fcf",
                               "debt_ratio","cash_conversion_5y","interest_coverage"};
void check(bool ok,const char* message){
    if(!ok)throw std::invalid_argument(message);
}
string field(const json& j,const char* key,int max){
    auto s=j.at(key).get<string>();
    check(std::count_if(s.begin(),s.end(),[](unsigned char c){return (c&0xc0)!=0x80;})<=max&&
          std::none_of(s.begin(),s.end(),[](unsigned char c){return c<32;}),"选股名称或筛选文字无效");
    return s;
}
string lower(string s){
    for(char& c:s)if(c>='A'&&c<='Z')c+='a'-'A';
    return s;
}
double value(const json& r,const string& k){
    if(k=="code")return std::stoi(r.at(k).get<string>());
    const auto& fin=r.at("finance");
    const auto& rec=r.contains(k)?r:fin;
    if(k=="year"&&fin.contains("period")&&fin.at("period").is_string()&&fin.at("period")!="")
        return std::stoi(fin.at("period").get<string>().substr(0,4));
    if(!rec.contains(k)||!rec.at(k).is_number())return NAN;
    return rec.at(k).get<double>()/(k=="fcf"?1e8:1.);
}
int classify(const json& r,const json& rules){
    bool unknown=false;
    for(const auto& [key,rule]:rules.items()){
        if(rule.at("value")=="")continue;
        double v=value(r,key),n=rule.at("value").get<double>();
        if(std::isnan(v)){unknown=true;continue;}
        const auto& op=rule.at("op");
        if(!(op=="≥"?v>=n:op=="≤"?v<=n:op==">"?v>n:v<n))return 2;
    }
    return unknown?3:1;
}
json select_rows(const json& rows,const json& f){
    const auto& board=f.at("board");
    const auto& sort=f.at("sort").get_ref<const string&>();
    const auto& rules=f.at("metrics");
    const auto& page=f.at("page_size");
    check(f.is_object()&&f.size()==11&&(board==""||board=="main"||board=="star")&&
          (sort=="year"||sort=="close"||sort=="code"||metrics.count(sort))&&
          (page==10||page==20||page==50||page==100)&&f.at("finance_view").is_boolean()&&
          (f.at("direction")==1||f.at("direction")==-1)&&f.at("only_favorites").is_boolean()&&
          f.at("status").is_number_integer()&&f.at("status")>=0&&f.at("status")<=3,
          "筛选范围或排序参数无效");
    const auto industry=field(f,"industry",180),query=lower(field(f,"query",180));
    const auto& fav=f.at("favorites");
    check(fav.is_array(),"自选快照格式无效");
    std::set<string> favorites;
    for(const auto& item:fav){
        auto code=item.get<string>();
        check(code.size()==6&&code.find_first_not_of("0123456789")==string::npos&&favorites.insert(code).second,
              "自选快照包含重复或无效证券");
    }
    check(rules.is_object()&&rules.size()==metrics.size(),"筛选指标不完整");
    for(const auto& [k,rule]:rules.items()){
        const auto& op=rule.at("op");
        check(metrics.count(k)&&rule.size()==2&&(op=="≥"||op=="≤"||op==">"||op=="<")&&
              (rule.at("value")==""||rule.at("value").is_number()),"筛选条件无效");
    }
    const auto status=f.at("status").get<int>();
    struct Match{const json* row;double key;};
    std::vector<Match> matched;
    for(const auto& r:rows){
        const auto code=r.at("code").get<string>(),sector=r.value("industry","");
        if((board!=""&&code.starts_with("688")!=(board=="star"))||
           (!industry.empty()&&industry!=(sector.empty()?"未分类":sector))||
           (f.at("only_favorites")==true&&!favorites.count(code)))continue;
        if(!query.empty()&&code.find(query)==string::npos&&lower(r.value("name","")).find(query)==string::npos&&
            lower(sector).find(query)==string::npos)continue;
        if(status&&classify(r,rules)!=status)continue;
        matched.push_back({&r,value(r,sort)});
    }
    bool ascending=f.at("direction")==1;
    std::stable_sort(matched.begin(),matched.end(),[ascending](const Match& a,const Match& b){
        if(std::isnan(a.key)||std::isnan(b.key))return !std::isnan(a.key);
        return ascending?a.key<b.key:a.key>b.key;
    });
    json out=json::array();
    for(const auto& m:matched)out.push_back(*m.row);
    return out;
}
}
json save_selection(const Store& store,const Market& m,const json& body){
    auto name=field(body,"name",60);
    check(name.find_first_not_of(' ')!=string::npos,"请填写选股名称");
    name=name.substr(name.find_first_not_of(' '),name.find_last_not_of(' ')-name.find_first_not_of(' ')+1);
    const auto& basis=body.at("basis"),&view=body.at("view"),&universe=body.at("universe");
    auto day=body.at("date").get<string>();
    check((basis=="rolling"||basis=="annual")&&(view=="a"||view=="whole")&&
          (universe=="all"||universe=="index")&&valid_date(day)&&body.at("release_id")==m.version,
          "请明确选择日期、版本及估值口径");
    auto screen=m.screens(day,basis=="annual",view=="whole",universe=="index");
    auto rows=select_rows(screen.at("rows"),body.at("filters"));
    json codes=json::array();
    for(const auto& row:rows)codes.push_back(row.at("code"));
    check(codes==body.at("codes"),"服务端按原版本复核的结果与页面不一致，请重新加载后再保存");
    json summary={{"name",name},{"id",random_token().substr(0,24)},{"created_at",now_cn()},
                  {"release_id",m.version},{"date",day},{"basis",basis},{"view",view},{"universe",universe},
                  {"count",codes.size()},{"cutoff_at",screen.at("cutoff_at")},{"coverage_complete",screen.at("coverage_complete")},
                  {"warning",screen.at("warning")},{"schema",1}};
    json details={{"filters",body.at("filters")},{"codes",std::move(codes)}};
    details["rows"]=std::move(rows);
    store.save_screen(summary,details);
    return summary;
}
}
