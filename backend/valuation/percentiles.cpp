#include "market.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace cs {
namespace {
struct Series {
    std::vector<double> values;
    std::optional<double> current;
    std::string first,last;

    void add(const json& row,const char* key,const std::string& date,bool today,bool allow_zero=false){
        const auto it=row.find(key);
        if(it==row.end()||!it->is_number())return;
        const auto x=it->get<double>();
        if(!std::isfinite(x)||x<0||(!allow_zero&&x==0))return;
        values.push_back(x);
        if(first.empty()||date<first)first=date;
        if(last.empty()||date>last)last=date;
        if(today)current=x;
    }

    json stats(){
        json result={{"count",values.size()},{"first",first},{"last",last},{"current",nullptr},{"rank_pct",nullptr},
                     {"q25",nullptr},{"median",nullptr},{"q75",nullptr}};
        if(values.empty())return result;
        std::sort(values.begin(),values.end());
        auto quantile=[&](double p){
            const auto index=p*(values.size()-1);
            const auto lower=static_cast<std::size_t>(index);
            const auto upper=static_cast<std::size_t>(std::ceil(index));
            return values[lower]+(values[upper]-values[lower])*(index-lower);
        };
        result["q25"]=quantile(.25);
        result["median"]=quantile(.5);
        result["q75"]=quantile(.75);
        if(current)result["current"]=*current;
        if(current&&values.size()>1){
            // 相同估值取中秩，全部相同时为 50%。缺失当天的值时仍保留历史分布。
            const auto [first,last]=std::equal_range(values.begin(),values.end(),*current);
            result["rank_pct"]=100.0*((first-values.begin())+(last-first)/2.0)/values.size();
        }
        return result;
    }
};

struct Basis {
    Series pe,pb,yield;
    void add(const json& row,const std::string& date,bool today){
        pe.add(row,"pe",date,today);
        pb.add(row,"pb",date,today);
        yield.add(row,"yield",date,today,true);
    }
    json stats(const std::string& start,std::size_t days){
        return {{"start",start},{"days",days},{"pe",pe.stats()},{"pb",pb.stats()},{"yield",yield.stats()}};
    }
};

std::string cutoff(const std::string& day,int years){
    if(!years)return {};
    auto year=std::stoi(day.substr(0,4))-years;
    if(year<0)return {};
    auto from=std::to_string(year);
    from.insert(0,4-from.size(),'0');
    from+=day.substr(4);
    if(!valid_date(from))from.replace(8,2,"28"); // 闰日对应非闰年的 2 月 28 日
    return from;
}
}

json percentiles(const json& history,const std::string& day){
    if(!valid_date(day)||!history.is_array())throw std::invalid_argument("估值分位的日期或历史记录无效");
    json out;
    for(int years:{1,3,5,0}){
        const auto from=cutoff(day,years);
        const auto key=years?std::to_string(years):"all";
        std::string start;
        std::size_t days=0;
        Basis rolling,annual;
        for(const auto& row:history){
            const auto& d=row.at("date").get_ref<const std::string&>();
            if(d<=from||d>day)continue;
            if(start.empty()||d<start)start=d;
            ++days;
            rolling.add(row,d,d==day);
            if(row.contains("annual"))annual.add(row.at("annual"),d,d==day);
        }
        out["rolling"][key]=rolling.stats(start,days);
        out["annual"][key]=annual.stats(start,days);
    }
    return out;
}
}
