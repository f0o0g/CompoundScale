#include "valuation/fiscal_math.hpp"
#include "research/industry.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

namespace cs {
namespace {
using std::string;
using Number=std::optional<double>;
using std::chrono::sys_days;
using std::chrono::year;

void require(bool ok,const string& why){
    if(!ok)throw std::invalid_argument(why);
}
bool present(const json& object,const string& key){
    return object.contains(key)&&!object.at(key).is_null();
}
Number number(const json& x,const string& key,double lo=-1e9,double hi=1e9){
    if(!present(x,key))return {};
    const double v=industry_number(x,key.c_str());
    require(v>=lo&&v<=hi,"请核对 "+key+" 的数值和单位");
    return v;
}
json value(Number v){return v?json(*v):json(nullptr);}
string text(const json& x,const char* key,const string& fallback={}){
    if(!present(x,key))return fallback;
    require(x.at(key).is_string(),string(key)+" 须为文本");
    return x.at(key).get<string>();
}
bool flag(const json& x,const char* key){
    if(!present(x,key))return false;
    require(x.at(key).is_boolean(),string(key)+" 须明确选择是或否");
    return x.at(key).get<bool>();
}
json rows(const json& x,const char* key){
    if(!present(x,key))return json::array();
    const auto& a=x.at(key);
    require(a.is_array()&&a.size()<=366,string(key)+" 明细格式或条数无效");
    for(const auto& row:a)require(row.is_object(),string(key)+" 的每条明细须为对象");
    return a;
}
sys_days day(const string& iso){
    require(valid_date(iso)&&iso>="1990-01-01"&&iso<="2200-12-31","请核对自然日 "+iso);
    return year{std::stoi(iso.substr(0,4))}/unsigned(std::stoi(iso.substr(5,2)))/unsigned(std::stoi(iso.substr(8,2)));
}
struct Window {
    string code,period,date,share_class;
    bool has_h;
    std::vector<const json*> announced;
    int target,months;
    explicit Window(const json& c):code(text(c,"code")),period(text(c,"period")),
        date(text(c,"date")),share_class(text(c,"share_class","A")){
        require(day(period)<=day(date),"报告期不能晚于估值日");
        const auto end=period.substr(5);
        require(end=="03-31"||end=="06-30"||end=="09-30"||end=="12-31","请选择季报、半年报或年报");
        target=std::stoi(period.substr(0,4))+(end=="12-31");
        months=end=="12-31"?12:12-std::stoi(period.substr(5,2));
        require(c.contains("target_year")&&c.at("target_year")==target,"目标财年与报告期不匹配");
        require(share_class=="A"||share_class=="H","请选择 A 股或 H 股");
        has_h=code=="601600"||c.contains("whole")||flag(c,"has_h");
        if(c.contains("cards"))for(const auto& card:c.at("cards")){
            if(!card.contains("event")||card.at("status")!="verified")continue;
            const auto& event=card.at("event");
            if(event.at("year")==target&&text(event,"share_class","A")==share_class)announced.push_back(&event);
        }
    }
};

// 已知量和未知量使用同一结算均价，经营成本和其他收入覆盖整个待估窗口。
// 水量平衡只作用于未知月份。铝业的内部耗用按合并后的对外销量折算一次。
json operations(const Window& w,const json& x,json& warnings){
    const bool hydro=w.code=="600900";
    const auto mode=number(x,"mode",0,2);
    require(mode&&std::floor(*mode)==*mode,"请选择行业计算路径");
    const auto fields=industry_fields(w.code,int(*mode));
    const auto known_months=number(x,"known_months",0,w.months).value_or(0);
    const auto known=number(x,hydro?"known_power":"known_volume",0,hydro?1e6:1e5);
    require(std::floor(known_months)==known_months&&(!known||*known==0||known_months>0),
            "已知经营量须对应待估期内的完整月份");
    if(known_months>0){
        const auto through=year{w.target}/unsigned(12-w.months+int(known_months))/std::chrono::last;
        require(sys_days{through}<=day(w.date),"已知经营量不能覆盖估值日之后的月份");
        if(!known){warnings.push_back("请补录已知月份的实际销量。");return nullptr;}
    }
    const bool complete=known_months==w.months;
    require(!complete||!hydro||*mode==0,"所有月份销量已知，请选择直接售电量路径");
    json inputs=x;
    const string quantity=hydro?"power":"volume";
    if(complete){
        require(number(x,quantity).value_or(0)==0,"所有月份已知，不能再叠加预测销量");
        inputs[quantity]=0;
    }
    string missing;
    for(const auto& field:fields){
        const string key=field.at("key"),group=field.at("group");
        if(group=="累计实绩"||group=="全年每股口径")continue;
        const auto v=number(inputs,key,field.at("min"),field.at("max"));
        if(!v&&group!="利润调整")missing+=(missing.empty()?"":"、")+field.at("label").get<string>();
    }
    if(!missing.empty()){warnings.push_back("行业计算缺少"+missing+"。");return nullptr;}
    json op;
    if(hydro){
        op=hydro_operations(inputs);
        const double estimated=op.at("power");
        op["estimated_power"]=estimated;
        if(known_months>0){
            inputs["mode"]=0;
            inputs["power"]=estimated+*known;
            const auto combined=hydro_operations(inputs);
            for(auto key:{"power","power_revenue","revenue"})op[key]=combined.at(key);
            auto& lines=op.at("lines");
            for(auto& line:lines){
                if(line.at("label")=="预计售电量")line["label"]="未知月份预计售电量";
                if(line.at("label")=="水电售电收入")line["value"]=op.at("power_revenue");
            }
            lines.push_back({{"label","已知月份实际售电量"},{"unit","亿千瓦时"},{"value",*known}});
            lines.push_back({{"label","待估期合计售电量"},{"unit","亿千瓦时"},{"value",op.at("power")}});
        }
    }else{
        const double estimated=industry_number(inputs,"volume");
        inputs["volume"]=estimated+known.value_or(0);
        op=aluminum_operations(inputs);
        op["estimated_volume"]=estimated;
        op["volume"]=inputs.at("volume");
        if(known_months>0){
            op["lines"].push_back({{"label","已知月份原铝外销量"},{"unit","万吨"},{"value",*known}});
            op["lines"].push_back({{"label","未知月份预计外销量"},{"unit","万吨"},{"value",estimated}});
        }
    }
    op[hydro?"known_power":"known_volume"]=known.value_or(0);
    op["known_months"]=known_months;
    op["estimated_months"]=w.months-known_months;
    for(const auto& warning:op.at("warnings"))warnings.push_back(warning);
    return op;
}

json remaining(const Window& w,const json& x,json& out){
    auto& warnings=out.at("warnings");
    const auto method=text(x,"method","margin");
    require(method=="margin"||method=="detail"||method=="industry","请选择单一利润测算路径");
    json r={{"revenue",nullptr},{"cost",nullptr},{"gross",nullptr},{"pretax",nullptr},
            {"tax",nullptr},{"net_profit",nullptr},{"minority",nullptr},{"profit",nullptr}};
    Number sales,cost;
    if(method=="industry"){
        auto& op=out.at("operations");
        op=operations(w,x,warnings);
        if(op.is_null())return r;
        sales=op.at("revenue").get<double>();
        cost=op.at("cost").get<double>();
    }else sales=number(x,"revenue");
    r["revenue"]=value(sales);
    if(method=="margin"){
        const auto net=number(x,"net_margin",-1e4,1e4),parent=number(x,"parent_margin",-1e4,1e4);
        if(sales&&net)r["net_profit"]=*sales*(*net)/100;
        if(sales&&parent)r["profit"]=*sales*(*parent)/100;
        if(sales&&net&&parent)r["minority"]=*sales*(*net-*parent)/100;
        return r;
    }
    if(method=="detail")cost=number(x,"cost",0);
    r["cost"]=value(cost);
    const auto expenses=number(x,"expenses"),finance=number(x,"finance"),other=number(x,"other");
    const auto rate=number(x,"tax_pct",0,100),extra=number(x,"tax_adjustment"),minority=number(x,"minority");
    r["minority"]=value(minority);
    if(!sales||!cost)return r;
    const double gross=*sales-*cost;
    r["gross"]=gross;
    if(!expenses||!finance||!other)return r;
    const double pretax=gross-*expenses-*finance+*other;
    r["pretax"]=pretax;
    if(!rate||!extra)return r;
    const double tax=std::max(0.,pretax)*(*rate)/100+*extra;
    if(pretax<0)warnings.push_back("税前亏损未自动抵税，税收收益需单列调整。");
    r["tax"]=tax;
    r["net_profit"]=pretax-tax;
    if(minority)r["profit"]=pretax-tax-*minority;
    return r;
}

// 上年基数只解释变化，不计入新年利润。一次性金额是已含在归母中的税后金额。
json bridge(const Window& w,const json& actual,const json& x,const json& out){
    json b={{"prior",actual},{"sustainable_profit",nullptr},{"recurring_change",nullptr},
            {"volume_effect",nullptr},{"price_effect",nullptr},{"other_revenue_change",nullptr},
            {"cost_change",nullptr},{"one_off_change",nullptr}};
    for(string key:{"revenue","net_profit","profit"}){
        const auto old=number(actual,key);
        b[key+"_change"]=old&&out.at(key).is_number()?json(out.at(key).get<double>()-*old):json(nullptr);
    }
    const auto prior=number(x,"prior_one_off"),current=number(x,"one_off");
    const auto profit=number(actual,"profit");
    if(profit&&prior)b["sustainable_profit"]=*profit-*prior;
    if(prior&&current){
        b["one_off_change"]=*current-*prior;
        if(profit&&out.at("profit").is_number())
            b["recurring_change"]=out.at("profit").get<double>()-*current-(*profit-*prior);
    }
    const auto cost=number(x,"prior_cost",0);
    const auto& now=out.at("remaining");
    if(cost&&now.at("cost").is_number())b["cost_change"]=now.at("cost").get<double>()-*cost;
    const auto volume=number(x,"prior_volume",0),price=number(x,"prior_price",0);
    const auto& op=out.at("operations");
    if(volume&&price&&op.is_object()){
        const bool hydro=w.code=="600900";
        const double units=op.at(hydro?"power":"volume"),scale=hydro?1:1e4;
        const double unit_price=hydro?industry_number(x,"tariff"):industry_number(op,"realized_price");
        const double quantity_effect=(units-*volume)*(*price)/scale,price_effect=units*(unit_price-*price)/scale;
        b["volume_effect"]=quantity_effect;
        b["price_effect"]=price_effect;
        if(b.at("revenue_change").is_number())
            b["other_revenue_change"]=b.at("revenue_change").get<double>()-quantity_effect-price_effect;
    }
    return b;
}

void earnings(const Window& w,const json& x,json& out){
    const auto shares=number(x,"shares_yi",1e-8,1e7),preference=number(x,"preference");
    const auto first=sys_days{year{w.target}/1/1},next=sys_days{year{w.target+1}/1/1};
    std::map<string,double> changes;
    for(const auto& row:rows(x,"share_changes")){
        const auto date=text(row,"date");
        const auto delta=number(row,"delta",-1e7,1e7);
        require(day(date)>=first&&day(date)<next&&delta,"股本变动须填写目标年内的日期和增减股数");
        changes[date]+=*delta;
    }
    double balance=shares.value_or(0),weighted=balance;
    auto lines=json::array();
    for(const auto& [date,delta]:changes){
        balance+=delta;
        require(!shares||(balance>=1e-8&&balance<=1e7),"股本变动后在外普通股数无效");
        const auto days=(next-day(date)).count();
        const double contribution=delta*days/(next-first).count();
        weighted+=contribution;
        lines.push_back({{"date",date},{"delta",delta},{"days",days},{"weighted_delta",contribution}});
    }
    out["share_changes"]=lines;
    out["weighted_shares"]=shares?json(weighted):json(nullptr);
    out["ordinary_profit"]=out.at("profit").is_number()&&preference?
        json(out.at("profit").get<double>()-*preference):json(nullptr);
    auto& warnings=out.at("warnings");
    if(!shares)warnings.push_back("缺全年加权股数，或缺股本变动前的年初股数。");
    if(!preference)warnings.push_back("优先分配等调整待核，无调整请填 0。");
    Number formula;
    if(shares&&out.at("ordinary_profit").is_number())formula=out.at("ordinary_profit").get<double>()/weighted;
    out["eps_formula"]=value(formula);
    const auto adopted=number(x,"eps_override");
    if(adopted){
        const auto reason=text(x,"eps_reason");
        require(reason.size()<=6000&&reason.find_first_not_of(" \r\n\t")!=string::npos,
                "改写每股收益须填写理由");
        out["eps_reason"]=reason;
        if(!formula||std::abs(*adopted-*formula)>1e-10)
            warnings.push_back("采用手填 EPS，请核对与公式和股本的差异。");
    }
    out["eps"]=value(adopted?adopted:formula);
    out["eps_delta"]=adopted&&formula?json(*adopted-*formula):json(nullptr);
}

// 参与分配股数逐笔提供，不能用 EPS 的加权分母替代。全年金额只用来
// 推导一笔待估余款或核对批次合计，绝不再作为独立现金流。
void dividends(const Window& w,const json& x,json& out){
    auto events=rows(x,"dividends");
    const auto total=number(x,"dividend_total",0);
    auto& warnings=out.at("warnings");
    std::set<std::pair<string,string>> ids;
    std::set<string> classes;
    double fixed=0,confirmed=0;
    bool incomplete=false;
    json* residual=nullptr;
    for(auto& row:events){
        const string id=text(row,"id"),cls=text(row,"share_class"),status=text(row,"status");
        require(id.size()<=128&&id.find_first_not_of(" \t\n\r")!=string::npos&&ids.emplace(cls,id).second,
                "请给每笔分红填写唯一事件编号，已公告与已实施的同一笔只录一次");
        require(cls=="A"||cls=="H","分红事件缺少有效股类");
        require(row.contains("year")&&row.at("year")==w.target,"分红事件的财年与目标年不符");
        require(status=="paid"||status=="announced"||status=="forecast","请选择分红实施状态");
        const string ex=text(row,"ex_date"),pay=text(row,"pay_date");
        if(!ex.empty())day(ex);
        if(!pay.empty())day(pay);
        require(ex.empty()||pay.empty()||ex<=pay,"分红到账日早于除息日");
        require(status!="paid"||((pay.empty()||pay<=w.date)&&(ex.empty()||ex<=w.date)),
                "已实施分红的日期不能晚于估值日");
        flag(row,"entitled");
        const auto amount=number(row,"amount",0);
        classes.insert(cls);
        if(cls!=w.share_class)continue;
        if(amount){
            fixed+=*amount;
            if(status!="forecast")confirmed+=*amount;
        }else if(status=="forecast"&&total){
            require(!residual,"全年分红总额只可倒推一笔预测余款");
            residual=&row;
        }else incomplete=true;
    }
    bool conflict=total&&fixed>*total+1e-8;
    if(conflict)warnings.push_back(confirmed>*total+1e-8?
        "全年假设低于已确认的分红金额，请核对。":"分红明细合计超过全年假设，请核对有无重复。");
    // Never replace a verified distribution with an unrelated estimate or
    // zero. Missing evidence leaves earnings usable but blocks cash pricing.
    for(const auto* event:w.announced){
        const auto& e=*event;
        const auto found=std::find_if(events.begin(),events.end(),[&](const json& r){
            return r.at("share_class")==w.share_class&&r.at("id")==e.at("id");
        });
        if(found==events.end()){
            incomplete=true;
            warnings.push_back("请在分红明细中核对已公告事件 "+text(e,"id"));
            continue;
        }
        const auto& r=*found;
        auto differs=[&](const char* source,const char* dest){
            return present(e,source)&&text(e,source)!=text(r,dest);
        };
        auto mismatch=[&](const char* source,const char* dest){
            const auto v=number(e,source,0,1e16),input=number(r,dest);
            return v&&(!input||std::abs(*v/1e8-*input)>1e-8);
        };
        auto per=number(e,"dps_a",0);
        if(!per&&present(e,"per_ten"))per=*number(e,"per_ten",0)/10;
        const auto a=number(r,"amount",0),n=number(r,"shares_yi",1e-8,1e7);
        const auto paid=text(e,"paid");
        if(r.at("status")=="forecast"||differs("ex","ex_date")||differs("paid","pay_date")||
           (!paid.empty()&&(r.at("status")=="paid")!=(paid<=w.date))||
           mismatch("cash_a","amount")||mismatch("base_a","shares_yi")||
           (per&&a&&n&&std::abs(*a/ *n-*per)>1e-8)){
            conflict=true;
            warnings.push_back("分红事件与已核公告不一致，请检查 "+text(e,"id"));
        }
    }
    if(residual&&!conflict&&!incomplete){
        (*residual)["amount"]=std::max(0.,*total-fixed);
        (*residual)["derived"]=true;
    }
    double company=0,selected=0,dps=0;
    bool company_known=flag(x,"all_classes"),dps_known=true;
    for(auto& row:events){
        const auto shares=number(row,"shares_yi",1e-8,1e7),amount=number(row,"amount",0);
        row["dps"]=amount&&shares?json(*amount/(*shares)):json(nullptr);
        if(amount)company+=*amount;
        else company_known=false;
        if(row.at("share_class")!=w.share_class)continue;
        if(amount)selected+=*amount;
        if(amount&&shares)dps+=*amount/(*shares);
        else if(!amount||*amount!=0)dps_known=false;
    }
    const bool unassigned=total&&selected+1e-8<*total;
    const bool disclosed=classes.contains(w.share_class)||total.has_value();
    const bool matched=disclosed&&!incomplete&&!conflict&&!unassigned;
    if(!disclosed)warnings.push_back("本股类分红资料缺失，无分红请明确填全年总额 0。");
    if(incomplete||unassigned)warnings.push_back("分红金额未分配至完整事件，不能推算全年每股分红。");
    if(!dps_known)warnings.push_back("请逐笔补齐现金额和参与分配股数。");
    if(w.has_h&&(!classes.contains("A")||!classes.contains("H")))company_known=false;
    out["dividends"]=events;
    out["confirmed_cash"]=confirmed;
    out["dividend_conflict"]=conflict;
    out["cash"]=matched?json(selected):(!conflict&&(!incomplete||w.announced.empty())?value(total):json(nullptr));
    out["company_cash"]=matched&&company_known?json(company):json(nullptr);
    out["dps"]=matched&&dps_known?json(dps):json(nullptr);
    out["dividends_matched"]=matched;
    const auto operating=number(x,"operating_cash"),capex=number(x,"capex",0),debt=number(x,"debt_due",0);
    const auto historical=number(x,"historical_payout",0,1e4);
    json review={{"available",nullptr},{"surplus",nullptr},{"payout_pct",nullptr},
                 {"historical_payout",value(historical)},{"payout_delta",nullptr}};
    if(operating&&capex&&debt){
        const double available=*operating-*capex-*debt;
        review["available"]=available;
        if(out.at("company_cash").is_number()){
            review["surplus"]=available-company;
            if(available<company)warnings.push_back("经营现金流扣除资本开支和到期偿债额后不足以覆盖公司分红。");
        }
    }
    if(out.at("company_cash").is_number()&&out.at("ordinary_profit").is_number()&&out.at("ordinary_profit")>0){
        const double pct=100*company/out.at("ordinary_profit").get<double>();
        review["payout_pct"]=pct;
        if(historical)review["payout_delta"]=pct-*historical;
    }
    out["cash_review"]=review;
}

json project(const Window& w,const json& actual,const json& x){
    require(x.is_object(),"每个情景须单独填写假设");
    json out={{"operations",nullptr},{"warnings",json::array()},{"bridge",nullptr}};
    out["remaining"]=remaining(w,x,out);
    const auto& r=out.at("remaining");
    for(string key:{"revenue","net_profit","profit"}){
        const auto ytd=w.months==12?Number(0):number(actual,key);
        out[key]=ytd&&r.at(key).is_number()?json(*ytd+r.at(key).get<double>()):json(nullptr);
    }
    auto& warnings=out.at("warnings");
    if(out.at("revenue").is_null()||out.at("net_profit").is_null()||out.at("profit").is_null())
        warnings.push_back(w.months==12?"全年假设不全，对应结果留缺。":"累计实绩或剩余期假设不全，对应结果留缺。");
    for(auto [metric,key]:{std::pair{"net_margin","net_profit"},std::pair{"parent_margin","profit"}}){
        out[metric]=out.at("revenue").is_number()&&out.at("revenue")>0&&out.at(key).is_number()?
            json(100*out.at(key).get<double>()/out.at("revenue").get<double>()):json(nullptr);
    }
    if(w.months==12)out["bridge"]=bridge(w,actual,x,out);
    earnings(w,x,out);
    dividends(w,x,out);
    return out;
}
}

json fiscal_calculate(const json& context,const json& draft){
    const Window w(context);
    require(draft.contains("scenarios")&&draft.at("scenarios").is_object()&&draft.at("scenarios").contains("base"),
            "请提供基准情景");
    const auto actual=present(context,"actual")?context.at("actual"):json::object();
    require(actual.is_object(),"基期实绩格式不符");
    json out={{"formula","1.5-fiscal"},{"target_year",w.target},{"period",w.period},{"code",w.code},
              {"date",w.date},{"share_class",w.share_class},{"months",w.months},{"actual",actual}};
    for(auto key:{"listed","release_id","snapshot_id"})if(context.contains(key))out[key]=context.at(key);
    for(const auto& [name,x]:draft.at("scenarios").items()){
        require(name=="base"||name=="bear"||name=="bull","未知的预测情景");
        out["scenarios"][name]=project(w,actual,x);
    }
    return out;
}

namespace {
struct Receipt {
    double amount;
    int days;
    double pv(double rate) const{
        return amount/std::pow(1+rate/100,days/365.);
    }
};
double sum_pv(const std::vector<Receipt>& receipts,double rate){
    double total=0;
    for(const auto& cash:receipts)total+=cash.pv(rate);
    return total;
}
// 非负现金流且目标价为正，现值随收益率严格递减。以年化增长因子的
// 对数作二分变量，避免短持有期内直接搜索极大的百分比。
json annual_return(const std::vector<Receipt>& receipts,double close){
    double lo=-700,hi=700;
    for(int i=0;i<100;++i){
        const double mid=(lo+hi)/2;
        double pv=0;
        for(const auto& cash:receipts)if(cash.amount>0)
            pv+=cash.amount*std::exp(-mid*cash.days/365.);
        if(pv>close)lo=mid;
        else hi=mid;
    }
    if(lo<=-700||hi>=700)return nullptr;
    return 100*std::expm1((lo+hi)/2);
}

struct Pricing {
    string target;
    int days=0;
    Number required,safety,reduce,exit,close;
    bool ex_dividend;
    explicit Pricing(const Window& w,const json& context,const json& prices):
        target(text(prices,"target_date")),required(number(prices,"return_pct",0,100)),
        safety(number(prices,"safety_pct",0,100)),reduce(number(prices,"reduce_pct",0,100)),
        exit(number(prices,"exit_pct",0,100)),close(number(context,"close",0)),
        ex_dividend(flag(prices,"ex_dividend")){
        if(!target.empty()){
            days=int((day(target)-day(w.date)).count());
            require(days>0,"目标日须晚于估值日");
        }
        require(!safety||*safety<100,"安全边际不能达到 100%");
        require((!required||!reduce||*reduce<=*required)&&(!reduce||!exit||*exit<=*reduce)&&
                (!required||!exit||*exit<=*required),"年化门槛须满足退出 ≤ 减仓 ≤ 目标回报");
        if(close&&*close==0)close.reset();
    }
};

json price_scenario(const Window& w,const Pricing& p,const json& s,Number pe,json& warnings,const string& label){
    json out={{"pe",value(pe)},{"target_price",nullptr},{"pv",nullptr},{"terminal_pv",nullptr},
              {"dividend_pv",nullptr},{"reduce_price",nullptr},{"exit_price",nullptr},
              {"discount_pct",nullptr},{"irr_pct",nullptr},{"flows",json::array()}};
    const bool loss=(s.at("profit").is_number()&&s.at("profit")<=0)||
                    (s.at("ordinary_profit").is_number()&&s.at("ordinary_profit")<=0);
    if(loss||!s.at("eps").is_number()||s.at("eps")<=0||!pe){
        warnings.push_back(label+(loss?"归母或普通股利润非正，暂停 PE 估值。":"缺少有效正 EPS 或 PE，暂停该情景的 PE 估值。"));
        return out;
    }
    const double target=s.at("eps").get<double>()*(*pe);
    out["target_price"]=target;
    if(!p.days||!p.ex_dividend)return out;
    bool complete=s.at("dividends_matched").get<bool>();
    std::vector<Receipt> receipts;
    for(auto event:s.at("dividends")){
        if(event.at("share_class")!=w.share_class)continue;
        const auto ex=text(event,"ex_date"),pay=text(event,"pay_date");
        const bool stated=present(event,"entitled"),right=flag(event,"entitled");
        event["included"]=false;
        event["receivable"]=false;
        event["pv"]=nullptr;
        if(event.at("status")=="paid"||(!pay.empty()&&pay<=w.date))
            event["reason"]="已支付";
        else if(!ex.empty()&&(ex<=w.date||ex>p.target))
            event["reason"]=ex<=w.date?"买入时已除息":"卖出后才除息";
        else if(stated&&!right)event["reason"]="明确不享有";
        else if(event.at("dps")==0||(present(event,"amount")&&event.at("amount")==0))event["reason"]="金额为零";
        else if((ex.empty()&&!stated)||pay.empty()||!event.at("dps").is_number()){
            complete=false;
            event["reason"]="收息权、收款日或每股金额待核";
        }else{
            const Receipt cash{event.at("dps").get<double>(),int((day(pay)-day(w.date)).count())};
            receipts.push_back(cash);
            event["days"]=cash.days;
            event["included"]=true;
            event["receivable"]=pay>p.target;
            event["reason"]=ex.empty()?"按本人假设享有收息权":"持有期间取得收息权";
            if(ex.empty())warnings.push_back(label+"除息日待核，按手填收息权试算。");
            if(p.required)event["pv"]=cash.pv(*p.required);
        }
        out["flows"].push_back(event);
    }
    if(!complete){
        warnings.push_back(label+"分红资料不全或有冲突，折现价格留缺。");
        return out;
    }
    if(p.required)out["dividend_pv"]=sum_pv(receipts,*p.required);
    if(p.required&&p.safety){
        // Local, one-variable-at-a-time changes in the discounted base value.
        const double factor=(1-*p.safety/100)/std::pow(1+*p.required/100,p.days/365.);
        out["sensitivity"]={{"eps_cent",.01*(*pe)*factor},{"pe_turn",s.at("eps").get<double>()*factor},
            {"dividend_pct",receipts.empty()?json(nullptr):json(out.at("dividend_pv").get<double>()*.01*(1-*p.safety/100))}};
    }
    receipts.push_back({target,p.days});
    if(p.required){
        const double pv=sum_pv(receipts,*p.required);
        out["pv"]=pv;
        out["terminal_pv"]=receipts.back().pv(*p.required);
        if(p.close)out["discount_pct"]=100*(1-*p.close/pv);
    }
    if(p.reduce)out["reduce_price"]=sum_pv(receipts,*p.reduce);
    if(p.exit)out["exit_price"]=sum_pv(receipts,*p.exit);
    if(p.close)out["irr_pct"]=annual_return(receipts,*p.close);
    return out;
}
}

json fiscal_prices(const json& context,const json& result,const json& prices){
    const Window w(context);
    require(prices.is_object(),"请核对估值参数");
    require(result.at("code")==w.code&&result.at("date")==w.date&&result.at("period")==w.period&&
            result.at("target_year")==w.target&&result.at("share_class")==w.share_class,
            "测算结果与证券、股类、估值日或报告期不符");
    for(auto key:{"listed","release_id","snapshot_id"})if(context.contains(key)||result.contains(key))
        require(context.contains(key)&&result.contains(key)&&context.at(key)==result.at(key),
                "测算结果与证券上市身份、行情批次或资料快照不符");
    const Pricing p(w,context,prices);
    const auto pe=present(prices,"pe")?prices.at("pe"):json::object();
    require(pe.is_object(),"请按情景填写 PE");
    json out={{"formula","fiscal-day-365-v1"},{"days",p.days?json(p.days):json(nullptr)},
              {"close",value(p.close)},{"base_price",nullptr},{"bear_price",nullptr},
              {"buy_limit",nullptr},{"warnings",json::array()}};
    auto& warnings=out.at("warnings");
    if(!p.days||!p.ex_dividend)warnings.push_back("请填写目标日并确认除息口径，当前仅试算卖价。");
    if(!p.close)warnings.push_back("估值日无有效收盘价，当前折价和年化回报留缺。");
    for(const auto& [name,s]:result.at("scenarios").items()){
        const auto multiple=number(pe,name,1e-10,1e6);
        out["scenarios"][name]=price_scenario(w,p,s,multiple,warnings,
                                             name=="base"?"基准":name=="bear"?"悲观":"乐观");
    }
    const auto& scenarios=out.at("scenarios");
    const auto& base=scenarios.at("base");
    for(auto key:{"target_price","discount_pct","irr_pct","reduce_price","exit_price"})out[key]=base.at(key);
    if(base.at("pv").is_number()&&p.safety)out["base_price"]=base.at("pv").get<double>()*(1-*p.safety/100);
    if(scenarios.contains("bear"))out["bear_price"]=scenarios.at("bear").at("pv");
    if(out.at("base_price").is_number()&&out.at("bear_price").is_number())
        out["buy_limit"]=std::min(out.at("base_price").get<double>(),out.at("bear_price").get<double>());
    else warnings.push_back("买入上限需完整的基准折后价和悲观可接受价。");
    return out;
}
}
