#include "research/industry.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace cs {
using std::string;
namespace {
void require(bool ok,const string& msg){if(!ok)throw std::invalid_argument(msg);}
bool hydro(const string& code){
    require(code=="600900"||code=="601600","行业模型仅支持长江电力与中国铝业");
    return code=="600900";
}
int integer(const json& x,const char* key,int lo,int hi){
    require(x.contains(key)&&x.at(key).is_number_integer()&&x.at(key)>=lo&&x.at(key)<=hi,
            "模型路径、季度或财年无效");
    return x.at(key).get<int>();
}
json facts(const json& company,const string& day){
    std::map<string,const json*> records;
    if(company.contains("earnings"))for(const auto& item:company.at("earnings")){
        auto period=item.at("period").get<string>(),pub=item.at("pub").get<string>();
        if(period>day||!visible(pub,day))continue;
        auto& row=records[period];
        if(!row||publication_key(row->at("pub"))<publication_key(pub))row=&item;
    }
    auto rows=json::array();
    for(auto it=records.rbegin();it!=records.rend();++it){
        const auto& f=*it->second;
        json row={{"period",it->first},{"pub",f.at("pub")},{"source",f.value("source","")}};
        for(auto key:{"revenue","net_profit","profit","eps"}){
            row[key]=f.contains(key)&&f.at(key).is_number()?
                json(f.at(key).get<double>()/(string(key)=="eps"?1:1e8)):json(nullptr);
        }
        rows.push_back(row);
    }
    return rows;
}
const json& stock(const Market& market,const string& code){
    hydro(code);
    for(auto& s:market.data.at("securities"))if(s.at("code")==code)return s;
    throw std::invalid_argument("这个数据版本未收录该公司");
}
json drivers(const string& code,int mode){
    const char* water[]={"power","inflow","rainfall"};
    const char* aluminum[]={"price","shfe_price","lme_price"};
    return hydro(code)?json::array({water[mode],"tariff"}):json::array({aluminum[mode],"power_price"});
}
json equity_cash(const json& cash,const json& inputs,const json& annual){
    require(cash.is_object()&&cash.size()==5,"请完整提供全年股权现金流的五项假设");
    auto amount=[&](const char* key,const char* label,bool nonnegative=false){
        const double value=industry_number(cash,key);
        require(std::abs(value)<=1e7&&(!nonnegative||value>=0),string(label)+"超出允许范围");
        return value;
    };
    // All inputs refer to the full year and ordinary shareholders. net_debt
    // is new borrowing less repayments, not the closing balance of net debt.
    const double earnings=industry_number(annual,"profit")-industry_number(inputs,"preference");
    const double fcfe=earnings+amount("da","折旧摊销",true)-amount("capex","资本开支",true)
        -amount("wc","营运资本增加额")+amount("net_debt","借款净流入")+amount("other","其他现金流调整");
    const double shares=industry_number(inputs,"shares_yi");
    const double dividends=industry_number(annual,"dps")*shares;
    return {{"fcfe",fcfe},{"per_share",fcfe/shares},{"dividends",dividends},
            {"surplus",fcfe-dividends},{"coverage",dividends>0?json(fcfe/dividends):json(nullptr)}};
}
json project(const string& code,const json& x,const json& fields){
    for(const auto& f:fields){
        auto key=f.at("key").get<string>();
        require(x.contains(key)&&x.at(key).is_number()&&x.at(key)>=f.at("min")&&x.at(key)<=f.at("max"),
                "请核对「"+f.at("label").get<string>()+"」的数值和范围");
    }
    auto op=hydro(code)?hydro_operations(x):aluminum_operations(x);
    auto n=[&](const char* key){return industry_number(x,key);};
    double sales=industry_number(op,"revenue"),cost=industry_number(op,"cost");
    double gross=sales-cost,pretax=gross-n("expenses")-n("finance")+n("other");
    double tax=std::max(0.,pretax)*n("tax_pct")/100+n("tax_adjustment");
    double net=pretax-tax,parent=net-n("minority");
    double full=parent+n("ytd_parent"),annual_sales=sales+n("ytd_revenue");
    double eps=(full-n("preference"))/n("shares_yi");
    if(pretax<0)op["warnings"].push_back("剩余期间税前亏损，未自动确认所得税收益。");
    if(eps<=0)op["warnings"].push_back("普通股每股收益非正，按利润比例估算的股息为零。");
    op["remaining"]={{"revenue",sales},{"cost",cost},{"gross",gross},{"pretax",pretax},
                     {"tax",tax},{"net_profit",net},{"profit",parent}};
    op["annual"]={{"revenue",annual_sales},{"net_profit",n("ytd_total")+net},{"profit",full},
                  {"eps",eps},{"dps",std::max(eps,0.)*n("payout_pct")/100}};
    return op;
}
}

double industry_number(const json& x,const char* key){
    if(!x.contains(key)||!x.at(key).is_number()||!std::isfinite(x.at(key).get<double>()))
        throw std::invalid_argument(string("请核实数字字段 ")+key);
    return x.at(key).get<double>();
}

