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
    std::map<std::string,std::string> originals;
    for(auto& f:manifest.at("files")){
        auto name=f.at("path").get<std::string>();
        fs::path rel(name);
        require(!name.empty()&&!rel.has_root_path()&&name.find("..")==std::string::npos&&names.insert(name).second,"非法或重复文件名");
        auto bytes=read_file(dir/rel);
        require(sha256(bytes)==s(f,"sha256"),"文件校验失败，保留已有发布版本");
        if(name.starts_with("evidence-"))originals[name]=s(f,"sha256");
        if(name=="batch.json")batch=std::move(bytes);
    }
    require(!batch.empty(),"缺少 batch.json");
    auto data=json::parse(batch);
    if(data.contains("evidence_files")){
        require(data.at("evidence_files").is_object(),"原件索引无效");
        for(const auto& [path,hash]:data.at("evidence_files").items())
            require(hash.is_string()&&path=="evidence-"+hash.get<std::string>()+".bin"&&
                    originals.count(path)&&hash.get_ref<const std::string&>()==originals.at(path),"分红或财报原件未列入校验清单");
    }
    for(const auto& company:data.at("securities")){
        for(auto key:{"shares","filings","dividends","dividend_reviews"}){
            if(!company.contains(key))continue;
            for(const auto& r:company.at(key)){
                if(!r.value("verified",false)&&std::string_view(key)!="dividend_reviews")continue;
                auto path=s(r,"raw_path");
                require(r.value("verified",false)&&!s(r,"locator").empty()&&s(r,"source").starts_with("https://")&&
                        data.contains("evidence_files")&&data.at("evidence_files").contains(path)&&
                        originals.count(path)&&originals.at(path)==s(r,"raw_sha256"),"人工核验记录缺少可追溯原件");
            }
        }
    }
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
bool published(const std::string& t){
    if(!valid_date(t.substr(0,10)))return false;
    if(t.size()==10)return true;
    static const std::regex re(R"([0-9-]{10}[ T]([01][0-9]|2[0-3]):[0-5][0-9](:[0-5][0-9])?)");
    return std::regex_match(t,re);
}
static bool in_listing(const json& c,const std::string& date){
    const auto end=s(c,"delisted");
    return c.at("listed")<=date&&(end.empty()||end>date);
}
static bool active(const json& c,const std::string& date){
    // First absence excludes the security from today's universe. It is
    // not a verified delisting date or evidence of membership before it.
    const auto absent=s(c,"absence_observed");
    return in_listing(c,date)&&(absent.empty()||date<absent);
}
static const json* roster_for(const json& data,const std::string& day){
    const auto it=data.find("rosters");
    if(it==data.end())return nullptr;
    const auto snapshot=it->find(day);
    return snapshot==it->end()?nullptr:&snapshot.value();
}
static bool matches(const json& c,const json& roster){
    const auto& members=roster.at("members");
    auto it=members.find(c.at("code").get_ref<const std::string&>());
    return it!=members.end()&&*it==c.at("listed");
}
bool Market::member(const json& c,const std::string& day)const{
    const auto* roster=roster_for(data,day);
    return active(c,day)&&(!roster||matches(c,*roster));
}
json Market::member_dates(const std::string& code)const{
    // Research accepts sessions inside the listing even when the price is
    // unavailable. Apply the same membership test as a dated request.
    auto available=json::array();
    for(const auto& c:data.at("securities"))if(c.at("code")==code){
        for(const auto& day:dates)if(member(c,day))available.push_back(day);
        break;
    }
    return available;
}
// An exchange listing date alone is not evidence that we covered that
// security in a past screen. Include gaps (e.g. suspensions) inside coverage.
static bool covered(const json& c,const std::string& day,const std::string& latest,const json* roster){
    if(!active(c,day))return false;
    if(roster)return matches(c,*roster);
    if(day==latest)return true;
    if(c.contains("coverage_from")&&c.at("coverage_from")<=day)return true;
    const auto& quotes=c.at("quotes");
    return !quotes.empty()&&quotes.front().at("date")<=day;
}
bool Market::in_screen(const json& c,const std::string& day)const{
    return covered(c,day,dates.back(),roster_for(data,day));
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
    if(data.contains("calendar")){
        const auto& calendar=data.at("calendar");
        require(!s(calendar,"source").empty()&&calendar.contains("dates")&&calendar.at("dates").is_array(),
                "交易日历缺少日期或来源");
        std::string prev;
        for(const auto& item:calendar.at("dates")){
            require(item.is_string(),"交易日历格式无效");
            const auto& day=item.get_ref<const std::string&>();
            require(valid_date(day)&&day<=latest&&day>prev,"交易日历日期无效、倒序或重复");
            all.insert(day);prev=day;
        }
    }
    if(data.contains("rosters")){
        require(data.at("rosters").is_object(),"在市名单快照格式无效");
        for(const auto& [day,roster]:data.at("rosters").items()){
            require(valid_date(day)&&day<=latest&&!s(roster,"source").empty()&&roster.contains("members")&&
                    roster.at("members").is_object()&&!roster.at("members").empty(),"在市名单缺少日期、证券或来源");
            for(const auto& [code,listed]:roster.at("members").items())
                require(code.size()==6&&(main_board(code)||code.starts_with("688"))&&
                        code.find_first_not_of("0123456789")==std::string::npos&&listed.is_string()&&
                        valid_date(listed.get_ref<const std::string&>())&&listed<=day,"在市名单证券身份无效");
            all.insert(day);
        }
    }
    const auto* current_roster=roster_for(data,latest);
    std::size_t main=0,star=0,priced=0;
    for(auto &c:univ){
        std::string code=s(c,"code");
        require(code.size()==6&&(main_board(code)||code.starts_with("688"))&&
                code.find_first_not_of("0123456789")==std::string::npos&&seen.insert(code).second,"沪市 A 股代码无效或重复");
        require(!s(c,"name").empty()&&valid_date(s(c,"listed")),"证券缺少名称或上市日期");
        if(c.contains("delisted")&&!c.at("delisted").is_null())
            require(valid_date(s(c,"delisted"))&&c.at("delisted")>c.at("listed"),"退市日期无效");
        if(c.contains("absence_observed")&&!c.at("absence_observed").is_null())
            require(valid_date(s(c,"absence_observed"))&&c.at("absence_observed")>c.at("listed")&&
                    c.at("absence_observed")<=latest,"首次观察缺席日期无效");
        if(c.contains("coverage_from"))
            require(valid_date(s(c,"coverage_from"))&&c.at("coverage_from")<=latest,"证券覆盖起点无效");
        if(full)require(c.at("listed")<=latest,"全市场清单含尚未上市证券");
        const bool current=active(c,latest);
        if(current){
            if(full&&current_roster)require(matches(c,*current_roster),"最新名录与证券代码或上市日期不符");
            if(main_board(code))++main;else ++star;
        }
        for(auto key:{"quotes","shares","dividends","filings"})require(c.at(key).is_array(),"记录列表格式错误");
        auto &quotes=c.at("quotes");
        const auto chronological=[](const json &a,const json &b){return a.at("date")<b.at("date");};
        if(!std::is_sorted(quotes.begin(),quotes.end(),chronological))
            std::sort(quotes.begin(),quotes.end(),chronological);
        std::string prev;
        for(auto& q:quotes) {
            auto d=s(q,"date");
            require(valid_date(d)&&d<=latest&&prev!=d&&(!full||active(c,d)),"行情重复或日期无效");
            require(q.at("close").is_null()||(q.at("close").is_number()&&q.at("close")>0),"收盘价错误");
            for(auto k:{"open","high","low","volume","amount"}){
                if(!q.contains(k)||q.at(k).is_null())continue;
                const bool quantity=std::string_view(k)=="volume"||std::string_view(k)=="amount";
                require(q.at(k).is_number()&&(quantity?q.at(k)>=0:q.at(k)>0),"行情价格、成交量或成交额无效");
                if(!quantity){
                    require(priced_quote(q),"无成交行情不能补入开高低价");
                    if(q.contains("high")&&q.at("high").is_number())
                        require(q.at("high")>=q.at(k)&&q.at("high")>=q.at("close"),"最高价低于成交价");
                    if(q.contains("low")&&q.at("low").is_number())
                        require(q.at("low")<=q.at(k)&&q.at("low")<=q.at("close"),"最低价高于成交价");
                }
            }
            if(current&&d==latest&&priced_quote(q))++priced;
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
                auto k=(type=="dividends"?s(r,"id"):date)+"|"+publication_key(s(r,"pub"));
                auto& old=revisions[k];
                require(!old||*old==r,"同一记录的相同版本存在冲突");
                old=&r;
            }
        }
        if(c.contains("dividend_reviews")){
            require(c.at("dividend_reviews").is_array(),"分红核验记录格式错误");
            std::set<std::string> reviews;
            for(const auto& r:c.at("dividend_reviews")){
                auto start=s(r,"since"),end=s(r,"until"),pub=s(r,"pub");
                require(published(pub)&&valid_date(start)&&valid_date(end)&&start<=end&&end<=latest&&
                        r.at("ids").is_array()&&r.at("zero").is_boolean()&&r.at("zero")==r.at("ids").empty()&&
                        (!r.at("ids").empty()||pub.substr(0,10)>=end)&&
                        reviews.insert(start+"|"+end+"|"+publication_key(pub)).second,"分红核验区间、零分红依据或版本无效");
                std::set<std::string> ids;
                for(const auto& id:r.at("ids"))
                    require(id.is_string()&&id!=""&&ids.insert(id.get<std::string>()).second,"分红核验编号无效或重复");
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
                require(versions.insert(date+"|"+publication_key(pub)).second,"年报版本重复");
            }
        }
        if(c.contains("earnings")){
            require(c.at("earnings").is_array(),"累计利润表格式错误");
            std::set<std::string> versions;
            for(const auto& f:c.at("earnings")){
                auto date=s(f,"period"),pub=s(f,"pub");
                require(valid_date(date)&&(date.ends_with("-03-31")||date.ends_with("-06-30")||
                    date.ends_with("-09-30")||date.ends_with("-12-31"))&&published(pub)&&pub>=date&&
                    versions.insert(date+"|"+publication_key(pub)).second,"累计利润表报告期、版本或公告日期错误");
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
                    versions.insert(period+"|"+publication_key(pub)).second&&n.at("restricted_cash").is_number()&&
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
        if(current_roster)require(current_roster->at("members").size()==main+star,"当前在市名单数量不符");
        require(priced>0,"全市场当日无有效收盘价");
        if(data.contains("roster_history")){
            const auto& history=data.at("roster_history");
            require(history.is_object(),"历次沪市 A 股清单格式错误");
            for(const auto& [day,count]:history.items()){
                const auto* roster=roster_for(data,day);
                require(valid_date(day)&&day<=latest&&count.is_number_integer()&&count>0&&
                        (day!=latest||count==main+star)&&(!roster||count==roster->at("members").size()),
                        "历史清单日期或总数异常");
            }
        }
    }
    dates.assign(all.begin(),all.end());
    auto canonical=data.dump();
    canonical.insert(0,mode);
    version=sha256(canonical).substr(0,24);
}
static json head(const Market& m,const std::string& day){
    require(std::binary_search(m.dates.begin(),m.dates.end(),day),"无该交易日记录");
    const auto* roster=roster_for(m.data,day);
    bool known=false;
    if(m.data.contains("calendar")){
        const auto& dates=m.data.at("calendar").at("dates");
        known=std::binary_search(dates.begin(),dates.end(),day);
    }
    return {{"dates",m.dates},{"date",day},{"cutoff_at",day+" 15:00:00"},{"release_id",m.version},
            {"calendar_known",known},{"calendar_source",known?s(m.data.at("calendar"),"source"):""},
            {"roster_source",roster?s(*roster,"source"):""},{"labels_historical",day==m.dates.back()},
            {"mode",m.mode},{"updated_at",m.updated},{"source",s(m.data,"source")}};
}
json Market::screens(const std::string& date,bool annual,bool whole,bool index)const{
    auto day=date.empty()?dates.back():date;
    json result=head(*this,day),rows=json::array();
    const bool full=s(data,"universe")=="sse_a";
    const auto* roster=roster_for(data,day);
    // V1.0 saved a complete current list in the batch but only counts for
    // preceding sessions. Counts cannot establish the historical identities.
    bool confirmed=full&&(roster||(!data.contains("rosters")&&day==dates.back()));
    json counts=json::object();
    for(auto key:{"pe","pb","yield","dps_yield"})
        counts[key]={{"valid",0},{"na",0},{"missing",0}};
    std::size_t unknown=0,tracked=0,priced=0;
    for(auto& c:data.at("securities")){
        if(!covered(c,day,dates.back(),roster))continue;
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
        for(auto key:{"pe","pb","yield","dps_yield"}){
            const auto& status=r.at("status").at(key);
            auto& n=counts[key][status=="valid"?"valid":status=="missing"?"missing":"na"];
            n=n.get<int>()+1;
        }
        r.erase("evidence");
        r["finance"]=financial_summary(c,day);
        rows.push_back(std::move(r));
    }
    if(roster&&tracked!=roster->at("members").size())confirmed=false;
    result["status_counts"]=std::move(counts);
    result["universe_kind"]=full?"sse_a":"sample";
    result["roster_date"]=roster?day:full?s(data,"roster_date"):"";
    result["roster_count"]=roster?json(roster->at("members").size()):full?data.at("roster_count"):json(tracked);
    result["coverage_complete"]=confirmed&&!unknown;
    result["quote_count"]=priced;
    result["rows"]=std::move(rows);
    auto caution=s(data,"warning");
    if(full&&!confirmed)caution+=" 该日缺少完整在市名单，仅列已覆盖证券，历史筛选可能存在幸存者偏差。";
    if(day!=dates.back())caution+=" 历史简称与行业未核实，当前标签仅供导航。";
    if(unknown)caution+=" 上证综指历史名单缺失，"+std::to_string(unknown)+" 家无法确认成分资格。";
    result["warning"]=caution; result["unknown_membership"]=unknown;
    return result;
}
json Market::history(const std::string& code,const std::string &date,bool whole)const{
    auto day=date.empty()?dates.back():date;
    json out=head(*this,day);
    for(auto& c:data.at("securities"))if(c.at("code")==code){
        require(member(c,day),"所选日期不在证券上市区间或当日名录内");
        out["code"]=code;out["name"]=c.at("name");out["industry"]=s(c,"industry");
        json hist=json::array(), companyDays=json::array();
        for(auto& d:dates){
            if(d!=day&&!covered(c,d,dates.back(),roster_for(data,d)))continue;
            companyDays.push_back(d);
            if(d>day)continue;
            auto v=valuation(c,d,false,whole);
            auto fy=valuation(c,d,true,whole);
            hist.push_back({{"date",d},{"close",v["close"]},{"quote_status",v["quote_status"]},{"pe",v["pe"]},{"pb",v["pb"]},{"yield",v["yield"]},
                {"dps_yield",v["dps_yield"]},{"dps_total",v["dps_total"]},
                {"annual",{{"pe",fy["pe"]},{"pb",fy["pb"]},{"yield",fy["yield"]},{"close",v["close"]},
                           {"dps_yield",fy["dps_yield"]},{"dps_total",fy["dps_total"]}}}});
        }
        out["dates"]=std::move(companyDays);
        out["percentiles"]=percentiles(hist,day);
        out["history"]=std::move(hist);
        out["financials"]=financial_history(c,day);
        // The detail view must show the same event revision as valuation.
        for(auto key:{"filings","dividends"}){
            const bool payout=std::string(key)=="dividends";
            const auto stamp=payout?"ex":"period";
            std::map<std::string,const json*> versions;
            for(const auto& item:c.at(key)){
                if(!visible(s(item,"pub"),day))continue;
                auto& current=versions[s(item,payout?"id":"period")];
                if(!current||publication_key(item.at("pub"))>publication_key(current->at("pub")))current=&item;
            }
            auto& list=out[key]=json::array();
            for(const auto& [_,item]:versions)
                if(item->at(stamp)<=day&&!item->value("cancelled",false))list.push_back(*item);
            std::stable_sort(list.begin(),list.end(),[stamp](const json& a,const json& b){return a.at(stamp)>b.at(stamp);});
        }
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
        require(member(c,m[2]),"所选日期不在证券上市区间或当日名录内");
        r["metric"]=valuation(c,m[2],m[3]=="annual",m[4]=="whole").at("evidence").at(m[5].str());
        return r;
    }
    throw std::invalid_argument("无此指标");
}
}
