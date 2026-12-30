#include "research/fiscal.hpp"
#include "research/fiscal_ai.hpp"
#include "research/fiscal_quality.hpp"
#include "valuation/fiscal_math.hpp"
#include <algorithm>
#include <set>

namespace cs {
namespace fiscal_impl {
namespace {
// Model suggestions cover the entire forecast window. After actual months
// are added, these inputs describe only the remaining months instead.
void check_operating_window(const json& draft){
    const auto& review=list(draft,"review");
    if(review.empty())return;
    for(const auto& [name,item]:draft.at("scenarios").items()){
        if(item.value("method","")!="industry"||!(number(item,"known_months")>0))continue;
        for(const auto* field:{"power","volume","inflow","rainfall","base_inflow","storage_start","water_loss"}){
            const auto key=name+"."+field;
            require(!review.contains(key)||review.at(key).value("action","")!="adopt",
                    "已单列实际月份，不能直接采纳整段经营量。请按剩余月份核对并填写修改理由。");
        }
    }
}
const json& advice(const json& state,const json& ctx,const json& draft){
    static const json blank=nullptr;
    auto id=draft.value("ai_id","");
    if(id.empty())return blank;
    require(state.contains("fiscal_ai")&&state.at("fiscal_ai").contains(id),"未找到原始模型建议");
    const auto& result=state.at("fiscal_ai").at(id);
    require(result.at("purpose")=="analysis"&&result.at("snapshot_id")==ctx.at("snapshot_id"),
            "该模型建议不属于本次资料快照");
    return result;
}
json audit(const json& ctx,const json& draft,const json& ai){
    const auto& scenarios=draft.at("scenarios");
    auto review=draft.value("review",json::object());
    require(review.is_object()&&review.size()<=512,"审查项格式无效");
    require(ai.is_null()||ai.at("mode")=="live","模拟建议仅可演练，不能保存为正式预测");
    const std::set<string> actions{"manual","adopt","edit","reject","clear"};
    for(const auto& [key,d]:review.items()){
        auto pos=key.find('.');
        auto scenario=key.substr(0,pos),k=key.substr(pos+1);
        require(pos!=string::npos&&!k.empty()&&scenarios.contains(scenario),"审查项与所选情景不符");
        auto action=field(d,"action");
        require(actions.contains(action)&&d.at("locked").is_boolean(),"请明确审查动作和锁定状态");
        field(d,"reason",4000,action!="edit");
        const auto& ids=d.at("evidence_ids");
        require(ids.is_array()&&ids.size()<=128,"证据列表格式无效");
        for(const auto& id:ids){
            const auto& card=by_id(ctx.at("cards"),id.get<string>());
            require(card.at("status")!="missing"&&card.at("status")!="na","缺项或不适用资料不能作为采用依据");
        }
        const auto& item=scenarios.at(scenario);
        bool filled=item.contains(k)&&!item.at(k).is_null()&&item.at(k)!="";
        if(action=="clear"||action=="reject")require(!filled,"拒绝或清空的字段仍有残留数值");
        if(action=="adopt"){
            bool match=false;
            require(!ai.is_null()&&ai.at("method")==item.at("method")&&
                    (item.at("method")!="industry"||ai.at("industry_mode")==item.at("mode")),
                    "建议路径与当前计算方法不一致");
            require(k!="shares_yi"||list(item,"share_changes").empty(),
                    "模型给出的是全年加权股数。如需分批计算，请改填年初股数并说明理由");
            for(const auto& v:ai.at("suggestions")){
                if(v.at("scenario")!=scenario||v.at("field")!=k||v.at("status")!="valid"||!filled||
                   !item.at(k).is_number()||v.at("value")!=item.at(k))continue;
                require(!v.at("refs").empty(),"采用建议需要原文引用");
                for(const auto& ref:v.at("refs"))
                    require(std::find(ids.begin(),ids.end(),ref.at("id"))!=ids.end(),"采纳建议时请保留原始引用");
                match=true;
            }
            require(match,"采纳值与有效建议不符，请检查来源或改写理由");
        }
    }
    for(const auto& [scenario,item]:scenarios.items())for(const auto& [key,x]:item.items()){
        auto path=scenario+"."+key;
        if(!review.contains(path))review[path]={{"action","manual"},{"reason",""},{"locked",false},{"evidence_ids",json::array()}};
        review[path]["final"]=x;
    }
    return review;
}

json& archive(json& s,const string& k){
    if(!s.contains(k))s[k]=json::array();
    return s.at(k);
}

// Compare supplemental operating disclosures to the exact window forecast.
// These annotations never supply annual actuals or enter aggregate scores.
json drivers(const json& version,const json& observed=json::object()){
    const auto& base=version.at("result").at("scenarios").at("base");
    const auto& remaining=base.at("remaining");
    const auto& op=base.at("operations");
    const bool hydro=version.at("code")=="600900";
    require(observed.is_object(),"请按项目填写偏差依据");
    json lines=json::array();
    size_t recognized=0;
    auto add=[&](const string& key,const string& label,const string& unit,const json& estimate){
        if(!estimate.is_number())return;
        json line={{"key",key},{"label",label},{"unit",unit},{"forecast",estimate}};
        if(observed.contains(key)){
            auto actual=number(observed,key);
            require(actual.is_number()&&std::abs(actual.get<double>())<=1e9,"复盘数据须为有效数字");
            if(key=="quantity"||key=="price"||key=="cost"||key=="cash"||key=="dps")
                require(actual>=0,"请检查复盘的数量、单价、成本或股息");
            if(key=="shares")require(actual>0,"加权平均股数应为正数");
            line["observed"]=actual;
            line["difference"]=estimate.get<double>()-actual.get<double>();
            ++recognized;
        }
        lines.push_back(std::move(line));
    };
    if(op.is_object()){
        const auto& inputs=version.at("draft").at("scenarios").at("base");
        add("quantity",hydro?"售电量":"原铝外销量",hydro?"亿千瓦时":"万吨",number(op,hydro?"power":"volume"));
        add("price","不含税结算价",hydro?"元/千瓦时":"元/吨",hydro?number(inputs,"tariff"):number(op,"realized_price"));
        if(lines.size()==2&&recognized==2){
            const double scale=hydro?1.:1e4;
            lines[0]["revenue_effect"]=lines[0].at("difference").get<double>()*lines[1].at("observed").get<double>()/scale;
            lines[1]["revenue_effect"]=lines[0].at("forecast").get<double>()*lines[1].at("difference").get<double>()/scale;
        }
    }
    add("cost","营业成本","亿元",number(remaining,"cost"));
    add("tax","所得税","亿元",number(remaining,"tax"));
    add("minority","少数股东损益","亿元",number(remaining,"minority"));
    add("shares","全年加权平均股数","亿股",number(base,"weighted_shares"));
    add("cash","全年 A 股派现","亿元",number(base,"cash"));
    add("dps","全年 A 股 DPS","元/股",number(base,"dps"));
    require(recognized==observed.size(),"偏差数据与当前预测的口径不符");
    return lines;
}

json save_price(const Market& market,json& state,const json& body,const fs::path& dir){
    auto id=field(body,"id");
    const auto& r=by_id(list(state,"fiscal_versions"),id);
    require(body.value("confirmed",false)&&body.at("review_hash")==r.at("review_hash")&&r.at("release_id")==market.version,
            "请按原预测版本独立确认 PE");
    for(auto k:{"code","release_id","target_year","date","listed","period","snapshot_id","review_id"})
        require(body.contains(k)&&body.at(k)==r.at(k),"估值公司、财年、日期、资料或审查版本不一致");
    require(r.at("context").at("share_class")==body.value("share_class",""),"估值股类与预测不一致");
    const auto& snapshot=r.at("context");
    if(!snapshot.at("materials").empty()||!snapshot.at("project_ids").empty())
        require(context(market,state,snapshot,dir).at("snapshot_id")==r.at("snapshot_id"),
                "原始资料已变化，无法确认新估值");
    for(const auto& other:list(state,"fiscal_versions"))
        require(other.at("code")!=r.at("code")||other.at("period")!=r.at("period")||other.at("date")!=r.at("date")||
                other.at("release_id")!=r.at("release_id")||other.at("revision")<=r.at("revision"),
                "该预测已有更新版本，请重新审查并确认 PE");
    const auto& params=body.at("prices");
    for(const auto& [scenario,_]:params.at("pe").items())
        require(r.at("result").at("scenarios").contains(scenario),"PE 所属情景与预测版本不一致");
    field(params,"pe_reason",4000);
    require(params.value("ex_dividend",false),"请确认除息口径");
    for(auto k:{"return_pct","safety_pct","reduce_pct","exit_pct"})require(number(params,k).is_number(),"请完整填写个人回报及复核门槛");
    check_operating_window(r.at("draft"));
    auto calc=fiscal_calculate(r.at("context"),r.at("draft"));
    require(calc==r.at("result"),"预测公式或计算结果已变化，请复制后重新确认");
    auto price=fiscal_prices(r.at("context"),calc,params);
    require(number(price,"base_price").is_number()&&number(price,"target_price")>0,"基准 EPS、PE 或持有期现金流不足，暂不能保存估值");
    json row={{"id",random_token().substr(0,32)},{"forecast_id",id},{"review_id",r.at("review_id")},
              {"code",r.at("code")},{"target_year",r.at("target_year")},{"date",r.at("date")},
              {"release_id",market.version},{"snapshot_id",r.at("context").at("snapshot_id")},
              {"formula","fiscal-day-365-v1"},{"prices",params},{"valuation",price},{"saved_at",now_cn()},
              {"confirmed_by","owner"},{"share_class",r.at("context").at("share_class")},
              {"period",r.at("period")},{"listed",r.at("listed")},{"review_hash",r.at("review_hash")}};
    return row;
}
}
}

json fiscal(const Market& m,json& state,const std::string& action,const json& body,const fs::path& dir,
            const std::function<void()>& persist){
    using namespace fiscal_impl;
    const auto code=field(body,"code");
    if(action=="versions"){
        auto out=versions(m,state,code,dir);
        out["quality"]=quality(state,code);
        for(auto& review:out["reviews"]){
            const auto& v=by_id(out.at("versions"),review.at("id"));
            review["drivers"]=drivers(v);
        }
        return out;
    }
    if(action=="review"){
        const auto& r=by_id(list(state,"fiscal_versions"),field(body,"id"));
        require(r.at("code")==code,"复盘公司不匹配");
        auto cause=field(body,"cause",6000,true),lesson=field(body,"lesson",6000,true);
        require((cause+lesson).find_first_not_of(" \r\n\t")!=string::npos,"请填写原因或下次调整建议");
        json note={{"id",r.at("id")},{"cause",cause},{"lesson",lesson},{"release_id",m.version},{"saved_at",now_cn()}};
        if(body.contains("observed")&&!body.at("observed").empty()){
            note["source"]=field(body,"source",2000);
            note["drivers"]=drivers(r,body.at("observed"));
        }
        archive(state,"fiscal_notes").push_back(note);
        return note;
    }
    auto key=action=="save"?"fiscal_versions":"fiscal_valuations";
    string token,digest;
    if(action=="save"||action=="price"){
        token=field(body,"request_id");
        digest=sha256(body.dump());
        for(auto k:{"fiscal_versions","fiscal_valuations"})for(const auto& r:list(state,k))
            if(r.at("request_id")==token){
                require(r.at("request_hash")==digest&&string(key)==k,"重复提交的内容已改变，请重新核对");
                return r;
            }
        if(action=="price"){
            auto row=save_price(m,state,body,dir);
            row["request_id"]=token;row["request_hash"]=digest;
            archive(state,key).push_back(row);
            return row;
        }
    }
    auto ctx=context(m,state,body,dir);
    if(action=="context")return ctx;
    require(body.at("snapshot_id")==ctx.at("snapshot_id"),"证券、资料或时点已变，请重新读取快照");
    if(action.starts_with("ai-"))
        return fiscal_ai(state,action.substr(3),body,ctx,dir.string(),persist);
    require(action=="evaluate"||action=="save","未知单财年研究操作");
    const auto& draft=body.at("draft");
    require(draft.is_object(),"请填写情景");
    for(auto k:{"target_year","listed","share_class"})if(body.contains(k))require(body.at(k)==ctx.at(k),"身份或年度不匹配");
    const auto& ai=advice(state,ctx,draft);
    check_operating_window(draft);
    auto result=fiscal_calculate(ctx,draft);
    auto inputs=draft;
    inputs.erase("note");
    const auto hash=sha256(json::array({ctx.at("snapshot_id"),inputs,result}).dump());
    if(action=="evaluate"){
        json preview=nullptr;
        if(body.contains("prices")&&!body.at("prices").is_null())preview=fiscal_prices(ctx,result,body.at("prices"));
        return {{"review_hash",hash},{"result",result},{"valuation",preview}};
    }
    require(body.at("revision")==ctx.at("revision"),"另一页面已保存此期间，请重新读取后另存");
    require(body.value("confirmed",false)&&body.at("review_hash")==hash,"请重新测算并确认当前假设");
    auto review=audit(ctx,draft,ai);
    // Don't persist an index of other unselected private files or projects.
    for(auto k:{"documents","projects","periods","reported_periods","dates"})ctx.erase(k);
    for(auto& mode:ctx["modes"])for(auto& f:mode["fields"])f.erase("example");
    auto when=now_cn();
    json row={{"code",code},{"id",random_token().substr(0,32)},{"review_id",random_token().substr(0,32)},
              {"review_hash",hash},{"request_id",token},{"request_hash",digest},{"review",std::move(review)},
              {"confirmed_by","owner"},{"revision",ctx.at("revision").get<int>()+1},{"saved_at",when},
              {"draft",draft},{"result",std::move(result)},{"context",ctx},{"method",ai.is_null()?"manual":"assisted"}};
    if(!ai.is_null())row["ai"]=ai;
    if(body.contains("tracking")){
        const auto& origin=body.at("tracking");
        for(auto k:{"valuation_id","revision","change_ids","checked"})row["tracking"][k]=origin.at(k);
    }
    for(auto k:{"date","listed","period","target_year","release_id","snapshot_id","stage"})row[k]=ctx.at(k);
    archive(state,key).push_back(row);
    return row;
}
}