json industry_fields(const string& code,int mode){
    require(mode>=0&&mode<=2,"请选择有效的计算路径");
    const bool h=hydro(code);
    auto fields=json::array();
    auto add=[&](string key,string label,string group,double example,string help,
                 string unit="亿元",double lo=-1e7,double hi=1e7){
        fields.push_back({{"key",key},{"label",label},{"group",group},{"example",example},
                          {"help",help},{"unit",unit},{"min",lo},{"max",hi}});
    };
    add("ytd_revenue","营业收入","累计实绩",h?640:1550,"报告期从年初起累计的合并收入。");
    add("ytd_total","合并净利润","累计实绩",h?250:120,"包含少数股东损益。");
    add("ytd_parent","归母净利润","累计实绩",h?240:85,"累计归属于母公司股东的净利润。");
    auto company_fields=h?hydro_fields():aluminum_fields();
    for(const auto& f:company_fields){
        if(f.contains("modes")){
            const auto& valid=f.at("modes");
            if(std::find(valid.begin(),valid.end(),mode)==valid.end())continue;
        }
        fields.push_back(f);
    }
    add("expenses","税金及其他期间费用","利润调整",h?6:10,"税金及附加、销售、管理、研发等，不重复计营业成本和财务费用。");
    add("finance","财务费用","利润调整",h?13:5,"净利息等财务费用，净收益填负值。");
    add("other","其他净收益","利润调整",h?2:1,h?"未计入营业收入的投资收益、减值损失和营业外净额等。":"含未计入售价或成本的套保净损益、减值等，损失填负数。");
    add("tax_pct","实际所得税率","利润调整",20,"仅对正的剩余期间税前利润计提。","%",0,100);
    add("tax_adjustment","所得税调整额","利润调整",0,"额外所得税费用，税收收益填负值。无调整填 0。");
    add("minority","少数股东损益","利润调整",h?2:6,"从剩余期间合并净利中扣除，亏损填负值。");
    add("shares_yi","加权平均普通股数","全年每股口径",h?245:170,"含其他市场普通股。默认参考截止日可见总股本，请按全年变化校正。","亿股",1e-8);
    add("preference","其他权益工具分配","全年每股口径",0,"全年应从归母净利中扣除的优先股股息等，无此项填 0。");
    add("payout_pct","假设现金分红率","全年每股口径",h?70:30,"按正的普通股收益试算，不代表承诺分红。","%",0,100);
    return fields;
}

json industry_context(const Market& market,const string& code,const string& date){
    const auto& c=stock(market,code);
    auto day=date.empty()?market.dates.back():date;
    require(std::binary_search(market.dates.begin(),market.dates.end(),day)&&market.member(c,day),"请选择该批次内有效的交易日");
    const json* shares=nullptr;
    for(const auto& s:c.at("shares")){
        if(s.at("date")>day||!visible(s.at("pub").get<string>(),day))continue;
        if(!shares||shares->at("date")<s.at("date")||
          (shares->at("date")==s.at("date")&&publication_key(shares->at("pub"))<publication_key(s.at("pub"))))shares=&s;
    }
    auto modes=json::array();
    for(int mode=0;mode<3;mode++)modes.push_back({{"fields",industry_fields(code,mode)},{"drivers",drivers(code,mode)}});
    return {{"date",day},{"dates",market.dates},{"code",code},{"name",c.at("name")},{"release_id",market.version},
            {"reports",facts(c,day)},{"modes",modes},{"shares",shares?*shares:json(nullptr)}};
}

json industry_evaluate(const json& body){
    const auto code=body.at("code").get<string>();
    const auto& x=body.at("inputs");
    int mode=integer(x,"mode",0,2);
    const auto fields=industry_fields(code,mode);
    require(x.is_object()&&x.size()==fields.size()+1,"输入与当前行业模型不匹配，请检查路径与字段");
    auto baseline=project(code,x,fields);
    if(body.contains("cash_inputs"))
        baseline["cash"]=equity_cash(body.at("cash_inputs"),x,baseline.at("annual"));
    auto keys=drivers(code,mode);
    double a=industry_number(body,"shock_a"),b=industry_number(body,"shock_b");
    require(a>=0&&b>=0&&a<=100&&b<=100,"敏感性调整幅度须在 0% 至 100% 之间");
    const auto first=keys[0].get<string>(),second=keys[1].get<string>();
    auto grid=json::array();
    for(int i:{-1,0,1})for(int j:{-1,0,1}){
        json sample=x;
        sample[first]=industry_number(x,first.c_str())*(1+i*a/100);
        sample[second]=industry_number(x,second.c_str())*(1+j*b/100);
        json cell={{"i",i},{"j",j},{"a",sample[first]},{"b",sample[second]}};
        try{cell["annual"]=project(code,sample,fields).at("annual");}
        catch(const std::invalid_argument& e){cell["annual"]=nullptr;cell["error"]=e.what();}
        grid.push_back(cell);
    }
    baseline["grid"]=grid;
    return baseline;
}

