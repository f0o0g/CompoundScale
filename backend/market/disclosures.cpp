#include "market/disclosures.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace cs {
namespace {
using std::string;
string text(const json& row,const char* key){
    auto it=row.find(key);
    return it!=row.end()&&it->is_string()?it->get<string>():"";
}
bool numeric(const json& row,const char* key){
    auto it=row.find(key);
    return it!=row.end()&&it->is_number();
}
// Never return the whole source object. In particular, a batch can carry
// internal ingestion notes and fields that do not belong in a public citation.
json evidence(const json& row){
    json item=json::object();
    for(auto key:{"pub","source","pub_evidence","base_source","verified","locator","raw_sha256",
                  "version","precision","cancelled","period","profit","equity","date","total","a","h",
                  "other","id","year","ex","paid","cash_a","cash_h_cny","base_a","record_a","buyback_a",
                  "per_ten","dps_a","since","until","zero","ids"})
        if(row.contains(key))item[key]=row.at(key);
    const auto path=text(row,"raw_path");
    if(!path.empty()&&path.front()!='/'&&path.find("..")==string::npos&&path.find_first_of(":\\")==string::npos)
        item["raw_path"]=path;
    return item;
}
void inspect(json& item,const string& table){
    auto& gaps=item["gaps"]=json::array();
    if(text(item,"source").empty())gaps.push_back("缺少来源");
    if(item.at("state")!="effective")return;
    if(table=="filings"){
        if(!numeric(item,"profit"))gaps.push_back("缺归母净利润");
        if(!numeric(item,"equity"))gaps.push_back("缺普通股净资产");
    }else if(table=="shares"){
        if(!numeric(item,"total")||item.at("total")<=0)gaps.push_back("缺有效总股本");
        if(!numeric(item,"a"))gaps.push_back("缺独立 A 股股数");
    }else if(table=="dividends"){
        // A per-share amount on its own does not establish total cash. In
        // particular, shares outstanding are not necessarily the paying base.
        const bool ten=numeric(item,"per_ten")&&item.at("per_ten")>0;
        const bool dps=numeric(item,"dps_a")&&item.at("dps_a")>0;
        const bool base=numeric(item,"base_a")&&item.at("base_a")>0;
        if(!ten&&!dps)gaps.push_back("缺每股派息依据");
        if(numeric(item,"cash_a")&&item.at("cash_a")>=0){
            item["amount_a"]=item.at("cash_a");
            item["amount_method"]="直接列示";
        }else if(base&&(ten||dps)){
            const auto payout=ten?item.at("per_ten").get<long double>():item.at("dps_a").get<long double>();
            auto amount=payout*item.at("base_a").get<long double>()/(ten?10:1);
            item["amount_a"]=std::round(amount*100)/100;
            item["amount_method"]="按参与分配股数复算";
        }else{
            item["amount_a"]=nullptr;
            gaps.push_back(base?"缺可复算的派息金额":"缺派现总额及参与分配股数");
        }
    }
}

// Resolve versions by identity before checking the revised effective date.
// Postponing an ex-date or cancelling a filing must not revive its predecessor.
json versions(const json& company,const string& day,const string& table,const char* identity,const char* effective){
    std::map<string,std::map<string,const json*>> grouped;
    if(company.contains(table))for(const auto& row:company.at(table)){
        const auto pub=text(row,"pub");
        if(!visible(pub,day))continue;
        auto key=text(row,identity);
        if(table=="dividend_reviews")key+=" / "+text(row,"until");
        grouped[key].emplace(publication_key(pub),&row);
    }
    json rows=json::array();
    for(const auto& [key,series]:grouped){
        size_t revision=0;
        for(const auto& [stamp,row]:series){
            auto item=evidence(*row);
            item["key"]=key;
            item["revision"]=++revision;
            item["versions"]=series.size();
            item["state"]=(stamp!=series.rbegin()->first)?"superseded":
                row->value("cancelled",false)?"cancelled":text(*row,effective)>day?"pending":"effective";
            inspect(item,table);
            rows.push_back(std::move(item));
        }
    }
    std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){
        const auto x=publication_key(a.at("pub")),y=publication_key(b.at("pub"));
        return x!=y?x>y:a.at("key")<b.at("key");
    });
    return rows;
}
string preceding_year(const string& day){
    auto first=std::to_string(std::stoi(day.substr(0,4))-1)+day.substr(4);
    if(!valid_date(first))first.replace(8,2,"28");
    return first;
}
json dividend_window(const json& c,const string& day,bool annual){
    const auto value=valuation(c,day,annual,false);
    const auto year=text(value,"period").substr(0,4);
    const string start=annual?(year.empty()?"":year+"-01-01"):preceding_year(day);
    json window={{"start",start},{"end",day},{"amount_a",value.at("evidence").at("yield").at("numerator")},
                 {"reason",value.at("reason").at("yield")},{"dps",value.at("dps_total")},
                 {"dps_reason",value.at("dps_reason")},{"review",nullptr}};
    if(!start.empty()){
        if(const auto* review=dividend_review(c,day,start))window["review"]=evidence(*review);
    }
    return window;
}
}

json disclosures(const Market& market,const string& code,const string& date){
    const auto day=date.empty()?market.dates.back():date;
    if(!std::binary_search(market.dates.begin(),market.dates.end(),day))
        throw std::invalid_argument("无该交易日记录");
    const auto& stocks=market.data.at("securities");
    const auto found=std::find_if(stocks.begin(),stocks.end(),[&](const json& c){return c.at("code")==code;});
    if(found==stocks.end()||!market.member(*found,day))throw std::invalid_argument("当日名录或上市区间不含该证券");
    const auto& c=*found;
    json out={{"code",code},{"name",c.at("name")},{"release_id",market.version},{"date",day},
              {"cutoff_at",day+" 15:00:00"},{"filings",versions(c,day,"filings","period","period")},
              {"shares",versions(c,day,"shares","date","date")},{"dividends",versions(c,day,"dividends","id","ex")},
              {"dividend_reviews",versions(c,day,"dividend_reviews","since","since")},
              {"rolling",dividend_window(c,day,false)},{"annual",dividend_window(c,day,true)}};
    const auto* cap=effective_shares(c,day);
    for(auto& row:out.at("shares"))row["current"]=cap&&row.at("date")==cap->at("date")&&row.at("pub")==cap->at("pub");
    auto& gaps=out["gaps"]=json::array();
    if(!cap)gaps.push_back("缺收盘时生效的股本记录");
    const auto& reports=out.at("filings");
    if(std::none_of(reports.begin(),reports.end(),[](const auto& r){return r.at("state")=="effective";}))
        gaps.push_back("无收盘前可采用的财报");
    for(const auto& key:{"dividend_since","dividend_until","dps_since","dps_until"}){
        auto d=text(c,key);
        if(!d.empty()&&d<=day)out[key]=d;
        else if(string(key).ends_with("until")&&d>day)out[key]=day;
    }
    return out;
}
}
