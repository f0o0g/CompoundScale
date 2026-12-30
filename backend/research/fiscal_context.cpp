#include "research/fiscal.hpp"
#include "research/documents.hpp"
#include "research/industry.hpp"
#include "market/source_trial.hpp"
#include "market/records.hpp"
#include <algorithm>
#include <cmath>
#include <set>

namespace cs::fiscal_impl {
void margins(json& r){
    for(auto k:{"profit","net_profit"}){
        const string dest=string(k)=="profit"?"parent_margin":"net_margin";
        r[dest]=number(r,k).is_number()&&number(r,"revenue")>0?
            json(100*r.at(k).get<double>()/r.at("revenue").get<double>()):json(nullptr);
    }
}
json facts(const json& r){
    json result;
    for(auto k:{"profit","net_profit","revenue"})result[k]=number(r,k,1e8);
    result["eps"]=number(r,"eps");
    margins(result);
    return result;
}

Disclosures disclosures(const json& stock,const string& day,const string& period){
    // Different tables may carry complementary columns from one publication.
    // A later publication is a new version even when it has fewer columns.
    Disclosures out;
    for(const auto* table:{"filings","financials","earnings"})for(const auto& row:list(stock,table)){
        const auto& p=row.at("period").get_ref<const string&>();
        const string pub=publication_key(row.at("pub"));
        if((!period.empty()&&p!=period)||p>day||p>pub.substr(0,10)||!visible(pub,day))continue;
        if(row.contains("basis")&&row.at("basis")!="cumulative"&&
           !(p.ends_with("-12-31")&&row.at("basis")=="annual"))continue;
        auto& version=out[p][pub];
        if(version.is_null())version={{"period",p},{"pub",pub},{"sources",json::array()},
            {"observations",json::array()},{"conflicts",json::object()},{"cancelled",false}};
        const auto source=row.value("source","");
        version["sources"].push_back(source);
        json observed={{"table",table},{"source",source},{"verified",row.value("verified",false)},
                       {"locator",row.value("locator","")},{"raw_sha256",row.value("raw_sha256","")}};
        if(row.value("cancelled",false))version["cancelled"]=true;
        for(auto k:{"revenue","net_profit","profit","eps"}){
            if(!number(row,k).is_number())continue;
            observed[k]=row.at(k);
            if(!version.contains(k))version[k]=row.at(k);
            else if(version.at(k)!=row.at(k)){
                // Keep every candidate, including an equal third value, for adjudication.
                version["conflicts"][k]=true;
                version[k]=nullptr;
            }
        }
        version["observations"].push_back(std::move(observed));
    }
    for(auto& [_,series]:out)for(auto& [stamp,r]:series){
        bool verified=true;
        for(auto k:{"revenue","net_profit","profit","eps"}){
            if(r.at("cancelled")==true)r.erase(k);
            if(!number(r,k).is_number())continue;
            const auto& obs=r.at("observations");
            verified&=std::any_of(obs.begin(),obs.end(),[&](const json& x){
                return x.at("verified")==true&&x.contains(k);
            });
        }
        r["verified"]=verified;
    }
    return out;
}

std::map<string,const json*> dividend_events(const json& stock,const string& day){
    return dividend_versions(list(stock,"dividends"),day);
}

namespace {
const std::map<string,string> labels={{"revenue","累计营业收入"},{"profit","累计归母净利润"},
    {"net_profit","累计合并净利润"},{"eps","基本 EPS"},{"shares","普通股股数"},
    {"dividend","现金派息"},{"operations","经营资料"}};
bool quarter(const string& d){
    return valid_date(d)&&(d.ends_with("-03-31")||d.ends_with("-06-30")||d.ends_with("-09-30")||d.ends_with("-12-31"));
}
void card(json& ctx,string id,string title,string body,string group,string status,string period,
          string pub,string source,json extra=json::object()){
    extra.update({{"id",id},{"title",title},{"body",body},{"group",group},{"status",status},{"period",period},
                  {"pub",pub},{"source",source}});
    ctx["cards"].push_back(std::move(extra));
}
void attach(json& ctx,const json& state,const fs::path& dir){
    const string day=ctx.at("date");
    std::set<string> seen;
    std::map<string,std::set<string>> excerpts;
    size_t bytes=0;
    for(const auto& item:ctx.at("materials")){
        auto id=field(item,"id"),pub=field(item,"pub"),p=field(item,"period");
        require(published(pub)&&valid_date(p)&&p<=pub.substr(0,10),"请核对资料期间与公开时间");
        const auto& doc=by_id(list(state,"documents"),id);
        const auto& indices=item.at("indices");
        require(doc.at("status")=="ready"&&indices.is_array()&&!indices.empty(),"请明确选择已提取的资料段落");
        json parts;
        try{
            parts=research_impl::read_parts(dir,doc);
            require(doc.at("sha256")==sha256(read_file(dir/doc.at("file").get<string>())),"原件已更改");
        }catch(const std::exception&){throw std::invalid_argument("资料原件或选段无法核验，请检查备份");}
        for(const auto& i:indices){
            require(i.is_number_integer()&&i>=0&&i.get<size_t>()<parts.size(),"选段序号无效");
            const auto& part=parts.at(i.get<size_t>());
            auto key=doc.at("sha256").get<string>()+"-"+i.dump();
            if(!seen.insert(key).second)continue;
            auto text=part.at("text").get<string>();
            bytes+=text.size();
            require(bytes<=480000&&seen.size()<=128,"选段超过 480 KB 或 128 段，请缩小范围");
            require(visible(pub,day),"选段公开时间晚于本次收盘，不可加入快照");
            if(text.starts_with("CS-FISCAL ")){
                const auto r=json::parse(text.substr(10));
                require(r.at("code")==ctx.at("code")&&r.at("listed")==ctx.at("listed"),"归档证券身份不符");
                require(!cloud_trial()||r.at("cloud")==true,"该归档没有云端使用许可");
                auto stamp=field(r,"pub"),date=field(r,"period"),group=field(r,"group");
                require((group=="operations"||group=="filings"||group=="dividends"||group=="shares")&&
                        valid_date(date)&&date<=day&&published(stamp)&&visible(stamp,day)&&!r.at("values").value("cancelled",false),
                        "归档资料未到可用时点或已被撤销");
                // One source table can report several periods, metrics or operating scopes.
                // Keep the original card ID for a single excerpt so old snapshots still match.
                const auto origin=sha256(json::array({r.at("sha256"),r.at("locator"),group,stamp}).dump());
                const auto content=json::array({date,r.at("values"),r.at("units")}).dump();
                auto& entries=excerpts[origin];
                if(!entries.insert(content).second)continue;
                const auto ref=entries.size()==1?origin:sha256(origin+content);
                card(ctx,"archive-"+ref,"授权摘录 · "+field(r,"provider"),r.at("values").dump()+" · "+field(r,"units"),
                     group,"pending",date,stamp,field(r,"source",512),{{"document_id",id},{"sha256",doc.at("sha256")},
                     {"locator",field(r,"locator",512)},{"captured_at",field(r,"captured_at")},{"raw_sha256",field(r,"sha256")}});
                continue;
            }
            card(ctx,"doc-"+key,"上传资料 · "+part.at("label").get<string>(),text,"reference","pending",p,pub,
                 doc.at("filename"),{{"document_id",id},{"sha256",doc.at("sha256")},{"version",doc.at("version")},
                 {"locator",part.at("label")},{"captured_at",doc.value("uploaded_at","")}});
        }
    }
    for(const auto& item:ctx.at("project_ids")){
        auto id=item.get<string>();
        if(!seen.insert(id).second)continue;
        const auto& project=by_id(list(state,"runs"),id);
        require(project.at("code")==ctx.at("code")&&project.at("cutoff")<=day&&project.value("mode","")!="mock"&&
                !project.value("analysis","").empty(),"研究记录的证券、时点或来源不符");
        const auto timestamp=project.value("analyzed_at","");
        // An old cutoff on a research run does not establish its creation time.
        require(published(timestamp)&&visible(timestamp,day),"研究分析完成时间不明或晚于收盘");
        card(ctx,"project-"+id,"研究判断 · 须回查原件",field(project,"analysis",128000),"reference",
             "pending",project.at("cutoff"),timestamp,id);
    }
}
void manual(json& ctx,const json& conflicts){
    const auto& items=ctx.at("manual");
    std::set<string> identity;
    size_t n=0;
    for(const auto& r:items){
        const auto k=field(r,"field"),unit=field(r,"unit",64),p=field(r,"period"),pub=field(r,"pub");
        const auto source=field(r,"source",1024),locator=field(r,"locator",512),why=field(r,"reason",4000,true);
        require(labels.contains(k)&&valid_date(p)&&p<=pub.substr(0,10)&&published(pub)&&visible(pub,ctx.at("date")),
                "手填资料需要有效的期间及截止前可见的原文");
        require(r.at("value").is_number()&&std::abs(r.at("value").get<double>())<=1e16,"人工摘录数值无效");
        require(!r.contains("code")||r.at("code")==ctx.at("code"),"补录证券不匹配");
        const bool report=k!="operations"&&k!="shares"&&k!="dividend";
        string group=report?"filings":k=="dividend"?"dividends":k;
        string scale=unit;
        double v=r.at("value").get<double>();
        if(k=="eps")require(unit=="元/股","基本 EPS 应为元/股");
        else if(k=="shares"){
            require((unit=="股"||unit=="万股"||unit=="亿股")&&v>0,"请核对普通股单位及股数");
            v/=unit=="股"?1e8:unit=="万股"?1e4:1;
            scale="亿股";
        }else if(report||(k=="dividend"&&unit!="元/股")){
            require(unit=="元"||unit=="万元"||unit=="亿元","金额应为人民币元、万元或亿元");
            v/=unit=="元"?1e8:unit=="万元"?1e4:1;
            scale="亿元";
        }
        auto key=sha256(json::array({k,p,pub,source,locator}).dump());
        require(identity.insert(key).second,"同一原文位置有重复摘录，请先核对");
        bool conflict=false;
        if(report){
            require(ctx.at("period")==p&&r.value("basis","cumulative")=="cumulative","实绩只能使用起点报告期的年初累计口径");
            auto& original=ctx["actual"][k];
            conflict=conflicts.contains(k)||(original.is_number()&&std::abs(original.get<double>()-v)>1e-9);
            require(!conflict||why.find_first_not_of(" \r\t\n")!=string::npos,"改写已披露数字须填写采用理由");
            original=v;
        }
        const auto id="manual-"+std::to_string(++n);
        card(ctx,id,labels.at(k),r.at("value").dump()+" "+unit+" → "+json(v).dump()+" "+scale,
             group,conflict?"conflict":"pending",p,pub,source,{{"locator",locator},{"field",k},{"normalized",v},
             {"unit",scale},{"reason",why},{"evidence_id",key}});
    }
    margins(ctx["actual"]);
}
json baseline(const json& ctx,const std::map<string,const json*>& records){
    auto out=ctx.at("actual");
    const auto p=ctx.at("period").get<string>();
    if(stage(p)!="FY"){
        auto prior=std::to_string(std::stoi(p.substr(0,4))-1);
        auto y=records.find(prior+"-12-31"),q=records.find(prior+p.substr(4));
        for(auto k:{"revenue","net_profit","profit"}){
            if(y!=records.end()&&q!=records.end()&&out.at(k).is_number()&&number(*y->second,k).is_number()&&number(*q->second,k).is_number())
                out[k]=out.at(k).get<double>()+(number(*y->second,k).get<double>()-number(*q->second,k).get<double>())/1e8;
            else out[k]=nullptr;
        }
        out["eps"]=nullptr; // Never add quarterly EPS or substitute closing capital.
    }
    out["dps"]=nullptr;out["cash"]=nullptr;
    margins(out);
    return out;
}
}

json context(const Market& m,const json& state,const json& body,const fs::path& dir){
    auto code=field(body,"code"),day=field(body,"date"),p=body.value("period","");
    require(body.at("release_id")==m.version&&std::binary_search(m.dates.begin(),m.dates.end(),day),
            "请选择有效的行情版本与交易日");
    const auto* stock=m.find_security(code);
    require(stock&&m.member(*stock,day),"证券身份与当日名录不符");
    const auto& c=*stock;
    const auto series=disclosures(c,day);
    std::map<string,const json*> records;
    for(const auto& [period,history]:series){
        const auto& last=history.rbegin()->second;
        if(last.at("cancelled")==false)records[period]=&last;
    }
    std::set<string,std::greater<>> periods;
    for(const auto& [key,_]:records)if(quarter(key))periods.insert(key);
    // Completed quarters can be selected for manual entry even without a filing.
    // Keep the visible filings separate so the picker can distinguish the two.
    const auto reported=periods;
    int year=std::stoi(day.substr(0,4));
    for(int i=year-5;i<=year;++i)for(auto suffix:{"-03-31","-06-30","-09-30","-12-31"}){
        auto d=std::to_string(i)+suffix;
        if(d<=day)periods.insert(d);
    }
    if(p.empty()){
        const auto preferred=body.value("preferred_period","");
        if(periods.contains(preferred))p=preferred;
        else p=reported.empty()?*periods.begin():*reported.begin();
    }
    require(periods.contains(p),"报告期应为交易日已结束的可选季度末");
    const int target=std::stoi(p.substr(0,4))+(stage(p)=="FY");
    auto actual=records.contains(p)?facts(*records.at(p)):facts(json::object());
    const auto quote=valuation(c,day,false,false);
    json ctx={{"code",code},{"name",c.at("name")},{"industry",c.value("industry","")},{"listed",c.at("listed")},
              {"period",p},{"date",day},{"cutoff_at",day+" 15:00:00"},{"release_id",m.version},
              {"stage",stage(p)},{"target_year",target},{"share_class","A"},{"actual",actual},{"close",quote.at("close")},
              {"cards",json::array()},{"gaps",json::array()},{"revision",0}};
    for(auto k:{"manual","materials","project_ids"}){
        ctx[k]=body.value(k,json::array());
        require(ctx.at(k).is_array()&&ctx.at(k).size()<=64,"补录、上传选段或研究记录过多");
    }
    if(c.value("has_h",false)){
        auto whole=valuation(c,day,false,true);
        ctx["whole"]={{"pe",whole.at("pe")},{"pb",whole.at("pb")},{"reason",whole.at("reason").at("pe")}};
    }
    const auto previous=std::to_string(std::stoi(p.substr(0,4))-1);
    for(const auto& key:std::set<string>{p,previous+"-12-31",previous+p.substr(4)}){
        if(!records.contains(key))continue;
        const auto& r=*records.at(key);
        auto values=facts(r);
        string summary,source;
        const auto& observations=r.at("observations");
        for(const auto& item:observations){
            const string name=item.at("source");
            if(!name.empty())source+=(source.empty()?"":"、")+name;
        }
        for(auto k:{"revenue","net_profit","profit","eps"}){
            const bool eps=string(k)=="eps";
            const string unit=eps?" 元/股":" 亿元";
            if(!values.at(k).is_null())summary+=labels.at(k)+" "+values.at(k).dump()+unit+"　";
            if(!r.at("conflicts").contains(k))continue;
            summary+=labels.at(k)+"同刻披露冲突，待裁定。";
            for(const auto& obs:observations)if(obs.contains(k))
                summary+=obs.at("table").get<string>()+" "+number(obs,k,eps?1:1e8).dump()+unit+"　";
        }
        const string status=summary.empty()?"missing":!r.at("conflicts").empty()?"conflict":
                            r.at("verified")==true?"verified":"pending";
        card(ctx,"filing-"+key,key+" · 年初累计",summary,"filings",status,key,r.at("pub"),source,
             {{"values",values},{"observations",observations},{"conflicts",r.at("conflicts")},
              {"locator",observations.front().at("locator")},{"raw_sha256",observations.front().at("raw_sha256")}});
    }
    auto capital=effective_shares(c,day);
    if(capital&&number(*capital,"total")>0)card(ctx,"capital","期末股本","总股数 "+capital->at("total").dump()+" 股，不能代替全年加权股数",
        "shares",capital->value("verified",false)?"verified":"pending",capital->at("date"),capital->at("pub"),capital->value("source",""));
    for(const auto& [id,r]:dividend_events(c,day))if(r->at("year")>=target-2&&r->at("year")<=target){
        if(ctx.at("share_class")!=r->value("share_class","A"))continue;
        json details=json::object();
        for(auto key:{"id","year","share_class","ex","paid","cash_a","per_ten","base_a","record","dps_a"})
            if(r->contains(key))details[key]=r->at(key);
        card(ctx,"payment-"+id,"实施公告 · "+id,"税前，金额元、股数股 "+details.dump(),"dividends",
             r->value("verified",false)?"verified":"pending",r->at("ex"),r->at("pub"),r->value("source",""),{{"event",details}});
    }
    json hist=json::array();
    for(const auto& d:m.dates){
        if(d>day)break;
        if(!m.in_screen(c,d))continue;
        hist.push_back({{"date",d},{"pe",valuation(c,d,false,false).at("pe")}});
    }
    ctx["pe_history"]=percentiles(hist,day).at("rolling").at("all").at("pe");
    card(ctx,"pe_history","历史滚动 PE","滚动实际利润口径，非预测倍数。"+ctx.at("pe_history").dump(),
         "reference",ctx.at("pe_history").at("count")>0?"verified":"missing",day,day+" 15:00:00",m.version);
    attach(ctx,state,dir);
    if(stage(p)=="FY"){
        // PE history and selected excerpts may already reflect an interim
        // release. Freeze this assessment with the evidence, even if a
        // future observation batch drops that report.
        const auto year_prefix=std::to_string(target);
        const string first=year_prefix+"-03-31",last=year_prefix+"-09-30";
        bool exposed=false;
        for(const auto& [end,history]:series)if(end>=first&&end<=last&&quarter(end)){
            if(std::any_of(history.begin(),history.end(),[](const auto& entry){
                return entry.second.at("cancelled")==false;
            }))exposed=true;
        }
        for(const auto& item:ctx.at("cards"))
            if((item.at("group")=="filings"||item.contains("document_id")||
                item.at("id").get_ref<const string&>().starts_with("project-"))&&
               item.at("period")>=first&&item.at("period")<=day)exposed=true;
        ctx["interim_exposure"]=exposed;
        if(exposed)ctx["gaps"].push_back("目标年季报信息无法隔离，年报版仅作研究，请另建季报版参与评分");
    }
    // The comparison baseline stays frozen at the published values. A manual
    // correction affects the research assumptions only.
    ctx["baseline"]=baseline(ctx,records);
    if(records.contains(std::to_string(target-1)+"-12-31")){
        auto previous_distribution=baseline_dividends(c,day,target-1);
        if(!previous_distribution.empty()){
            for(auto k:{"cash","dps"})ctx["baseline"][k]=previous_distribution.at(k);
            ctx["baseline_dividends"]=std::move(previous_distribution);
        }
    }
    manual(ctx,records.contains(p)?records.at(p)->at("conflicts"):json::object());
    auto gap=[&](const string& group,const string& label){
        ctx["gaps"].push_back(label);
        card(ctx,"gap-"+std::to_string(ctx.at("gaps").size()),label,"缺少可复用的已核依据",group,"missing",p,"","");
    };
    for(auto key:{"revenue","net_profit","profit"})if(ctx["actual"][key].is_null())gap("filings","缺"+labels.at(key));
    gap("shares","需核实全年加权普通股股数与优先分配");
    gap("dividends","需逐笔确认目标财年派息与参与分配股数");
    gap("operations",code=="600900"?"需核实来水、售电量与电价":code=="601600"?"需核实外销量、铝价与用电成本":"需核实收入、成本与利润率假设");

    // Selection lists, revision numbers and the clock are deliberately not
    // part of the snapshot. Only this security's selected evidence is frozen.
    ctx["snapshot_id"]=sha256(ctx.dump());
    for(const auto& r:list(state,"fiscal_versions"))
        if(r.at("code")==code&&r.at("period")==p&&r.at("date")==day&&r.at("release_id")==m.version)
            ctx["revision"]=std::max(ctx.at("revision").get<int>(),r.at("revision").get<int>());
    ctx["documents"]=json::array();
    for(const auto& d:list(state,"documents"))if(d.at("status")=="ready")
        ctx["documents"].push_back({{"id",d.at("id")},{"filename",d.at("filename")},{"version",d.at("version")}});
    ctx["projects"]=json::array();
    for(const auto& r:list(state,"runs"))
        if(r.at("code")==code&&r.at("cutoff")<=day&&r.value("mode","")=="live"&&!r.value("analysis","").empty()&&
           visible(r.value("analyzed_at",""),day))
            ctx["projects"].push_back({{"id",r.at("id")},{"title",r.at("cutoff").get<string>()+" · "+r.at("skill_id").get<string>()}});
    ctx["modes"]=json::array();
    if(code=="600900"||code=="601600")for(int mode=0;mode<3;++mode)
        ctx["modes"].push_back({{"fields",industry_fields(code,mode)}});
    ctx["periods"]=periods;
    ctx["reported_periods"]=reported;
    ctx["dates"]=m.member_dates(code);
    return ctx;
}
}