json industry_save(const Market& market,json& state,const json& body){
    auto code=body.at("code").get<string>(),day=body.at("date").get<string>();
    require(body.value("confirmed",false)&&!body.value("example",false),"保存前请核对实际资料，教学数据不能保存为预测");
    require(!day.empty()&&body.at("release_id")==market.version,"行情批次不一致，请重新读取");
    const auto ctx=industry_context(market,code,day);
    int year=integer(body,"year",1990,2100),quarters=integer(body,"quarters",1,3);
    const char* endings[]={"","-03-31","-06-30","-09-30"};
    auto period=std::to_string(year)+endings[quarters];
    require(period<=day,"实际期间不能晚于资料截止日");
    auto source=body.value("source","");
    require(source.find_first_not_of(" \t\n\r")!=string::npos&&source.size()<=6000&&source.find('\0')==string::npos,
        "请简要填写实绩和预测假设的来源");
    auto result=industry_evaluate(body);
    json ref=nullptr;
    for(const auto& f:ctx.at("reports"))if(f.at("period")==period)ref=f;
    bool manual=ref.is_null();
    if(!manual)for(auto [key,raw]:{std::pair{"ytd_revenue","revenue"},std::pair{"ytd_total","net_profit"},std::pair{"ytd_parent","profit"}}){
        if(ref.at(raw).is_null()||std::abs(ref.at(raw).get<double>()-industry_number(body.at("inputs"),key))>1e-8)
            manual=true;
    }
    auto run_id=body.value("run_id","");
    if(!run_id.empty()){
        bool found=false;
        if(state.contains("runs"))for(const auto& r:state.at("runs"))if(r.at("id")==run_id){
            found=r.at("code")==code&&r.at("cutoff")==day&&r.at("year")==year&&r.at("quarters")==quarters&&
                  r.value("mode","")=="live"&&r.value("industry_mode",-1)==body.at("inputs").at("mode")&&r.contains("analysis");
        }
        require(found,"研究建议与本次预测不一致，模拟数据不能保存为正式预测");
    }
    auto& list=state["industry"][code];
    if(list.is_null())list=json::array();
    int version=1;
    for(const auto& r:list)if(r.at("year")==year)version=std::max(version,r.at("version").get<int>()+1);
    json record={{"id",random_token().substr(0,32)},{"version",version},{"formula","0.4"},
                 {"date",day},{"code",code},{"year",year},{"quarters",quarters},{"period",period},
                 {"release_id",market.version},{"saved_at",now_cn()},{"source",source},{"reference",ref},
                 {"manual",manual},{"run_id",run_id},{"inputs",body.at("inputs")},
                 {"shock_a",body.at("shock_a")},{"shock_b",body.at("shock_b")},{"annual",result.at("annual")}};
    if(result.contains("cash")){
        record["cash_inputs"]=body.at("cash_inputs");
        record["cash"]=result.at("cash");
    }
    list.insert(list.begin(),record);
    return record;
}
json industry_versions(const Market& market,const json& state,const string& code){
    auto day=market.dates.back();
    const auto& company=stock(market,code);
    auto available=facts(company,day);
    // A restatement can change the actuals but cannot move the original disclosure forward.
    std::map<string,string> first_pub;
    for(auto key:{"earnings","filings","financials"})if(company.contains(key)){
        for(const auto& f:company.at(key)){
            const auto period=f.at("period").get<string>(),pub=f.at("pub").get<string>();
            if(!period.ends_with("-12-31")||period>day||!visible(pub,day))continue;
            auto& first=first_pub[period];
            if(first.empty()||publication_key(pub)<publication_key(first))first=pub;
        }
    }
    json list=json::array();
    if(state.contains("industry")&&state.at("industry").contains(code))list=state.at("industry").at(code);
    for(auto& record:list){
        auto period=std::to_string(record.at("year").get<int>())+"-12-31";
        record["actual"]=nullptr;
        if(auto it=first_pub.find(period);it!=first_pub.end()){
            const auto& first=it->second;
            record["first_pub"]=first;
            bool known=visible(first,record.at("date").get<string>());
            record["retrospective"]=known||first.substr(0,10)<=record.at("saved_at").get<string>().substr(0,10);
        }
        for(const auto& row:available)if(row.at("period")==period){
            record["actual"]=row;
            for(auto key:{"revenue","net_profit","profit","eps"}){
                json difference=nullptr,rate=nullptr;
                if(row.at(key).is_number()){
                    auto actual=row.at(key).get<double>();
                    double delta=record.at("annual").at(key).get<double>()-actual;
                    difference=delta;
                    if(actual!=0)rate=100*delta/std::abs(actual);
                }
                record["errors"][key]={{"delta",difference},{"pct",rate}};
            }
        }
    }
    return {{"versions",list},{"as_of",day},{"release_id",market.version}};
}
}
