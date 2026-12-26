#pragma once
#include "documents.hpp"
#include <cmath>
#include <iomanip>

namespace cs::research_impl {
inline bool aluminum(const string& code) { return code.find("601600")!=string::npos; }
inline bool hydro(const string& code) { return code.find("600900")!=string::npos; }
inline J example(const string& code) {
    if (aluminum(code)) return {{"ytd_revenue",150},{"volume",10},{"price",20000},{"other_revenue",11}};
    J a={{"ytd_total",90},{"ytd_parent",84},{"minority",2}};
    if (hydro(code)) a.update(J{{"power",200},{"tariff",0.30},{"cost",35},{"other",1},{"tax",6}});
    else a["q4_total"]=20;
    return a;
}
inline string schema(const string& code) {
    if (aluminum(code)) return "ytd_revenue 已披露累计对外收入，volume 剩余期间原铝外销量（万吨），price 不含税售价（元/吨），other_revenue 剩余期间其他对外收入。排除内部交易。";
    string s="ytd_total 已披露累计合并净利润，ytd_parent 已披露累计归母净利润，minority 剩余期间少数股东损益。";
    return s+(hydro(code) ? "剩余期间 power 上网电量（亿千瓦时），tariff 不含税电价（元/千瓦时），cost 成本费用，other 其他净收益，tax 所得税。"
                          : "q4_total 剩余期间预计合并净利润。");
}
inline J calculate(J& run,const J& body) {
    check(body.value("confirmed",false),"请先核对实际值和假设，再确认计算");
    check(run["status"]=="review" || run["status"]=="complete","请先完成研究并核对假设");
    const auto& x=body.at("inputs");
    check(x.is_object(),"请检查预测参数");
    const string code=run["code"];
    const auto source=field(body,"source",4096,false);
    auto val=[&](const char* k,bool nonnegative=false){
        check(x.contains(k) && x[k].is_number(),"预测缺少必要的实际值或假设，请逐项核对");
        double v=x[k].get<double>();
        check(std::isfinite(v) && std::abs(v)<=1e9 && (!nonnegative || v>=0),"预测参数超出范围");
        return v;
    };
    J results;
    std::ostringstream report;
    report<<std::setprecision(12)<<(run["mode"]=="mock" ? "模拟研究 · " : "人工核准 · ")
          <<code<<" · "<<run["year"].get<int>()<<" 年预测（亿元）\n";
    const string rest=run.value("quarters",3)==3?"第四季":run.value("quarters",3)==2?"下半年":"第二至第四季";
    if (aluminum(code)) {
        double sales=val("volume",true)*val("price",true)/10000.0;
        double q4=sales+val("other_revenue");
        double annual=val("ytd_revenue")+q4;
        results={{"aluminum_revenue",sales},{"q4_revenue",q4},{"annual_revenue",annual}};
        report<<rest<<"原铝外销收入 "<<sales<<"，其他对外收入 "<<val("other_revenue")
              <<"。已披露累计收入 "<<val("ytd_revenue")<<"，全年预计收入 "<<annual<<"。";
    } else {
        double q4;
        if (hydro(code)) {
            double sales=val("power",true)*val("tariff",true);
            q4=sales-val("cost")+val("other")-val("tax");
            results["q4_revenue"]=sales;
            report<<rest<<"上网电量乘不含税电价所得收入 "<<sales<<"，扣成本费用、加其他净收益、扣所得税。\n";
        } else q4=val("q4_total");
        double total=val("ytd_total")+q4;
        results["q4_total"]=q4; results["annual_total"]=total;
        report<<"合并净利润　"<<rest<<" "<<q4<<"，全年 "<<total<<"。\n";
        if (x.contains("minority") && !x["minority"].is_null() &&
            x.contains("ytd_parent") && !x["ytd_parent"].is_null()) {
            double parent=q4-val("minority");
            double annual=val("ytd_parent")+parent;
            results["q4_parent"]=parent; results["annual_parent"]=annual;
            report<<"归母净利润　"<<rest<<" "<<parent<<"，全年 "<<annual<<"。";
        } else {
            results["q4_parent"]=nullptr; results["annual_parent"]=nullptr;
            report<<"归母净利润待补已披露归母实际值或剩余期间少数股东损益。";
        }
    }
    if (!source.empty()) report<<"\n依据　"<<source;
    J revision={{"version",run.value("version",0)+1},{"request_id",run.at("request_id")},
                {"inputs",x},{"source",source},{"results",results},{"report",report.str()},{"created_at",now_cn()}};
    run["forecasts"].push_back(revision);
    for (auto k:{"version","inputs","source","report","results"}) run[k]=revision[k];
    run["status"]="complete";
    return revision;
}
}
