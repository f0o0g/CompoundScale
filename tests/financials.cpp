#include "market.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace cs;
void check(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
void near(const json& actual,double n){
    if(!actual.is_number()||std::abs(actual.get<double>()-n)>1e-6)
        throw std::runtime_error("expected "+std::to_string(n)+" got "+actual.dump());
}
void check_multiyear(json c){
    c["filings"]=json::array();
    auto& years=c["financials"]=json::array();
    for(int y=2019;y<=2024;++y){
        years.push_back({{"period",std::to_string(y)+"-12-31"},{"pub",std::to_string(y+1)+"-04-30"},
                         {"revenue",100},{"cost",50},{"profit",10},{"net_profit",10},{"ocf",15},{"capex",5},
                         {"total_equity",60},{"equity",50},{"cash",20},{"short_loan",10},{"long_loan",50},
                         {"interest_expense",2},{"profit_before_tax",8},{"tax",0},{"receivables",10},{"inventory",5},
                         {"goodwill",6},{"current_assets",30},{"current_liabilities",10}});
    }
    years.back().update({{"long_loan",70},{"profit_before_tax",12},{"receivables",30},{"inventory",15}});
    c["cash_notes"]=json::array({json{{"period","2024-12-31"},{"pub","2025-10-30"},
                                       {"restricted_cash",5},{"source","https://example.org/report"}}});
    c["dividend_since"]="2020-01-01";
    c["dividend_until"]="2025-10-31";
    c["has_h"]=false;
    c["dividends"]=json::array({
        json{{"ex","2024-05-01"},{"paid","2024-05-02"},{"year",2023},{"cash_a",5},{"pub","2024-04-20"},{"id","one"}},
        json{{"ex","2024-12-31"},{"paid","2025-01-02"},{"year",2024},{"cash_a",4},{"pub","2024-12-25"},{"id","two"}}});
    auto latest=[&]{return financial_history(c,"2025-10-31").at("rows").at(0);};
    auto row=latest();
    near(row["cash_conversion_5y"],150);near(row["incremental_roic"],20);
    near(row["receivables_days"],73);near(row["inventory_days"],73);
    near(row["current_ratio"],3);near(row["goodwill_pct"],10);
    near(row["fcf_5y"],50);near(row["paid_5y"],5);near(row["dividend_coverage_5y"],10);
    near(row["payout_pct"],40);near(row["available_cash"],15);near(row["net_debt_adjusted"],65);
    near(row["short_debt_pct"],1000./15);
    auto summary=financial_summary(c,"2025-10-31");
    for(const auto& [k,v]:summary.items())check(row.at(k)==v,"screen and detail differ");
    check(financial_history(c,"2025-10-30")["rows"][0]["available_cash"].is_null(),"same day note");
    c["has_h"]=true;
    check(latest()["dividend_coverage_5y"].is_null()&&latest()["payout_pct"].is_null(),"incomplete H dividends");
    c["has_h"]=false;
    c["dividends"][0].erase("paid");
    check(latest()["paid_5y"].is_null(),"missing payment date");
    c["cash_notes"][0]["restricted_cash"]=20;
    near(latest()["available_cash"],0);
    check(latest()["short_debt_pct"].is_null(),"zero available cash");
    years[2]["net_profit"]=-39.9;
    years.back()["long_loan"]=50.1;
    row=latest();
    check(row["cash_conversion_5y"].is_null()&&row["incremental_roic"].is_null(),"near-zero denominators");
    years.erase(years.begin()+2);
    check(latest()["fcf_5y"].is_null(),"missing financial year");
    c["listed"]="2025-01-01";
    check(financial_summary(c,"2025-10-31")["roe"].is_null(),"prelisting financial summary");
}
int main()try{
    auto data=import_batch("samples/real");
    auto& c=data["securities"][0];
    check_multiyear(c);
    auto original=financial_history(c,"2025-10-31");
    near(original["eps"],32496172808.65/24468217716.);
    near(original["dividend"],(5138325720.36+17935203585.83)/24468217716.);
    check(original["count"]==1&&original["rows"][0]["fcf"].is_null(),"legacy fallback");
    c["filings"]=json::array();
    auto& reports=c["financials"]=json::array();
    for(int y=2013;y<=2024;++y){
        reports.push_back({{"period",std::to_string(y)+"-12-31"},{"pub",std::to_string(y+1)+"-04-30"},
                           {"revenue",100},{"profit",10},{"total_equity",60},{"equity",50},{"long_loan",50},
                           {"cash",10},{"source","test"}});
    }
    auto& last=reports.back();
    last.update({{"cost",60},{"net_profit",20},{"profit",15},{"eps",1.5},{"equity",70},
                 {"assets",200},{"liabilities",120},{"ocf",25},{"capex",36},
                 {"tax",5},{"profit_before_tax",25},{"interest_expense",5}});
    json revised=last;
    revised["pub"]="2025-10-30 15:01:00";revised["eps"]=2;
    reports.push_back(revised);
    Market market(data,"","real");
    auto fs1=market.history("600900","2025-10-30",false).at("financials");
    auto row=fs1["rows"][0];
    check(fs1["count"]==10&&fs1["rows"].back()["period"]=="2015-12-31","ten-year window");
    near(row["roe"],25);near(row["roic"],24);near(row["gross_margin"],40);near(row["net_margin"],20);
    near(row["cash_conversion"],125);near(row["fcf"],-11);near(row["debt_ratio"],60);
    near(row["net_debt"],40);near(row["interest_coverage"],6);near(row["profit_yoy"],50);
    near(fs1["eps"],1.5);near(financial_history(c,"2025-10-31")["eps"],2);
    c["listed"]="2022-05-01";
    reports.erase(reports.begin()+10);
    auto gap=financial_history(c,"2025-10-31");
    check(gap["rows"].size()==3&&gap["count"]==2&&gap["rows"][1]["pub"].is_null(),"missing year");
    check(gap["rows"][0]["roe"].is_null()&&gap["rows"][0]["profit_yoy"].is_null(),"no skipping endpoints");
    c["dividend_since"]=nullptr;
    check(financial_history(c,"2025-10-31")["dividend"].is_null(),"no missing-as-zero dividend");
    reports[0]["period"]="2013-09-30";
    try{Market bad(data,"","real");return 1;}catch(const std::invalid_argument&){}
    std::cout<<"Financial history and point-in-time tests passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
