#include "app/calendar.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <stdexcept>

namespace cs {
namespace {
using namespace std::chrono;
using std::string;

// SSE annual closing notices. The published weekend makeup days also stay
// closed. Do not extend this range until a new exchange notice is verified.
constexpr const char* notices[]={
    "https://big5.sse.com.cn/site/cht/www.sse.com.cn/disclosure/announcement/general/c/c_20241223_10767108.shtml",
    "https://www.sse.com.cn/disclosure/dealinstruc/closed/c/c_20251222_10802510.shtml",
    "https://www.sse.com.cn/disclosure/dealinstruc/closed/c/c_20261224_10842072.shtml"
};
constexpr std::pair<int,int> holidays[]={
    {20250101,20250101},{20250128,20250204},{20250404,20250406},
    {20250501,20250505},{20250531,20250602},{20251001,20251008},
    {20260101,20260103},{20260215,20260223},{20260404,20260406},
    {20260501,20260505},{20260619,20260621},{20260925,20260927},{20261001,20261007},
    {20270101,20270103},{20270205,20270213},{20270403,20270405},
    {20270501,20270505},{20270609,20270609},{20270915,20270915},{20271001,20271007}
};

// sys_days is only used for arithmetic on already-local calendar dates.
sys_days date(const string& iso){
    return year{std::stoi(iso.substr(0,4))}/unsigned(std::stoi(iso.substr(5,2)))/unsigned(std::stoi(iso.substr(8,2)));
}
string iso_date(sys_days d){
    const year_month_day ymd(d);
    char result[16]{};
    std::snprintf(result,sizeof(result),"%04d-%02u-%02u",int(ymd.year()),unsigned(ymd.month()),unsigned(ymd.day()));
    return result;
}
string normalize(string stamp){
    if(stamp.size()==16)stamp+=":00";
    if(stamp.size()==19&&stamp[10]=='T')stamp[10]=' ';
    if(stamp.size()!=19||!valid_date(stamp.substr(0,10))||stamp[10]!=' '||stamp[13]!=':'||stamp[16]!=':'||
       (stamp.substr(11,2)+stamp.substr(14,2)+stamp.substr(17,2)).find_first_not_of("0123456789")!=string::npos||
       stamp.substr(11,2)>"23"||stamp.substr(14,2)>"59"||stamp.substr(17,2)>"59")
        throw std::invalid_argument("无效的北京时间");
    return stamp;
}
bool exchange_day(sys_days d){
    if(weekday(d).iso_encoding()>5)return false;
    const year_month_day ymd(d);
    const int key=int(ymd.year())*10000+int(unsigned(ymd.month()))*100+int(unsigned(ymd.day()));
    for(const auto& [from,to]:holidays)if(key>=from&&key<=to)return false;
    return true;
}
}

TradingCalendar::TradingCalendar(const fs::path& home){
    for(sys_days d=year{2025}/1/1;d<sys_days(year{2028}/1/1);d+=days{1})
        days_.emplace(iso_date(d),exchange_day(d));
    const auto path=home/"trading-calendar.json";
    try{
        if(!fs::exists(path))return;
        auto check=[](bool ok){if(!ok)throw std::invalid_argument("无效的交易日历");};
        check(!fs::is_symlink(path)&&fs::is_regular_file(path)&&fs::file_size(path)<=256*1024);
        const auto data=json::parse(read_file(path));
        const string first=data.at("start"),last=data.at("end"),source=data.at("source");
        const auto& open=data.at("dates");
        check(valid_date(first)&&valid_date(last)&&first<=last&&first>="1990-01-01"&&last<="2100-12-31"&&
              date(last)-date(first)<=days{3660}&&open.is_array()&&!open.empty()&&open.size()<=3661);
        check(source.size()<=512&&source.find_first_not_of(" \t\r\n")!=string::npos&&
              source.find_first_of("\r\n\0",0,3)==string::npos);
        // The operator supplies every open day in the stated interval.
        // Validate the entire interval before applying any overrides.
        std::map<string,bool> override_days;
        const auto end=date(last);
        for(auto d=date(first);d<=end;d+=days{1})override_days.emplace(iso_date(d),false);
        string previous;
        for(const auto& entry:open){
            const string day=entry;
            check(day>previous&&override_days.contains(day)&&weekday(date(day)).iso_encoding()<=5);
            override_days.at(day)=true;
            previous=day;
        }
        for(const auto& [day,trading]:override_days)days_[day]=trading;
        local_start_=first;
        local_end_=last;
        local_source_=source;
    }catch(const std::exception&){
        warning_="本地交易日历读取或校验失败，仅使用内置已核实区间";
    }
}

json TradingCalendar::sessions(const string& first,const string& last) const{
    auto dates=json::array();
    if(!valid_date(first)||!valid_date(last)||first>last)return dates;
    for(auto it=days_.lower_bound(first);it!=days_.end()&&it->first<=last;++it)
        if(it->second)dates.push_back(it->first);
    return dates;
}

json TradingCalendar::plan(const string& stamp,const string& last_market_date) const{
    const auto now=normalize(stamp);
    const auto today=now.substr(0,10);
    json out={{"known",false},{"expected_date",""},{"next_run_at",""},{"source",""},
              {"due",json::array()},{"gaps",json::array()},{"gaps_complete",false}};
    if(!warning_.empty())out["warning"]=warning_;
    // From 15:00 the current session is eligible for manual checks. The
    // automatic close check only becomes due at 18:30, even after downtime.
    auto cursor=date(today);
    if(now.substr(11)<"15:00:00")cursor-=days{1};
    while(true){
        auto it=days_.find(iso_date(cursor));
        if(it==days_.end())return out; // never jump across unverified dates
        if(it->second)break;
        cursor-=days{1};
    }
    const auto expected=iso_date(cursor);
    out["known"]=true;
    out["expected_date"]=expected;
    if(expected>=local_start_&&expected<=local_end_)out["source"]=local_source_;
    else out["source"]=notices[int(year_month_day(cursor).year())-2025];
    auto phase=[&](const char* kind,const string& when){
        if(when<=now)out.at("due").push_back({{"target_date",expected},{"phase",kind},{"scheduled_at",when}});
        else if(out.at("next_run_at")=="")out["next_run_at"]=when;
    };
    phase("close",expected+" 18:30:00");
    // This is the following natural day, including Saturdays and holidays.
    phase("late",iso_date(cursor+days{1})+" 02:00:00");
    if(out.at("next_run_at")==""){
        for(auto d=cursor+days{1};;d+=days{1}){
            const auto it=days_.find(iso_date(d));
            if(it==days_.end())break;
            if(it->second){
                out["next_run_at"]=it->first+" 18:30:00";
                break;
            }
        }
    }
    if(valid_date(last_market_date)&&last_market_date<=expected){
        const auto first=date(last_market_date)+days{1};
        auto it=days_.upper_bound(last_market_date);
        auto count=0;
        for(;it!=days_.end()&&it->first<expected;++it){
            ++count;
            if(it->second)out.at("gaps").push_back(it->first);
        }
        out["gaps_complete"]=last_market_date==expected||days{count}==cursor-first;
    }
    return out;
}
}
