#include "statistics.hpp"
#include "extract.hpp"
#include "integrations.hpp"
#include <set>

namespace cs {
using std::string;
json stats_context(const Market& market,const string& code,const string& day){
    if(!std::binary_search(market.dates.begin(),market.dates.end(),day))
        throw std::invalid_argument("请选择已发布的交易日");
    for(const auto& company:market.data.at("securities")){
        if(company.at("code")!=code||!market.member(company,day))continue;
        auto price=valuation(company,day,false,false).at("close");
        json out={{"release_id",market.version},{"code",code},{"name",company.at("name")},{"date",day},{"price",price}};
        const json* cap=nullptr;
        for(const auto& row:company.at("shares")){
            if(row.at("date")>day||!visible(row.at("pub"),day))continue;
            if(!cap||row.at("date")>cap->at("date")||(row.at("date")==cap->at("date")&&
                publication_key(row.at("pub"))>publication_key(cap->at("pub"))))cap=&row;
        }
        if(cap&&cap->at("total").is_number()&&cap->at("total")>0){
            out["shares"]=cap->at("total").get<double>()/1e8;
            out["shares_date"]=cap->at("date");
        }
        return out;
    }
    throw std::invalid_argument("该交易日没有这只股票的上市记录");
}

namespace research_impl {
namespace {
using extraction::add;
const J& find_record(const J& rows,const string& id,const char* key="id"){
    for(const auto& r:rows)if(r.at(key)==id)return r;
    throw std::runtime_error("找不到指定资料或研究记录");
}
string quarter(const J& run){
    const string endings[]={"","-03-31","-06-30","-09-30"};
    auto q=run.value("quarters",3);
    check(q>=1&&q<=3,"研究季度无效");
    return std::to_string(run.at("year").get<int>())+endings[q];
}
J projects(const J& state,const string& code){
    J list=J::array();
    for(const auto& req:state.at("requests")){
        if(!req.contains("result")||!req.contains("run_id"))continue;
        const auto& run=find_record(state.at("runs"),req.at("run_id"));
        if(run.at("code")!=code)continue;
        const auto& skill=find_record(state.at("skills"),run.at("skill_id"));
        list.push_back({{"id",req.at("request_id")},{"run",run.at("id")},{"title",skill.at("name")},
            {"mode",req.at("mode")},{"cutoff",run.at("cutoff")},{"time",req.at("time")},{"period",quarter(run)}});
    }
    return list;
}
void read_project(const J& state,J& draft,const string& id){
    const auto& req=find_record(state.at("requests"),id,"request_id");
    const auto& run=find_record(state.at("runs"),req.at("run_id"));
    check(run.at("code")==draft.at("code")&&req.contains("result"),"请选择该股票已完成的项目结果");
    const auto& result=req.at("result");
    const auto& skill=find_record(state.at("skills"),run.at("skill_id"));
    draft["label"]=skill.at("name").get<string>()+" · "+req.at("time").get<string>();
    draft["run"]=run.at("id");
    draft["cutoff"]=run.at("cutoff");
    draft["mode"]=req.at("mode");
    draft["hash"]=sha256(result.dump());
    auto& items=draft.at("items");
    if(result.contains("statistics"))for(const auto& fact:result.at("statistics")){
        string key=fact.at("field");
        if(!extraction::labels.contains(key)||fact.at("period")!=draft.at("period"))continue;
        const auto quote=fact.at("quote").get<string>();
        add(items,key,fact.at("value"),fact.at("file").get<string>()+" · "+fact.at("part").get<string>()+"（模型摘录）",quote);
    }
    if(result.contains("assumptions")){
        const auto& a=result.at("assumptions");
        if(draft.at("period")==quarter(run)){
            for(auto [key,target]:std::map<string,string>{{"ytd_parent","parent"},{"ytd_total","total"},{"ytd_revenue","revenue"}})
                if(a.contains(key)&&a.at(key).is_number())
                    add(items,target,a.at(key),"项目 · "+quarter(run),key+" = "+a.at(key).dump()+" 亿元");
        }else draft["warnings"].push_back("项目累计期为 "+quarter(run)+"，已排除不同报告期的累计假设。");
        if(draft.at("period")==run.at("year").dump()+"-12-31"){
            for(auto [key,target]:std::map<string,string>{{"shares_yi","shares"},{"dps","dps"}})
                if(a.contains(key)&&a.at(key).is_number())
                    add(items,target,a.at(key),"项目 · 全年假设",key+" = "+a.at(key).dump());
            for(const auto& revision:run.at("forecasts")){
                if(revision.at("request_id")!=id)continue;
                const auto& r=revision.at("results");
                for(auto [key,target]:std::map<string,string>{{"annual_parent","parent"},{"annual_total","total"},{"annual_revenue","revenue"}})
                    if(r.contains(key)&&r.at(key).is_number())
                        add(items,target,r.at(key),"本地预测 v"+revision.at("version").dump(),key+" = "+r.at(key).dump()+" 亿元");
            }
        }
    }
    extraction::Reader reader{items,draft.at("code"),"亿元"};
    reader.scan("项目正文",result.value("analysis",""));
    if(result.contains("arguments"))for(const auto& arg:result.at("arguments")){
        reader.scan("项目观点",arg.value("point",""));
        reader.scan("项目引文 "+arg.value("evidence_id",""),arg.value("quote",""));
    }
    draft["warnings"].push_back(req.at("mode")=="mock"?"模拟结果只供演练，不能作为实绩。":"项目提取含模型假设或引用，请复核期间与单位，仅用于研究估算。");
}
void read_document(const J& state,J& draft,const J& body,const fs::path& dir){
    const auto& doc=find_record(state.at("documents"),field(body,"id"));
    check(doc.at("status")=="ready","文档尚无可读文本");
    const auto u=field(body,"unit",16);
    check(u=="亿元"||u=="百万元"||u=="万元"||u=="千元"||u=="元","请选择金额单位");
    draft["unit"]=u;
    draft["hash"]=doc.at("sha256");
    draft["label"]=doc.at("filename").get<string>()+" · v"+doc.at("version").dump();
    const auto parts=read_parts(dir,doc);
    extraction::Reader reader{draft.at("items"),draft.at("code"),u};
    const auto file=doc.at("file").get<string>();
    for(const auto& part:parts){
        const auto& text=part.at("text").get_ref<const string&>();
        if(file.ends_with(".csv")||file.ends_with(".xlsx"))
            reader.scan(part.at("label"),extraction::table_row(text,file.ends_with(".csv")));
        else reader.scan(part.at("label"),text);
    }
    if(!reader.matchedCode)draft["warnings"].push_back("未识别明确证券代码，请对照原文核实公司。");
    if(reader.predicted){
        draft["kind"]="estimate";
        draft["warnings"].push_back("发现预测性表述，本次仅作为研究估算。");
    }
    draft["warnings"].push_back("同一行默认取首个数值。多期对照、单季与累计、金额单位、每股分红是否已实施均须人工核对。");
}
J extract(const J& state,const J& body,const fs::path& dir,J draft){
    const string period=field(body,"period",10),source=field(body,"source");
    const auto day=field(body,"date",10),code=field(body,"code",6);
    check(valid_date(period)&&(period.ends_with("-03-31")||period.ends_with("-06-30")||
        period.ends_with("-09-30")||period.ends_with("-12-31")),"请输入季度末报告期");
    check(draft.at("code")==code&&draft.at("date")==day,"收盘行情与提取请求不一致");
    draft.update({{"source",source},{"id",random_token()},{"period",period},{"created_at",now_cn()},
        {"kind",source=="report"||source=="tushare"?"reported":"estimate"},{"items",J::array()},{"warnings",J::array()}});
    if(source=="tushare"){
        draft.update(tushare_lookup(dir,code,day,period));
        draft["label"]="Tushare Pro · "+code+".SH";
    }else{
        draft["source_id"]=field(body,"id");
        if(source=="project")read_project(state,draft,body.at("id"));
        else{
            check(source=="report"||source=="export","资料来源无效");
            read_document(state,draft,body,dir);
        }
    }
    if(draft.at("kind")=="reported")check(period<=day,"实绩报告期不能晚于行情日");
    auto& items=draft.at("items");
    draft["matched"]=items.size();
    if(items.empty())draft["warnings"].push_back("未识别出可用数值，请核对资料或手动补录。");
    if(draft.at("price").is_number())add(items,"price",draft.at("price"),day+" 收盘","本地行情 · 不复权 A 股");
    if(draft.contains("shares"))add(items,"shares",draft.at("shares"),draft.at("shares_date").get<string>()+" 生效","本地股本 · 亿股");
    return draft;
}

J calculate(const J& values,bool annual){
    J metrics=J::object();
    auto ratio=[&](const string& output,const string& a,const string& b,double scale=1.){
        if(values.contains(a)&&values.contains(b)&&values.at(b)>0)
            metrics[output]=scale*values.at(a).get<double>()/values.at(b).get<double>();
    };
    ratio("debt","liabilities","assets",100);
    ratio("margin","total","revenue",100);
    ratio("conversion","cashflow","total",100);
    if(annual)ratio("yield","dps","price",100);
    ratio("bps","equity","shares");
    ratio("eps","parent","shares");
    if(values.contains("shares")&&values.contains("price")){
        const double cap=values.at("shares").get<double>()*values.at("price").get<double>();
        metrics["cap"]=cap;
        if(annual&&values.contains("parent")&&values.at("parent")>0)metrics["pe"]=cap/values.at("parent").get<double>();
        if(values.contains("equity")&&values.at("equity")>0)metrics["pb"]=cap/values.at("equity").get<double>();
    }
    return metrics;
}
J approve(J& draft,const J& body){
    check(body.value("confirmed",false),"请先确认来源、单位和报告期");
    check(draft.is_object()&&draft.at("id")==field(body,"id"),"资料已变更，请重新提取");
    const auto& inputs=body.at("inputs");
    check(inputs.is_object()&&!inputs.empty(),"请至少选用一项数据");
    J values=J::object(),evidence=J::object();
    for(auto& [k,item]:inputs.items()){
        check(extraction::labels.contains(k)&&item.at("value").is_number(),"字段或数值无效");
        double n=item.at("value");
        check(std::isfinite(n)&&std::abs(n)<=1e10&&(n==0||std::abs(n)>=1e-12),"数据超出范围");
        if(k=="price"||k=="shares")check(n>0,"股价和股本须为正");
        if(k=="dps"||k=="assets"||k=="liabilities")check(n>=0,"股息、资产和负债不能为负");
        if(item.contains("index")){
            check(item.at("index").is_number_unsigned()||item.at("index").is_number_integer(),"请重新选择原文");
            const auto& from=draft.at("items").at(item.at("index").get<size_t>());
            check(from.at("field")==k,"来源与字段不一致");
            evidence[k]=from;
            evidence[k]["edited"]=from.at("value")!=n;
        }else evidence[k]={{"location","人工补录"},{"edited",true}};
        values[k]=n;
    }
    J record=draft;
    record.erase("items");
    record.update({{"values",values},{"evidence",evidence},{"note",field(body,"note",2000,false)},
        {"saved_at",now_cn()},{"metrics",calculate(values,record.at("period").get<string>().ends_with("-12-31"))}});
    return record;
}
}
J statistics(J& state,const fs::path& dir,const string& method,const J& body,const J& context){
    auto code=field(body,"code",6);
    check(code.size()==6&&code.front()=='6'&&code.find_first_not_of("0123456789")==string::npos,"请选择沪市证券");
    auto& drafts=state["stat_drafts"];
    auto& archive=state["statistics"];
    if(!drafts.is_object())drafts=J::object();
    if(!archive.is_object())archive=J::object();
    if(method=="GET")return {{"projects",projects(state,code)},{"draft",drafts.value(code,J(nullptr))},
        {"records",archive.value(code,J::array())},{"tushare",credentials(dir,"tushare").enabled}};
    check(method=="POST","不支持的统计操作");
    auto action=field(body,"action");
    if(action=="extract"){
        auto draft=extract(state,body,dir,context);
        drafts[code]=draft;
        return draft;
    }
    if(action=="save"){
        auto record=approve(drafts.at(code),body);
        if(!archive.contains(code))archive[code]=J::array();
        archive.at(code).push_back(record);
        drafts.erase(code);
        return record;
    }
    if(action=="discard"){
        check(drafts.at(code).at("id")==field(body,"id"),"草稿已变更，请重新打开");
        drafts.erase(code);
        return {{"deleted",true}};
    }
    if(action=="delete"&&archive.contains(code)){
        auto& records=archive.at(code);
        for(auto it=records.begin();it!=records.end();++it)if(it->at("id")==field(body,"id")){
            records.erase(it);return {{"deleted",true}};
        }
    }
    throw std::runtime_error("记录不存在或操作无效");
}
}
}
