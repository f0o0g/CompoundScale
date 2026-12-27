#include "research/evidence.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>

namespace cs {
namespace {
using std::string;
string text(const json& row,const char* key) {
    auto it=row.find(key);
    return it!=row.end()&&it->is_string()?it->get<string>():"";
}
string format(double value,int digits=2) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    if(value==0)return "0";
    if(std::abs(value)<0.5*std::pow(10.,-digits))out<<std::scientific;
    else out<<std::fixed;
    out<<std::setprecision(digits)<<value;
    return out.str();
}
// Omit missing inputs rather than turning them into zero or deriving ratios from partial totals.
struct Line {
    const json& row;
    string body;
    void append(const string& label,const string& value) {
        if(!body.empty())body+="，";
        body+=label+" "+value;
    }
    void add(const char* key,const char* label,const char* unit="亿元",double divisor=1e8,int digits=2) {
        auto it=row.find(key);
        if(it!=row.end()&&it->is_number())append(label,format(it->get<double>()/divisor,digits)+unit);
    }
    void pct(const char* key,const char* label){add(key,label,"%",1);}
    void metric(const char* key,const string& label) {
        if(row.at(key).is_number())add(key,label.c_str(),string(key)=="yield"?"%":"倍",1);
        else append(label,"未计算（"+text(row.at("reason"),key)+"）");
    }
};
const json* latest_income(const json& c,const string& day) {
    const json* selected=nullptr;
    for(auto table:{"filings","earnings"})if(c.contains(table)){
        for(const auto& f:c.at(table)){
            if(f.at("period")>day||!visible(text(f,"pub"),day))continue;
            if(!selected||f.at("period")>selected->at("period")||
               (f.at("period")==selected->at("period")&&publication_key(f.at("pub"))>=publication_key(selected->at("pub"))))selected=&f;
        }
    }
    return selected;
}
}
json research_evidence(const Market& market,const string& code,const string& date) {
    const string day=date.empty()?market.dates.back():date;
    if(!std::binary_search(market.dates.begin(),market.dates.end(),day))
        throw std::invalid_argument("证据截止日须为该批次中有记录的交易日");
    const auto& companies=market.data.at("securities");
    auto found=std::find_if(companies.begin(),companies.end(),[&](const json& c){return c.at("code")==code;});
    if(found==companies.end())throw std::invalid_argument("所选数据批次未收录该证券");
    const auto& c=*found;
    if(!market.member(c,day))
        throw std::invalid_argument("所选交易日不在该证券上市区间内");

    json out={{"code",code},{"name",c.at("name")},{"date",day},{"release_id",market.version},{"cards",json::array()}};
    auto& cards=out.at("cards");
    auto card=[&](const char* id,const char* title,const string& body,const string& source,
                  const string& period,const string& pub,const json& tags) {
        if(body.empty())return;
        cards.push_back({{"id",id},{"title",title},{"body",body},{"source",source},
                         {"period",period},{"pub",pub},{"tags",tags}});
    };
    const auto rolling=valuation(c,day,false,false),annual=valuation(c,day,true,false);
    const auto history=financial_history(c,day);
    const string close=day+" 15:00:00";
    // Market-derived facts are as of the selected close. Raw feed URLs may contain later dates.
    Line price{rolling,{}},fy{annual,{}},marketCap{rolling.at("evidence").at("pe"),{}};
    price.add("close","A 股收盘价","元",1);
    marketCap.add("numerator","折算市值");
    price.metric("pe","滚动 PE");price.metric("pb","最新 PB");
    fy.metric("pe","年报 PE");fy.metric("pb","年报 PB");
    string multiples=price.body+"。"+fy.body+"。";
    if(!marketCap.body.empty())multiples+=marketCap.body+"（A 股价乘总股本）。";
    if(!text(rolling,"period").empty())multiples+="滚动截止 "+text(rolling,"period")+"。";
    if(!text(annual,"period").empty())multiples+="年报截止 "+text(annual,"period")+"。";
    if(c.value("has_h",false)){
        const auto whole=valuation(c,day,false,true);
        Line other{whole,{}};
        other.metric("pe","A+H 整体滚动 PE");
        multiples+=other.body+"。";
    }
    card("valuation","收盘估值",multiples,"本批次 · A 股收盘价、有效股本与估值明细",day,close,
         {"graham","schloss","buffett","lynch","munger","cycle","devil"});
    Line yield{rolling,{}},annualYield{annual,{}},dividend{history,{}};
    yield.metric("yield","滚动股息率");
    auto fiscalYear=text(annual,"period").substr(0,4);
    annualYield.metric("yield",fiscalYear.empty()?"年报股息率":fiscalYear+" 年报股息率");
    dividend.add("dividend","滚动每股派现折算","元",1,4);
    card("dividend","实际派现与股息率",yield.body+"，"+annualYield.body+"。"+
         (dividend.body.empty()?"":dividend.body+"。")+"仅计已除息的 A 股税前现金分红，股息率分母为 A 股市值。",
         "本批次 · 实施分红、股本和 A 股收盘价",day,close,{"dividend","graham","buffett","devil"});
    if(const auto* f=latest_income(c,day)){
        Line line{*f,{}};
        line.add("revenue","营收");line.add("net_profit","合并净利润");line.add("profit","归母净利润");
        line.add("eps","基本 EPS","元",1,4);
        auto source=text(*f,"source");
        if(!line.body.empty())card("income","最新累计实绩","年初至 "+text(*f,"period")+"，"+line.body+"。",
            source.empty()?"本批次 · 已披露累计利润表":source,text(*f,"period"),text(*f,"pub"),
            {"lynch","cycle","buffett","munger","devil","forensic"});
    }
    const auto& rows=history.at("rows");
    if(rows.empty())return out;
    const auto& f=rows.front();
    const string period=text(f,"period"),pub=text(f,"pub");
    const auto source=text(f,"source").empty()?"本批次 · 可见年度报表":text(f,"source");
    auto report=[&](const char* id,const char* title,const Line& line,const json& tags,
                    const string& note="",size_t years=1) {
        if(line.body.empty())return;
        string latest=pub;
        for(size_t i=1;i<std::min(years,rows.size());++i){
            auto stamp=text(rows.at(i),"pub");
            if(publication_key(stamp)>publication_key(latest))latest=stamp;
        }
        card(id,title,line.body+"。"+note,source,period,latest,tags);
    };
    Line growth{f,{}};
    growth.add("revenue","营收");growth.pct("revenue_yoy","营收同比");
    growth.add("profit","归母净利润");growth.pct("profit_yoy","归母同比");
    growth.add("adjusted_profit","扣非归母净利润");growth.pct("adjusted_profit_yoy","扣非同比");
    report("growth","年报增长与扣非",growth,{"lynch","cycle","forensic","munger","devil"},
           "同比只在相邻年度数据齐备且基期为正时列示。",2);

    Line returns{f,{}};
    returns.pct("gross_margin","毛利率");returns.pct("net_margin","合并净利率");
    returns.pct("roe","平均净资产收益率");returns.pct("roic","估算 ROIC");
    report("returns","盈利与资本回报",returns,{"buffett","munger","lynch","cycle","devil"},
           "ROE 用归母净利润除以期初期末平均归母权益，ROIC 用估算税后经营利润除以平均投入资本。",2);

    Line assets{f,{}};
    assets.add("current_assets","流动资产");assets.add("liabilities","负债合计");
    if(f.at("current_assets").is_number()&&f.at("liabilities").is_number())
        assets.append("流动资产减全部负债",format((f.at("current_assets").get<double>()-f.at("liabilities").get<double>())/1e8)+"亿元");
    assets.add("equity","归母权益");assets.add("current_ratio","流动比率","倍",1);assets.pct("goodwill_pct","商誉占总权益");
    report("assets","资产折价核对",assets,{"graham","schloss","forensic","devil"},
           "合并账面口径，未做变现折价与少数股东权益调整。");

    Line debt{f,{}};
    debt.pct("debt_ratio","资产负债率");debt.add("cash","货币资金");
    debt.add("short_debt","主要短债");debt.add("debt","主要有息债务");
    debt.add("interest_coverage","利息保障倍数","倍",1);
    report("debt","现金与偿债",debt,{"graham","schloss","dividend","cycle","forensic","devil"},
           "债务仅汇总已列示项目，货币资金未扣受限部分。");

    Line turnover{f,{}};
    turnover.add("receivables","应收账款");turnover.add("inventory","存货");
    turnover.add("receivables_days","应收周转天数","天",1);turnover.add("inventory_days","存货周转天数","天",1);
    report("turnover","库存与回款",turnover,{"cycle","lynch","forensic","schloss","devil"},
           "周转天数采用期初期末平均余额，分别按营收、营业成本折算 365 天。",2);

    Line cash{f,{}};
    cash.add("ocf","经营现金净流入");cash.add("net_profit","合并净利润");cash.pct("cash_conversion","经营现金净流入占合并净利润");
    cash.add("capex","购建长期资产付现");cash.add("fcf","自由现金流");
    report("cash","利润与现金流",cash,{"buffett","munger","dividend","forensic","devil"},
           "自由现金流按经营现金净流入减购建长期资产付现估算。");

    Line five{f,{}};
    five.add("ocf_5y","五年经营现金净流入");five.add("net_profit_5y","五年合并净利润");
    five.pct("cash_conversion_5y","累计现金转化率");five.add("fcf_5y","五年自由现金流");
    five.pct("incremental_roic","五年增量 ROIC");
    report("five_year","五年现金与再投资",five,{"buffett","munger","dividend","cycle","forensic"},
           "累计值取截至该财年的连续五年。增量 ROIC 按税后经营利润变化除以投入资本变化估算。",6);

    Line payout{f,{}};
    payout.add("dividend_amount","该财年已实施派现");payout.pct("payout_pct","派现占归母净利润");
    payout.add("paid_5y","五年实际支付");payout.add("dividend_coverage_5y","五年自由现金流覆盖","倍",1);
    if(!payout.body.empty())card("payout","分红与现金覆盖",payout.body+"。财年派现按归属期，五年支付按实际发放日统计。",
         "本批次 · 年报和已实施派现明细",period,close,{"dividend","buffett","devil"});

    string series,latest;
    size_t count=0;
    for(size_t i=0;i<std::min<size_t>(rows.size(),5);++i){
        const auto& row=rows.at(i);
        if(i)series+="，";
        series+=text(row,"period").substr(0,4)+" 年 ";
        if(!row.contains("profit")||!row.at("profit").is_number()){series+="缺失";continue;}
        series+=format(row.at("profit").get<double>()/1e8);
        auto stamp=text(row,"pub");
        if(publication_key(stamp)>publication_key(latest))latest=stamp;
        ++count;
    }
    if(count>=2)card("cycle","历年归母利润","归母净利润（亿元）按财年列示，"+series+"。",
                      "本批次 · 近五年可见年报，缺年不递补",period,latest,
                      {"cycle","lynch","munger","schloss","buffett","devil"});
    return out;
}
}
