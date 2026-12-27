#include "market/disclosures.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace cs;
static void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
int main()try{
    auto batch=import_batch("samples/real");
    auto& c=batch.at("securities")[0];
    const std::string first="2025-10-30",day="2025-10-31";
    c.erase("dividend_since");c.erase("dividend_until");
    json notice={{"pub","2025-05-10"},{"ex","2025-05-20"},{"year",2024},{"id","interim"},
                 {"base_a",900},{"per_ten",1},{"cash_a",90},{"source","https://example.org/event"},{"verified",true}};
    c["dividends"]=json::array({notice});
    json review={{"since","2024-01-01"},{"until",day},{"pub","2025-10-30 15:00"},
                 {"ids",json::array({"interim"})},{"zero",false},{"verified",true}};
    c["dividend_reviews"]=json::array({review});
    c["shares"]=json::array({
        json{{"pub","2024-12-31"},{"date","2025-01-01"},{"total",1000},{"a",1000}},
        json{{"pub","2025-05-01"},{"date","2025-06-01"},{"total",1200},{"a",1200}},
        json{{"pub","2025-10-30 15:00:01"},{"date","2025-06-01"},{"cancelled",true}}});
    c["filings"]=json::array({
        json{{"pub","2025-04-11"},{"period","2024-12-31"},{"profit",100},{"equity",500}},
        json{{"pub","2025-10-30 15:00"},{"period","2024-12-31"},{"profit",200},{"equity",700}},
        json{{"pub","2025-10-30 15:01"},{"period","2024-12-31"},{"cancelled",true}}});
    auto old=valuation(c,first,true,false);
    check(old["evidence"]["yield"]["numerator"]==90&&old["evidence"]["pe"]["denominator"]==200,"as-of correction");
    check(effective_shares(c,first)->at("total")==1200&&effective_shares(c,day)->at("total")==1000,"capital withdrawal");
    check(valuation(c,day,true,false).at("pe").is_null()&&financial_summary(c,day).at("period")=="","withdrawn filing reused");
    check(income_versions(c,day,true).empty()&&income_versions(c,first,true).at("2024-12-31")->at("profit")==200,
          "research used a withdrawn filing");
    auto correction=notice;
    correction["cash_a"]=180;correction["per_ten"]=2;correction["pub"]="2025-10-30 15:05";
    c["dividends"].push_back(correction);
    check(valuation(c,day,false,false)["yield"].is_null(),"stale review reused");
    review["pub"]=day+" 14:59";
    c["dividend_reviews"].push_back(review);
    Market m(batch,now_cn(),"real");
    auto a=disclosures(m,"600900",first),b=disclosures(m,"600900",day);
    check(a["filings"].size()==2&&a["dividends"].size()==1&&a["shares"].size()==2,"after-close data leaked");
    check(b["filings"].front()["state"]=="cancelled"&&b["dividends"].size()==2&&
          b["rolling"]["amount_a"]==180&&b["annual"]["amount_a"].is_null(),"bad revision chain");
    auto row=m.coverage(first,day)["rows"].front();
    check(row["filings"]==0&&row["shares"]==1&&row["share_revisions"]==1&&row["filing_revisions"]==2&&
          row["strict_yield"].is_number(),"coverage did not resolve cancellations");
    c["dividends"].clear();
    check(valuation(c,day,false,false)["yield"].is_null(),"missing evidence interpreted as zero");
    review["zero"]=true;review["ids"].clear();review["pub"]=day+" 15:00:00";
    c["dividend_reviews"].push_back(review);
    check(valuation(c,day,false,false)["yield"]==0,"confirmed zero suppressed");
    c["dividend_reviews"].back()["pub"]=day;
    check(valuation(c,day,false,false)["yield"].is_null(),"undated announcement leaked");
    std::cout<<"PASS: disclosure revisions, withdrawals, verified cash and explicit zero\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
