#include "market.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace cs {
namespace {
using N=std::optional<double>;
N number(const json& row,const char* name){
    auto it=row.find(name);
    if(it==row.end()||!it->is_number())return {};
    auto v=it->get<double>();
    return std::isfinite(v)?N(v):N{};
}
json value(N v){return v&&std::isfinite(*v)?json(*v):json(nullptr);}
N ratio(N a,N b,double scale=100){
    if(!a||!b||*b<=0)return {};
    return *a / *b * scale;
}
N difference(N a,N b){
    if(!a||!b)return {};
    return *a-*b;
}
N average(N a,N b){
    if(!a||!b||*a<=0||*b<=0)return {};
    return (*a+*b)/2;
}
N debt_items(const json& row,bool short_only=false){
    N result;
    for(auto k:{"short_loan","long_loan","bonds","short_bonds","due","lease"}){
        if(short_only&&std::string(k)!="short_loan"&&std::string(k)!="due"&&std::string(k)!="short_bonds")continue;
        if(auto amount=number(row,k))result=result.value_or(0)+*amount;
    }
    return result;
}
N capital(const json& row){
    auto equity=number(row,"total_equity"),debt=debt_items(row),cash=number(row,"cash");
    if(!equity||!debt||!cash)return {};
    return *equity+*debt-*cash;
}
N nopat(const json& row){
    auto ebit=number(row,"ebit"),interest=number(row,"interest_expense");
    auto before=number(row,"profit_before_tax");
    auto tax_rate=ratio(number(row,"tax"),before,1);
    if(!tax_rate||*tax_rate<0||*tax_rate>1)return {};
    if(!ebit&&interest&&before)ebit=*before+*interest;
    if(!ebit)return {};
    return *ebit*(1-*tax_rate);
}

json compute_year(const json& f,const json& prev){
    auto revenue=number(f,"revenue"),profit=number(f,"profit"),net=number(f,"net_profit");
    auto ocf=number(f,"ocf"),capex=number(f,"capex"),debt=debt_items(f);
    auto fcf=difference(ocf,capex);
    json row={{"period",f.at("period")},{"pub",f.at("pub")},{"source",f.value("source","")}};
    for(auto name:{"revenue","cost","profit","net_profit","adjusted_profit","eps","equity",
                   "assets","liabilities","cash","ocf","capex","receivables","inventory",
                   "total_equity","interest_expense","tax","profit_before_tax",
                   "short_loan","long_loan","bonds","short_bonds","due","lease",
                   "current_assets","current_liabilities","goodwill"})
        row[name]=value(number(f,name));
    for(auto key:{"revenue","profit","adjusted_profit","eps"}){
        auto prior=number(prev,key);
        row[std::string(key)+"_yoy"]=value(ratio(difference(number(f,key),prior),prior));
    }
    row["gross_margin"]=value(ratio(difference(revenue,number(f,"cost")),revenue));
    row["net_margin"]=value(ratio(net,revenue));
    row["roe"]=value(ratio(profit,average(number(f,"equity"),number(prev,"equity"))));
    row["roic"]=value(ratio(nopat(f),average(capital(f),capital(prev))));
    row["cash_conversion"]=value(ratio(ocf,net));
    row["fcf"]=value(fcf);
    row["fcf_margin"]=value(ratio(fcf,revenue));
    row["debt"]=value(debt);
    row["capital"]=value(capital(f));
    row["nopat"]=value(nopat(f));
    auto coverage=ratio(number(f,"profit_before_tax"),number(f,"interest_expense"),1);
    row["interest_coverage"]=coverage?json(*coverage+1):json(nullptr);
    row["net_debt"]=value(difference(debt,number(f,"cash")));
    row["debt_ratio"]=value(ratio(number(f,"liabilities"),number(f,"assets")));
    row["short_debt"]=value(debt_items(f,true));
    row["goodwill_pct"]=value(ratio(number(f,"goodwill"),number(f,"total_equity")));
    row["current_ratio"]=value(ratio(number(f,"current_assets"),number(f,"current_liabilities"),1));
    for(auto k:{"receivables","inventory"}){
        auto a=number(prev,k),b=number(f,k);
        N mean;
        if(a&&b&&*a>=0&&*b>=0)mean=(*a+*b)/2;
        row[std::string(k)+"_days"]=value(ratio(mean,std::string(k)=="inventory"?number(f,"cost"):revenue,365));
    }
    return row;
}
using Records=std::map<int,const json*>;
Records annual_records(const json& c,const std::string& day){
    // Incorporate only the latest revision that was visible at the selected close.
    Records years;
    for(auto name:{"filings","financials"}){
        if(!c.contains(name))continue;
        for(const auto& item:c.at(name)){
            auto p=item.at("period").get<std::string>(),pub=item.at("pub").get<std::string>();
            if(!p.ends_with("-12-31")||p>day||!visible(pub,day))continue;
            int year=std::stoi(p.substr(0,4));
            auto& found=years[year];
            if(!found||publication_key(found->at("pub"))<=publication_key(pub))found=&item;
        }
    }
    return years;
}
void liquidity_basis(json& row,const json& c,const std::string& day){
    const json* note=nullptr;
    if(c.contains("cash_notes"))for(const auto& n:c.at("cash_notes")){
        if(n.at("period")!=row.at("period")||!visible(n.at("pub").get<std::string>(),day))continue;
        if(!note||publication_key(note->at("pub"))<publication_key(n.at("pub")))note=&n;
    }
    N restricted;
    if(note){
        restricted=number(*note,"restricted_cash");
        row["restricted_source"]=note->at("source");
        row["restricted_note"]=note->value("note","");
        row["restricted_pub"]=note->at("pub");
    }
    auto available=difference(number(row,"cash"),restricted);
    if(available&&*available<0)available.reset();
    row["restricted_cash"]=value(restricted);
    row["available_cash"]=value(available);
    row["short_debt_pct"]=value(ratio(number(row,"short_debt"),available));
    row["net_debt_adjusted"]=value(difference(number(row,"debt"),available));
}
struct Payments {
    std::string since,until;
    bool multi_class;
    std::map<std::string,const json*> latest;
    Payments(const json& c,const std::string& day):multi_class(c.value("has_h",false)){
        for(auto& d:c.at("dividends")){
            if(!visible(d.at("pub").get<std::string>(),day))continue;
            auto& current=latest[d.at("id").get<std::string>()];
            if(!current||publication_key(current->at("pub"))<publication_key(d.at("pub")))current=&d;
        }
        if(c.contains("dividend_since")&&c.at("dividend_since").is_string())since=c["dividend_since"].get<std::string>();
        if(c.contains("dividend_until")&&c.at("dividend_until").is_string())until=c["dividend_until"].get<std::string>();
    }
    // Annual payout is grouped by profit year. Coverage compares cash flows
    // in the same calendar period, using verified payment dates only.
    N sum(int start,int end,const std::string& day,bool payout)const{
        auto from=std::to_string(start)+"-01-01";
        auto to=std::to_string(end)+"-12-31";
        auto required=payout?std::min(day,std::to_string(end+1)+"-12-31"):to;
        if(multi_class||since.empty()||since>from||until<required||to>day)return {};
        double total=0;
        for(const auto& [key,p]:latest){
            const auto& d=*p;
            if(d.value("cancelled",false)||d.at("ex")>day)continue;
            if(payout){
                if(d.at("year")!=end)continue;
            }else{
                auto paid=d.value("paid","");
                if(paid.empty()){
                    if(d.at("ex")>=from&&d.at("ex")<=to)return {};
                    continue;
                }
                if(paid<from||paid>to)continue;
            }
            auto amount=number(d,"cash_a");
            if(!amount||*amount<0)return {};
            total+=*amount;
        }
        return total;
    }
};
N sum_years(const Records& years,int y,const char* key){
    double sum=0;
    for(int i=y-4;i<=y;++i){
        if(!years.count(i))return {};
        auto item=number(*years.at(i),key);
        if(!item)return {};
        sum+=*item;
    }
    return sum;
}
void multiyear(json& row,const Records& years,int y,int listed){
    N cash,profits,investment,delta,profit_change;
    if(y>=listed+4){
        cash=sum_years(years,y,"ocf");
        profits=sum_years(years,y,"net_profit");
        investment=sum_years(years,y,"capex");
    }
    row["ocf_5y"]=value(cash);
    row["net_profit_5y"]=value(profits);
    row["fcf_5y"]=value(difference(cash,investment));
    auto conversion=ratio(cash,profits);
    if(conversion){
        double absolute=0;
        for(int i=y-4;i<=y;++i)absolute+=std::abs(*number(*years.at(i),"net_profit"));
        if(*profits<0.01*absolute)conversion.reset();
    }
    row["cash_conversion_5y"]=value(conversion);
    N incremental;
    if(y>=listed+5&&years.count(y-5)){
        const auto& prior=*years.at(y-5);
        auto initial=capital(prior);
        delta=difference(number(row,"capital"),initial);
        profit_change=difference(number(row,"nopat"),nopat(prior));
        if(initial&&*initial>0&&delta&&*delta>=*initial*.01)
            incremental=ratio(profit_change,delta);
    }
    row["capital_change_5y"]=value(delta);
    row["nopat_change_5y"]=value(profit_change);
    row["incremental_roic"]=value(incremental);
}
json annual_rows(const json& c,const std::string& day,bool summary){
    const int listed=std::stoi(c.at("listed").get<std::string>().substr(0,4));
    const auto years=annual_records(c,day);
    auto rows=json::array();
    if(years.empty())return rows;
    const int last=years.rbegin()->first;
    const json empty=json::object();
    std::optional<Payments> payments;
    if(!summary)payments.emplace(c,day);
    for(int y=last;y>=std::max(listed,last-(summary?0:9));--y){
        if(!years.count(y)){
            rows.push_back({{"period",std::to_string(y)+"-12-31"},{"pub",nullptr}});
            continue;
        }
        auto row=compute_year(*years.at(y),years.count(y-1)?*years.at(y-1):empty);
        multiyear(row,years,y,listed);
        if(payments){
            liquidity_basis(row,c,day);
            auto dividend=payments->sum(y,y,day,true);
            auto paid=y>=listed+4?payments->sum(y-4,y,day,false):N{};
            row["dividend_amount"]=value(dividend);
            row["payout_pct"]=value(ratio(dividend,number(row,"profit")));
            row["paid_5y"]=value(paid);
            row["dividend_coverage_5y"]=value(ratio(number(row,"fcf_5y"),paid,1));
            if(payments->multi_class)row["dividend_note"]="多股类派息覆盖未核实，暂不计算公司分红率与覆盖倍数";
            else if(!paid)row["dividend_note"]="五年实际派现记录覆盖不足";
            else if(!*paid)row["dividend_note"]="五年内未支付股息，覆盖倍数不适用";
        }
        rows.push_back(std::move(row));
    }
    return rows;
}
}
json financial_summary(const json& c,const std::string& day){
    auto rows=annual_rows(c,day,true);
    json summary={{"period",rows.empty()?"":rows.front().at("period").get<std::string>()}};
    for(auto key:{"roe","roic","fcf","debt_ratio","cash_conversion_5y","interest_coverage"})
        summary[key]=rows.empty()?json(nullptr):rows.front().at(key);
    return summary;
}
json financial_history(const json& c,const std::string& day){
    auto rows=annual_rows(c,day,false);
    auto count=std::count_if(rows.begin(),rows.end(),[](const json& row){return !row.at("pub").is_null();});

    // Always use A-share inputs for the per-share model, even if the user is
    // separately inspecting whole-company multiples on an A+H stock.
    auto quote=valuation(c,day,false,false);
    auto dividend=number(quote,"yield"),price=number(quote,"close");
    N dps,eps;
    if(dividend&&price)dps=(*dividend)*(*price)/100;
    std::string eps_basis;
    if(!rows.empty()){
        eps=number(rows.front(),"eps");
        if(eps)eps_basis="年报基本每股收益";
        else{
            const json* shares=nullptr;
            for(const auto& entry:c.at("shares")){
                if(entry.at("date")>day||!visible(entry.at("pub").get<std::string>(),day))continue;
                if(!shares||entry.at("date")>shares->at("date")||
                    (entry.at("date")==shares->at("date")&&publication_key(entry.at("pub"))>publication_key(shares->at("pub"))))shares=&entry;
            }
            if(shares)eps=ratio(number(rows.front(),"profit"),number(*shares,"total"),1);
            if(eps)eps_basis="年报归母净利润 ÷ 所选日总股本（估算）";
        }
    }
    return {{"rows",std::move(rows)},{"count",count},{"eps",value(eps)},{"eps_basis",eps_basis},
            {"dividend",value(dps)},{"dividend_reason",quote.at("reason").at("yield")}};
}
}
