#include "app/calendar.hpp"
#include <iostream>
#include <stdexcept>

namespace fs=std::filesystem;
using cs::json;
using cs::TradingCalendar;
using std::string;

static void check(bool ok,const char* reason){
    if(!ok)throw std::runtime_error(reason);
}

int main() try{
    const auto home=fs::temp_directory_path()/("cs-calendar-"+cs::random_token().substr(0,16));
    check(fs::create_directory(home),"isolated calendar home");
    struct Scratch {
        fs::path path;
        ~Scratch(){std::error_code ignored;fs::remove_all(path,ignored);}
    } cleanup{home};
    const TradingCalendar calendar(home);
    const auto plan=[&](const string& now,const string& last="2026-12-23"){
        return calendar.plan(now,last);
    };
    check(calendar.sessions("2025-01-01","2025-12-31").size()==243,"2025 sessions");
    check(calendar.sessions("2026-01-01","2026-12-31").size()==242,"2026 sessions");
    check(calendar.sessions("2027-01-01","2027-12-31").size()==243,"2027 sessions");
    check(calendar.sessions("2025-12-25","2026-12-25").size()==243,"V1.1 audit window");
    check(calendar.sessions("2024-12-27","2025-01-02")==json::array({"2025-01-02"}),"unknown years skipped");
    check(calendar.sessions("2025-10-01","2025-10-08").empty(),"2025 national holiday");
    check(calendar.sessions("2026-02-13","2026-02-24")==json::array({"2026-02-13","2026-02-24"}),
          "2026 spring festival and makeup weekend");
    check(calendar.sessions("2027-06-08","2027-06-10")==json::array({"2027-06-08","2027-06-10"}),
          "2027 one-day holiday");
    check(calendar.sessions("2027-02-05","2027-02-14").empty(),"2027 spring festival");
    const auto before=plan("2026-12-25 14:59:59");
    check(before.at("expected_date")=="2026-12-24"&&before.at("next_run_at")=="2026-12-25 18:30:00",
          "intraday manual target is the prior close");
    const auto atClose=plan("2026-12-25T15:00");
    check(atClose.at("known")&&atClose.at("expected_date")=="2026-12-25"&&atClose.at("due").empty(),
          "manual close available before scheduled run");
    check(plan("2026-12-25 18:29:59").at("due").empty(),"no early close run");
    const auto close=plan("2026-12-25 18:30:00");
    const json expectedClose={{"target_date","2026-12-25"},{"phase","close"},{"scheduled_at","2026-12-25 18:30:00"}};
    check(close.at("due")==json::array({expectedClose})&&close.at("next_run_at")=="2026-12-26 02:00:00",
          "Friday close and Saturday late run");
    check(close.at("gaps")==json::array({"2026-12-24"})&&close.at("gaps_complete"),"gaps exclude both endpoints");
    check(plan("2026-12-25 19:00:00")==close,"catch up at 19:00");
    check(plan("2026-12-26 01:59:59")==close,"not yet due");
    const auto saturday=plan("2026-12-26 02:00:00");
    check(saturday.at("due").size()==2&&saturday.at("due").at(1).at("phase")=="late"&&
          saturday.at("due").at(1).at("target_date")=="2026-12-25"&&
          saturday.at("next_run_at")=="2026-12-28 18:30:00","late check links to Friday");
    check(plan("2026-12-27 23:59")==saturday,"weekend reuses same due keys");
    const auto holiday=plan("2026-10-05 18:30","2026-09-23");
    check(holiday.at("expected_date")=="2026-09-30"&&holiday.at("next_run_at")=="2026-10-08 18:30:00"&&
          holiday.at("gaps")==json::array({"2026-09-24","2026-09-28","2026-09-29"}),
          "long holiday and multi-session interruption");
    const auto extended=plan("2027-01-04 19:00","2026-12-29");
    check(extended.at("gaps")==json::array({"2026-12-30","2026-12-31"})&&extended.at("due").size()==1,
          "only the latest session enqueued across years");
    const auto expiry=plan("2028-01-01 02:00","2027-12-31");
    check(expiry.at("due").size()==2&&expiry.at("next_run_at")=="","late run survives end of verified calendar");
    const auto unknown=plan("2028-01-04 19:00");
    check(!unknown.at("known")&&unknown.at("expected_date")==""&&unknown.at("due").empty(),"do not invent trading dates");
    check(!plan("2026-01-20 16:10","2024-12-02").at("gaps_complete"),"mark unverified gap range");
    bool badTime=false;
    try{plan("2026-12-25 25:00:00");}catch(const std::invalid_argument&){badTime=true;}
    check(badTime,"malformed clock rejected");

    const auto file=home/"trading-calendar.json";
    const json local={{"source","fixture exchange notice"},{"start","2028-01-01"},{"end","2028-01-07"},
                      {"dates",json::array({"2028-01-04","2028-01-06","2028-01-07"})}};
    cs::atomic_write(file,local.dump());
    const TradingCalendar custom(home);
    const auto result=custom.plan("2028-01-05 18:30","2027-12-30");
    check(result.at("known")&&result.at("expected_date")=="2028-01-04"&&result.at("source")==local.at("source")&&
          result.at("next_run_at")=="2028-01-06 18:30:00"&&result.at("gaps")==json::array({"2027-12-31"}),
          "bounded explicit extension and provenance");
    check(!custom.plan("2028-01-10 18:30","2028-01-07").at("known"),"never extrapolate local extension");
    for(auto invalid:{"2028-01-03","2028-01-06","2028-01-01","2028-01-35","2028-01-10"}){
        auto broken=local;
        broken.at("dates").at(2)=invalid;
        cs::atomic_write(file,broken.dump());
        const auto fallback=TradingCalendar(home).plan("2028-01-05 18:30","2027-12-30");
        check(!fallback.at("known")&&fallback.contains("warning"),"invalid override rejected atomically");
    }
    cs::atomic_write(file,"{");
    const auto fallback=TradingCalendar(home).plan("2026-12-25 18:30","2026-12-24");
    check(fallback.at("known")&&fallback.contains("warning"),"corrupt extension keeps built-ins");
    return 0;
}catch(const std::exception& e){
    std::cerr<<e.what()<<"\n";
    return 1;
}
