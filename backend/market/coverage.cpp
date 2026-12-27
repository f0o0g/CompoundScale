#include "market.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace cs {
namespace {
using std::string;
string text(const json& item,const char* key){
    auto it=item.find(key);
    return it!=item.end()&&it->is_string()?it->get<string>():"";
}

void disclosures(json& row,const json& company,const string& end){
    for(const auto table:{"filings","shares"}){
        bool filings=string(table)=="filings";
        std::map<string,const json*> dates;
        size_t versions=0;
        for(const auto& r:company.at(table)){
            const auto& date=r.at(filings?"period":"date").get_ref<const string&>();
            if(date>end||!visible(r.at("pub"),end))continue;
            ++versions;
            auto& current=dates[date];
            if(!current||publication_key(r.at("pub"))>publication_key(current->at("pub")))current=&r;
        }
        row[filings?"filing_revisions":"share_revisions"]=versions-dates.size();
        std::erase_if(dates,[](const auto& kv){return kv.second->value("cancelled",false);});
        // Count each reporting period once, including after a restatement.
        row[table]=dates.size();
        row[filings?"first_filing":"first_share"]=dates.empty()?"":dates.begin()->first;
    }
    std::map<string,const json*> latest;
    for(const auto& r:company.at("dividends")){
        if(!visible(r.at("pub"),end))continue;
        auto& current=latest[r.at("id").get<string>()];
        if(!current||publication_key(r.at("pub"))>publication_key(current->at("pub")))current=&r;
    }
    size_t count=0;
    auto& tasks=row["pending_dividends"]=json::array();
    for(const auto& [id,r]:latest){
        if(r->at("ex")>end||r->value("cancelled",false))continue;
        ++count;
        auto positive=[&](const char* k){return r->contains(k)&&r->at(k).is_number()&&r->at(k)>0;};
        if(!positive("cash_a")&&!(positive("base_a")&&(positive("per_ten")||positive("dps_a")))){
            tasks.push_back({{"id",id},{"ex",r->at("ex")},{"year",r->at("year")},{"pub",r->at("pub")},
                             {"source",text(*r,"source")},{"reason",positive("base_a")?"缺税前派息金额":"缺总额及参与分配股数"}});
        }
    }
    row["dividends"]=count;
    row["unverified"]=tasks.size();
    auto v=valuation(company,end,false,false);
    row["strict_reason"]=v.at("reason").at("yield");
    row["strict_yield"]=v.at("yield");
}
}

json Market::coverage(string start,string end)const{
    if(end.empty())end=dates.back();
    if(!valid_date(end)||end>dates.back()||end<"1990-01-01")
        throw std::invalid_argument("截止日须有效且不晚于最新收盘日");
    if(start.empty()){
        start=std::to_string(std::stoi(end.substr(0,4))-1)+end.substr(4);
        if(!valid_date(start))start.replace(8,2,"28");
        start=std::max(start,string("1990-01-01"));
    }
    if(!valid_date(start)||start<"1990-01-01"||start>end)throw std::invalid_argument("历史核对区间无效");
    // A missing price can only be classified as a gap on a verified session.
    // Keep observed prices outside that calendar visible, without inventing days.
    std::set<string> calendar;
    string source;
    if(data.contains("calendar")){
        const auto& cal=data.at("calendar");
        source=cal.at("source").get<string>();
        for(const auto& day:cal.at("dates"))if(day>=start&&day<=end)calendar.insert(day.get<string>());
    }
    size_t roster_days=0;
    auto roster_gaps=json::array();
    for(const auto& day:calendar){
        if(data.contains("rosters")&&data.at("rosters").contains(day))continue;
        if(!data.contains("rosters")&&day==dates.back()&&data.value("universe","")=="sse_a")continue;
        roster_gaps.push_back(day);
    }
    if(data.contains("rosters")){
        for(const auto& [day,_]:data.at("rosters").items())if(day>=start&&day<=end)++roster_days;
    }else if(data.value("universe","")=="sse_a"&&end==dates.back()){
        roster_days=1; // Legacy batches have only the latest actual roster.
    }
    json rows=json::array();
    for(const auto& c:data.at("securities")){
        auto delisted=text(c,"delisted"),absent=text(c,"absence_observed");
        if(delisted==absent)delisted.clear();
        if(c.at("listed")>end||(!delisted.empty()&&delisted<=start)||(!absent.empty()&&absent<=start))continue;
        json row={{"code",c.at("code")},{"name",c.at("name")},{"listed",c.at("listed")},
                  {"delisted",delisted},{"absence_observed",absent},{"dps_since",text(c,"dps_since")},
                  {"dps_until",text(c,"dps_until")},{"fail_reason",text(c,"history_error")}};
        const auto& quotes=c.at("quotes");
        auto qi=std::lower_bound(quotes.begin(),quotes.end(),start,[](const json& q,const string& d){
            return q.at("date")<d;
        });
        string first,last,origin=text(c,"quote_source");
        size_t expected=0,priced=0,unknown=0,missing=0,suspended=0,untraded=0;
        auto gaps=json::array();
        bool gap=false;
        auto dayIt=calendar.begin();
        while(dayIt!=calendar.end()||(qi!=quotes.end()&&qi->at("date")<=end)){
            const bool quote=qi!=quotes.end()&&(dayIt==calendar.end()||qi->at("date")<=*dayIt);
            const auto day=quote?qi->at("date").get<string>():*dayIt;
            const bool known=dayIt!=calendar.end()&&*dayIt==day;
            if(known)++dayIt;
            const json* q=quote?&*qi++:nullptr;
            if(!member(c,day)){gap=false;continue;}
            if(known)++expected;
            if(q&&priced_quote(*q)){
                if(first.empty())first=day;
                last=day;
                if(origin.empty())origin=text(*q,"source");
                ++priced;
                if(!known)++unknown;
            }else if(q&&text(*q,"status")=="suspended")++suspended;
            else if(q&&text(*q,"status")=="untraded")++untraded;
            else if(known){
                ++missing;
                if(!gap)gaps.push_back({{"start",day},{"end",day},{"count",0}});
                auto& g=gaps.back();
                g["end"]=day;
                g["count"]=g.at("count").get<size_t>()+1;
                gap=true;
                continue;
            }
            gap=false;
        }
        row.update({{"first",first},{"last",last},{"expected",expected},{"priced",priced},
                    {"outside_calendar",unknown},{"suspended",suspended},{"untraded",untraded},
                    {"missing",missing},{"source",origin.empty()?text(data,"source"):origin}});
        row["gaps"]=std::move(gaps);
        disclosures(row,c,end);
        rows.push_back(std::move(row));
    }
    json report={{"release_id",version},{"start",start},{"end",end},{"as_of",dates.back()},
                 {"calendar_source",source},{"days",calendar.size()},{"roster_days",roster_days}};
    report["roster_gaps"]=std::move(roster_gaps);
    report["rows"]=std::move(rows);
    return report;
}
}
