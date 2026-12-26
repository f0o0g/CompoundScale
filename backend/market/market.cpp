#include "market.hpp"
#include <set>
#include <regex>
#include <algorithm>

namespace cs {
static void require(bool ok,const char *why){if(!ok) throw std::invalid_argument(why);}
static std::string s(const json& rec,const char*key) {
    auto it=rec.find(key);
    return it!=rec.end()&&it->is_string()?it->get<std::string>():"";
}
json import_batch(const fs::path& dir) {
    auto manifest=json::parse(read_file(dir/"manifest.json"));
    require(manifest.value("complete",false)&&manifest.at("files").is_array(),"批次未完成");
    if(manifest.contains("units")){
        auto &u=manifest.at("units");
        require(u.at("amount")=="CNY"&&u.at("shares")=="shares"&&u.at("price")=="CNY/share","原始单位与计算单位不符");
    }
    std::string batch;
    std::set<std::string> names;
    for(auto& f:manifest.at("files")){
        auto name=f.at("path").get<std::string>();
        fs::path rel(name);
        require(!name.empty()&&!rel.has_root_path()&&name.find("..")==std::string::npos&&names.insert(name).second,"非法或重复文件名");
        auto bytes=read_file(dir/rel);
        require(sha256(bytes)==s(f,"sha256"),"文件校验失败，保留已有发布版本");
        if(name=="batch.json")batch=std::move(bytes);
    }
    require(!batch.empty(),"缺少 batch.json");
    auto data=json::parse(batch);
    if(s(data,"universe")=="sse_a")require(manifest.contains("codes"),"全市场批次缺少证券清单");
    if(manifest.contains("codes")){
        std::set<std::string> received;
        for(auto& stock:data.at("securities"))received.insert(stock.at("code").get<std::string>());
        const auto& codes=manifest.at("codes");
        require(codes.is_array()&&codes.size()==received.size()&&received==codes.get<std::set<std::string>>(),
                "批次股票名单不完整或重复");
    }
    return data;
}
static bool published(const std::string& t){
    if(!valid_date(t.substr(0,10)))return false;
    if(t.size()==10)return true;
    static const std::regex re(R"([0-9-]{10}[ T]([01][0-9]|2[0-3]):[0-5][0-9](:[0-5][0-9])?)");
    return std::regex_match(t,re);
}
static bool active(const json& c,const std::string& date){
    const auto end=s(c,"delisted");
    return c.at("listed")<=date&&(end.empty()||end>date);
}
// An exchange listing date alone is not evidence that we covered that
// security in a past screen. Include gaps (e.g. suspensions) inside coverage.
static bool covered(const json& c,const std::string& day,const std::string& latest){
    if(!active(c,day))return false;
    if(day==latest)return true;
    if(c.contains("coverage_from")&&c.at("coverage_from")<=day)return true;
    const auto& quotes=c.at("quotes");
    return !quotes.empty()&&quotes.front().at("date")<=day;
}
static bool main_board(const std::string& code){
    return code.starts_with("600")||code.starts_with("601")||code.starts_with("603")||code.starts_with("605");
}
Market::Market(json batch,std::string ts,std::string kind):
    data(std::move(batch)),updated(std::move(ts)),mode(std::move(kind)){
    const auto latest=s(data,"as_of");
    const bool full=s(data,"universe")=="sse_a";
    require(data.value("complete",false)&&valid_date(latest),"采集任务未完成或日期无效");
    auto &univ=data.at("securities");
    require(univ.is_array()&&!univ.empty(),"股票范围为空");
    std::set<std::string> all,seen;
    std::size_t main=0,star=0,priced=0;
    for(auto &c:univ){
        std::string code=s(c,"code");
        require(code.size()==6&&(main_board(code)||code.starts_with("688"))&&
                code.find_first_not_of("0123456789")==std::string::npos&&seen.insert(code).second,"沪市 A 股代码无效或重复");
        require(!s(c,"name").empty()&&valid_date(s(c,"listed")),"证券缺少名称或上市日期");
        if(c.contains("delisted")&&!c.at("delisted").is_null())
            require(valid_date(s(c,"delisted"))&&c.at("delisted")>c.at("listed"),"退市日期无效");
        if(c.contains("coverage_from"))
            require(valid_date(s(c,"coverage_from"))&&c.at("coverage_from")<=latest,"证券覆盖起点无效");
        if(full)require(c.at("listed")<=latest,"全市场清单含尚未上市证券");
        const bool current=active(c,latest);
        if(current){
            if(main_board(code))++main;else ++star;
        }
        for(auto key:{"quotes","shares","dividends","filings"})require(c.at(key).is_array(),"记录列表格式错误");
        auto &quotes=c.at("quotes");
        std::sort(quotes.begin(),quotes.end(),[](const json &a,const json &b){return a.at("date")<b.at("date");});
        std::string prev;
        for(auto& q:quotes) {
            auto d=s(q,"date");
            require(valid_date(d)&&d<=latest&&prev!=d&&(!full||active(c,d)),"行情重复或日期无效");
            require(q.at("close").is_null()||(q.at("close").is_number()&&q.at("close")>0),"收盘价错误");
            if(current&&d==latest&&q.at("close").is_number()&&s(q,"status")!="suspended")++priced;
            for(auto key:{"h_time","fx_time"})if(!s(q,key).empty())require(published(s(q,key)),"报价时点格式错误");
            all.insert(d);prev=d;
        }
        for(auto key:{"shares","dividends","filings"}){
            std::map<std::string,const json*> revisions;
            for(auto& r:c.at(key)){
                auto type=std::string(key);
                auto date=s(r,type=="shares"?"date":type=="filings"?"period":"ex");
                require(valid_date(date)&&published(s(r,"pub")),"缺少有效披露时间或业务日期");
                if(type=="dividends"){
                    require(!s(r,"id").empty()&&r.at("year").is_number_integer(),"分红事件缺少编号或财年");
                    if(r.contains("paid"))require(valid_date(s(r,"paid"))&&s(r,"paid")>=date,"派现发放日无效");
                }
                auto k=(type=="dividends"?s(r,"id"):date)+"|"+s(r,"pub");
                auto& old=revisions[k];
                require(!old||*old==r,"同一记录的相同版本存在冲突");
                old=&r;
            }
        }
        for(auto key:{"dividend_since","dividend_until","dps_since","dps_until"})
            if(!s(c,key).empty())require(valid_date(s(c,key)),"分红覆盖区间错误");
        if(c.contains("financials")){
            require(c.at("financials").is_array(),"年报列表格式错误");
            std::set<std::string> versions;
            for(auto &f:c.at("financials")){
                auto date=s(f,"period"),pub=s(f,"pub");
                require(valid_date(date)&&date.ends_with("-12-31")&&published(pub)&&pub>=date,"年报期间或披露日期错误");
                require(versions.insert(date+"|"+pub).second,"年报版本重复");
            }
        }
        if(c.contains("earnings")){
            require(c.at("earnings").is_array(),"累计利润表格式错误");
            std::set<std::string> versions;
            for(const auto& f:c.at("earnings")){
                auto date=s(f,"period"),pub=s(f,"pub");
                require(valid_date(date)&&(date.ends_with("-03-31")||date.ends_with("-06-30")||
                    date.ends_with("-09-30")||date.ends_with("-12-31"))&&published(pub)&&pub>=date&&
                    versions.insert(date+"|"+pub).second,"累计利润表报告期、版本或公告日期错误");
                for(auto k:{"revenue","net_profit","profit","eps"})
                    require(f.at(k).is_null()||f.at(k).is_number(),"累计利润表数字格式错误");
            }
        }
        if(c.contains("cash_notes")){
            require(c.at("cash_notes").is_array(),"受限资金记录格式错误");
            std::set<std::string> versions;
            for(const auto& n:c.at("cash_notes")){
                auto period=s(n,"period"),pub=s(n,"pub");
                require(valid_date(period)&&period.ends_with("-12-31")&&published(pub)&&pub>=period&&
                    versions.insert(period+"|"+pub).second&&n.at("restricted_cash").is_number()&&
                    n.at("restricted_cash")>=0&&s(n,"source").starts_with("https://"),"受限资金记录无效");
            }
        }
        if(c.contains("index_days")){
            require(c.at("index_days").is_object(),"指数快照无效");
            for(auto& [day,in]:c.at("index_days").items())
                require(valid_date(day)&&in.is_boolean(),"指数快照日期或成员状态无效");
        }
        if(c.contains("index_ranges")&&c["index_ranges"].is_array())
            for(auto &range:c["index_ranges"]) require(range.size()==2&&valid_date(range.at(0))&&
              (range.at(1).is_null()||valid_date(range.at(1))),"指数成分区间无效");
    }
    require(!all.empty()&&*all.rbegin()==latest,"没有可用行情或批次日期与最新行情不符");
    if(full){
        require(s(data,"roster_date")==latest&&data.contains("roster_count")&&data.at("roster_count").is_number_integer()&&
                data.at("roster_count")==main+star,"沪市 A 股清单日期或在市总数不符");
        require(main>=1500&&star>=500&&main+star>2000,"沪市主板或科创板在市清单不完整");
        require(priced>0,"全市场当日无有效收盘价");
        if(data.contains("roster_history")){
            const auto& history=data.at("roster_history");
            require(history.is_object(),"历次沪市 A 股清单格式错误");
            for(const auto& [day,count]:history.items())
                require(valid_date(day)&&day<=latest&&count.is_number_integer()&&count>2000&&
                        (day!=latest||count==main+star),"历史清单日期或总数异常");
        }
    }
    dates.assign(all.begin(),all.end());
    version=sha256(mode+data.dump()).substr(0,24);
}
static json head(const Market& m,const std::string& day){
    require(std::binary_search(m.dates.begin(),m.dates.end(),day),"无该交易日记录");
    return {{"dates",m.dates},{"date",day},{"cutoff_at",day+" 15:00:00"},{"release_id",m.version},
            {"mode",m.mode},{"updated_at",m.updated},{"source",s(m.data,"source")}};
}
json Market::screens(const std::string& date,bool annual,bool whole,bool index)const{
    auto day=date.empty()?dates.back():date;
    json result=head(*this,day),rows=json::array();
    const bool full=s(data,"universe")=="sse_a";
    std::size_t unknown=0,tracked=0,priced=0;
    for(auto& c:data.at("securities")){
        if(!covered(c,day,dates.back()))continue;
        ++tracked;
        if(index&&c.contains("index_days")&&c.at("index_days").contains(day)){
            if(!c.at("index_days").at(day).get<bool>())continue;
        }else if(index){
            if(!c.contains("index_ranges")||!c["index_ranges"].is_array()){++unknown;continue;}
            bool match=false;
            for(auto &range:c["index_ranges"])if(range.at(0)<=day&&(range.at(1).is_null()||range.at(1)>day))match=true;
            if(!match)continue;
        }
        auto r=valuation(c,day,annual,whole);
        if(r.at("close").is_number())++priced;
        r.erase("evidence");
        r["finance"]=financial_summary(c,day);
        rows.push_back(std::move(r));
    }
    // Count the dated A-share roster before intersecting index members.
    bool confirmed=full&&day==dates.back();
    if(full&&!confirmed&&data.contains("roster_history")){
        const auto& history=data.at("roster_history");
        confirmed=history.contains(day)&&history.at(day)==tracked;
    }
    result["universe_kind"]=full?"sse_a":"sample";
    result["roster_date"]=full?s(data,"roster_date"):"";
    result["roster_count"]=full?data.at("roster_count"):json(tracked);
    result["coverage_complete"]=confirmed&&!unknown;
    result["quote_count"]=priced;
    result["rows"]=std::move(rows);
    auto caution=s(data,"warning");
    if(full&&!confirmed)caution+=" 该日缺少完整在市名单，仅列已覆盖证券，历史筛选可能存在幸存者偏差。";
    if(unknown)caution+=" 上证综指历史名单缺失，"+std::to_string(unknown)+" 家无法确认成分资格。";
    result["warning"]=caution; result["unknown_membership"]=unknown;
    return result;
}
json Market::history(const std::string& code,const std::string &date,bool whole)const{
    auto day=date.empty()?dates.back():date;
    json out=head(*this,day);
    for(auto& c:data.at("securities"))if(c.at("code")==code){
        require(active(c,day),"所选日期不在证券上市区间内");
        out["code"]=code;out["name"]=c.at("name");out["industry"]=s(c,"industry");
        json hist=json::array(), companyDays=json::array();
        for(auto& d:dates){
            if(d!=day&&!covered(c,d,dates.back()))continue;
            companyDays.push_back(d);
            if(d>day)continue;
            auto v=valuation(c,d,false,whole);
            auto fy=valuation(c,d,true,whole);
            hist.push_back({{"date",d},{"close",v["close"]},{"pe",v["pe"]},{"pb",v["pb"]},{"yield",v["yield"]},
                {"dps_yield",v["dps_yield"]},{"dps_total",v["dps_total"]},
                {"annual",{{"pe",fy["pe"]},{"pb",fy["pb"]},{"yield",fy["yield"]},{"close",v["close"]},
                           {"dps_yield",fy["dps_yield"]},{"dps_total",fy["dps_total"]}}}});
        }
        out["dates"]=std::move(companyDays);
        out["percentiles"]=percentiles(hist,day);
        out["history"]=std::move(hist);
        out["financials"]=financial_history(c,day);
        auto& filings=out["filings"]=json::array();
        for(const auto& item:c.at("filings"))
            if(visible(s(item,"pub"),day)&&s(item,"period")<=day)filings.push_back(item);
        auto& dividends=out["dividends"]=json::array();
        for(const auto& item:c.at("dividends"))if(visible(s(item,"pub"),day)&&s(item,"ex")<=day)dividends.push_back(item);
        std::sort(filings.begin(),filings.end(),[](const json& a,const json& b){return a.at("period")>b.at("period");});
        std::sort(dividends.begin(),dividends.end(),[](const json& a,const json& b){return a.at("ex")>b.at("ex");});
        for(std::string basis:{"rolling","annual"}){
            auto v=valuation(c,day,basis=="annual",whole);
            out["evidence"][basis]=std::move(v["evidence"]);v.erase("evidence");out[basis]=std::move(v);
        }
        return out;
    }
    throw std::invalid_argument("样本中没有该证券");
}
json Market::evidence(const std::string& id)const{
    static const std::regex re(R"(([0-9]{6})_([0-9-]{10})_(annual|rolling)_(a|whole)_(pe|pb|yield))");
    std::smatch m;
    require(std::regex_match(id,m,re),"结果编号无效");
    for(const auto& c:data.at("securities"))if(c.at("code")==m[1].str()){
        auto r=head(*this,m[2]);
        require(active(c,m[2]),"所选日期不在证券上市区间内");
        r["metric"]=valuation(c,m[2],m[3]=="annual",m[4]=="whole").at("evidence").at(m[5].str());
        return r;
    }
    throw std::invalid_argument("无此指标");
}
}
