#include "market.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <set>
namespace cs {
using Money=std::int64_t;
using Amount=std::optional<Money>;
using Num=std::optional<long double>;
static std::string str(const json& j,const char *k) {
    auto i=j.find(k); return i!=j.end()&&i->is_string()?i->get<std::string>():"";
}
static Num num(const json& j,const char *k) {
    auto i=j.find(k);
    if(i==j.end()||!i->is_number()) return {};
    auto n=i->get<long double>();
    if(!std::isfinite(n)||std::abs(n)>1e16L) throw std::invalid_argument("数值越界");
    return n;
}
static Money fen(long double n) {
    if(!std::isfinite(n)||std::abs(n)>1e16L) throw std::invalid_argument("金额越界");
    return std::llround(n*100);
}
static Amount money(const json& j,const char *key){
    auto x=num(j,key); if(!x)return {}; return fen(*x);
}
bool valid_date(const std::string &d){
    using namespace std::chrono;
    if(d.size()!=10||d[4]!='-'||d[7]!='-')return false;
    for(size_t i=0;i<10;i++)if(i!=4&&i!=7&&(d[i]<'0'||d[i]>'9'))return false;
    return year_month_day{year{std::stoi(d.substr(0,4))},month{(unsigned)std::stoi(d.substr(5,2))},day{(unsigned)std::stoi(d.substr(8,2))}}.ok();
}
// Keep the original spelling in evidence and stored release hashes. Only
// compare local timestamps after normalizing the separator and precision.
std::string publication_key(std::string pub){
    if(pub.size()>=16)pub[10]=' ';
    if(pub.size()==16)pub+=":00";
    return pub;
}
bool priced_quote(const json& q){
    const auto status=str(q,"status");
    return status!="suspended"&&status!="untraded"&&q.at("close").is_number()&&q.at("close")>0;
}
bool visible(const std::string &pub,const std::string &day){
    if(pub.size()<10)return false;
    int cmp=pub.compare(0,10,day);
    if(cmp!=0)return cmp<0;
    // 无确切时刻的公告在下一交易日才采用。
    return pub.size()>=16 && (pub.substr(11,5)<"15:00"||
        (pub.substr(11,5)=="15:00"&&(pub.size()==16||pub.substr(17,2)=="00")));
}
static std::string prior(std::string d){
    if(d.substr(4)=="-02-29")d.replace(8,2,"28");
    return std::to_string(std::stoi(d.substr(0,4))-1)+d.substr(4);
}
static void cite(json& refs,const json& record,std::string label) {
    auto pub=str(record,"pub"),source=str(record,"source");
    if(!pub.empty())label+=" · 公开 "+pub;
    refs.push_back(label);
    if(!source.empty())refs.push_back(source);
    if(!str(record,"pub_evidence").empty())refs.push_back(str(record,"pub_evidence"));
}
std::map<std::string,const json*> income_versions(const json& company,const std::string& day,bool include_filings){
    std::map<std::string,const json*> periods;
    for(const auto table:{"earnings","filings"}){
        if(!company.contains(table))continue;
        for(const auto& f:company.at(table)){
            bool reviewed=f.value("verified",false)||f.value("cancelled",false);
            if(!include_filings&&std::string_view(table)=="filings"&&!reviewed)continue;
            if(f.at("period")>day||!visible(f.at("pub"),day))continue;
            auto& current=periods[f.at("period").get_ref<const std::string&>()];
            auto stamp=publication_key(f.at("pub"));
            if(!current||stamp>publication_key(current->at("pub"))||
               (reviewed&&stamp==publication_key(current->at("pub"))))current=&f;
        }
    }
    std::erase_if(periods,[](const auto& row){return row.second->value("cancelled",false);});
    return periods;
}
const json* effective_shares(const json& c,const std::string& day){
    std::map<std::string,const json*> changes;
    for(const auto& s:c.at("shares")){
        if(s.at("date")>day||!visible(s.at("pub"),day))continue;
        auto& row=changes[s.at("date").get_ref<const std::string&>()];
        if(!row||publication_key(row->at("pub"))<publication_key(s.at("pub")))row=&s;
    }
    for(auto it=changes.rbegin();it!=changes.rend();++it)
        if(!it->second->value("cancelled",false))return it->second;
    return nullptr;
}
const json* dividend_review(const json& c,const std::string& day,const std::string& start){
    if(!c.contains("dividend_reviews"))return nullptr;
    const json* review=nullptr;
    for(const auto& entry:c.at("dividend_reviews")){
        if(entry.at("since")>start||entry.at("until")<day||!visible(entry.at("pub"),day))continue;
        if(!review||publication_key(entry.at("pub"))>publication_key(review->at("pub")))review=&entry;
    }
    if(!review||review->value("cancelled",false)||!review->value("verified",false))return nullptr;
    const auto& ids=review->at("ids");
    auto expected=ids.get<std::set<std::string>>();
    if(expected.size()!=ids.size()||review->at("zero")!=expected.empty())return nullptr;
    std::map<std::string,const json*> events;
    for(const auto& d:c.at("dividends")){
        if(!visible(d.at("pub"),day))continue;
        auto& last=events[d.at("id").get_ref<const std::string&>()];
        if(!last||publication_key(last->at("pub"))<publication_key(d.at("pub")))last=&d;
    }
    // A later change to the amount invalidates the earlier sign-off even
    // when the event identifier, number of payments and dates still match.
    for(const auto& [id,p]:events){
        if(p->at("ex")<review->at("since")||p->at("ex")>review->at("until")||p->value("cancelled",false))continue;
        auto event_time=publication_key(p->at("pub")),checked=publication_key(review->at("pub"));
        const bool known=checked.size()==10?event_time.substr(0,10)<=checked:
            event_time<=checked&&(event_time.size()>10||event_time<checked.substr(0,10));
        if(!expected.erase(id)||!p->value("verified",false)||!known)return nullptr;
    }
    return expected.empty()?review:nullptr;
}
json valuation(const json& c,const std::string &day,bool annual,bool whole){
    const auto& quotes=c.at("quotes");
    auto qi=std::lower_bound(quotes.begin(),quotes.end(),day,[](const json& q,const std::string& d){
        return q.at("date").get_ref<const std::string&>()<d;
    });
    const json *q=qi!=quotes.end()&&qi->at("date")==day?&*qi:nullptr,*cap=effective_shares(c,day);
    std::map<std::string,const json*> reports;
    for(const auto& r:c.at("filings")){
        std::string p=str(r,"period"),pub=str(r,"pub");
        if(p>day||!visible(pub,day))continue;
        auto& record=reports[p];
        if(!record||publication_key(record->at("pub"))<publication_key(pub))record=&r;
    }
    std::erase_if(reports,[](const auto& entry){return entry.second->value("cancelled",false);});
    const json *fy=nullptr;
    for(auto it=reports.rbegin();it!=reports.rend();++it)
        if(it->first.substr(4)=="-12-31"){fy=it->second;break;}
    const json *f=annual?fy:(reports.empty()?nullptr:reports.rbegin()->second);
    auto period=f?str(*f,"period"):"";
    json row={{"code",c.at("code")},{"name",c.at("name")},{"industry",str(c,"industry")},{"date",day},{"period",period}};
    const auto status=q?str(*q,"status"):"";
    auto price=q&&priced_quote(*q)?num(*q,"close"):Num{};
    row["close"]=price&&*price>0?json(*price):json(nullptr);
    row["quote_status"]=row["close"].is_number()?"priced":status=="suspended"?"suspended":
                        status=="untraded"?"untraded":"missing";
    const auto no_price=status=="suspended"?"停牌无当日价格":status=="untraded"?"无成交无当日价格":"缺少当日收盘价";
    Amount market,divMarket,profit,equity,cash;
    json common=json::array(),ps=json::array(),bs=json::array(),ds=json::array();
    std::string capErr,divErr;
    bool h=cap&&num(*cap,"h").value_or(0)>0;
    if(!price||*price<=0)capErr=no_price;
    else if(!cap||num(*cap,"total").value_or(0)<=0)capErr="缺少有效股本";
    else {
        auto total=*num(*cap,"total");
        auto a=num(*cap,"a");
        if(!a&&!c.value("has_h",false)&&!h)a=total;
        cite(common,*q,day+" A 股收盘价 "+q->at("close").dump()+" 元");
        if(str(*q,"source").empty()&&!str(c,"quote_source").empty())common.push_back(str(c,"quote_source"));
        cite(common,*cap,str(*cap,"date")+" 生效，总股本 "+cap->at("total").dump()+" 股");
        if(!whole){
            market=fen(total*(*price));
            if(a&&*a>0)divMarket=fen(*a*(*price));
        }else if(c.value("has_h",false)&&!num(*cap,"h"))capErr="缺少 H 股股本";
        else if(!a||*a<=0||*a+num(*cap,"h").value_or(0)!=total)capErr="各股类股数与总股本不符";
        else if(!h)market=divMarket=fen(total*(*price));
        else {
            auto hp=num(*q,"h_price"),fx=num(*q,"fx");
            auto t=str(*q,"h_time");
            bool sync=t.substr(0,10)==day&&t.size()>=16&&visible(t,day)&&
                (t.substr(11,5)=="15:00"||q->value("h_session_closed",false));
            if(!sync||!hp||*hp<=0)capErr="缺少沪市收盘时点 H 股报价";
            else if(!fx||*fx<=0||(!str(*q,"fx_time").empty()&&!visible(str(*q,"fx_time"),day)))
                capErr="缺少可核实的汇率";
            else {
                market=divMarket=fen(*a*(*price))+fen(*num(*cap,"h")*(*hp)*(*fx));
                common.push_back(t+" H 股 "+q->at("h_price").dump()+" 港元，汇率 "+q->at("fx").dump());
            }
        }
    }
    if(f){
        equity=money(*f,"equity");profit=money(*f,"profit");
        cite(bs,*f,period+" 归母普通股净资产");
        cite(ps,*f,period+" 年初至今归母净利润");
        if(!annual&&period.substr(4)!="-12-31"){
            auto prev=prior(period),last=prev.substr(0,4)+"-12-31";
            if(profit&&reports.count(prev)&&reports.count(last)&&
               money(*reports[prev],"profit")&&money(*reports[last],"profit")){
                *profit+=*money(*reports[last],"profit")-*money(*reports[prev],"profit");
                cite(ps,*reports[last],last+" 加上年全年归母净利润");
                cite(ps,*reports[prev],prev+" 减上年同期归母净利润");
            }else profit.reset();
        }
    }

    const std::string start=annual&&fy?str(*fy,"period").substr(0,4)+"-01-01":prior(day);
    auto covered=[&](const char* since,const char* until){
        const auto begin=str(c,since);
        return !begin.empty()&&begin<=start&&str(c,until)>=day;
    };
    const auto* review=dividend_review(c,day,start);
    if(annual&&!fy)divErr="缺少年报";
    else if(!review){
        if(!covered("dividend_since","dividend_until"))divErr="分红记录覆盖不足";
        if(c.contains("dividend_reviews"))for(const auto& r:c.at("dividend_reviews"))
            if(r.at("since")<=start&&r.at("until")>=day&&visible(r.at("pub"),day))
                divErr="分红记录已变更，需重新核对";
    }

    // Per-share distributions are observed independently of verified aggregate
    // cash payments. The denominator is always the unadjusted A-share close.
    std::string dpsErr;
    if(!price||*price<=0)dpsErr=no_price;
    else if(annual&&!fy)dpsErr="缺少年报";
    else if(!review&&!covered("dps_since","dps_until"))dpsErr="每股派息记录覆盖不足";
    std::map<std::string,const json*> events;
    if(divErr.empty()||dpsErr.empty()){
        for(const auto& entry:c.at("dividends")){
            auto pub=str(entry,"pub");
            if(!visible(pub,day))continue;
            auto& d=events[str(entry,"id")];
            if(!d||publication_key(d->at("pub"))<publication_key(pub))d=&entry;
        }
        // Select the latest visible version *before* applying the window, so
        // cancellation or a changed ex-date cannot revive an obsolete version.
        const int year=annual?std::stoi(start.substr(0,4)):0;
        for(auto it=events.begin();it!=events.end();){
            const auto& d=*it->second;
            const auto ex=str(d,"ex");
            if(ex.empty()||ex>day||d.value("cancelled",false)||(annual?d.value("year",0)!=year:ex<=start))
                it=events.erase(it);
            else ++it;
        }
    }
    if(divErr.empty()){
        Money sum=0;
        for(const auto& [id,ptr]:events){
            const auto& d=*ptr;
            auto pay=money(d,"cash_a");
            if(!pay&&num(d,"per_ten")&&num(d,"base_a"))
                pay=fen(*num(d,"per_ten")*(*num(d,"base_a"))/10);
            if(!pay&&num(d,"dps_a")&&num(d,"base_a"))
                pay=fen(*num(d,"dps_a")*(*num(d,"base_a")));
            auto extra=whole&&h?money(d,"cash_h_cny"):Amount(0);
            if(!pay||!extra||*pay<0||*extra<0){divErr="分红金额缺失";break;}
            if(*pay>INT64_MAX-sum||*extra>INT64_MAX-sum-*pay)throw std::invalid_argument("分红金额越界");
            sum+=*pay+*extra;
            cite(ds,d,str(d,"ex")+" 除息 · "+id);
            if(!str(d,"base_source").empty())ds.push_back(str(d,"base_source"));
        }
        if(divErr.empty()){
            cash=sum;
            if(review)cite(ds,*review,"已核对分红区间 "+str(*review,"since")+" 至 "+str(*review,"until"));
            else ds.push_back("已核对分红区间 "+str(c,"dividend_since")+" 至 "+str(c,"dividend_until"));
        }
    }
    long double per_share=0;
    if(dpsErr.empty()){
        if(events.empty())dpsErr="未查到实施派息，未确认为零";
        for(const auto& entry:events){
            const auto& d=*entry.second;
            auto ten=num(d,"per_ten");
            auto amount=ten?Num{*ten/10}:num(d,"dps_a");
            if(!amount||*amount<=0){
                dpsErr="缺少有效的税前每股派息金额";
                break;
            }
            per_share+=*amount;
        }
    }
    row["dps_reason"]=dpsErr;
    row["dps_total"]=dpsErr.empty()?json(per_share):json(nullptr);
    row["dps_yield"]=dpsErr.empty()?json(100*per_share/price.value()):json(nullptr);
    row["status"]["dps_yield"]=dpsErr.empty()?"valid":"missing";
    auto emit=[&](std::string key,Amount n,Amount d,std::string formula,std::string why,json refs){
        std::string status="valid";
        if(!capErr.empty())why=capErr;
        if(!why.empty()||!n||!d){status="missing";if(why.empty())why="数据缺失";}
        else if(*d<=0){
            if(key=="pe"){why=*d<0?"亏损":"利润为零";status=*d<0?"loss":"zero_profit";}
            else if(key=="pb"){why="净资产非正";status="nonpositive_equity";}
            else{why="无有效市值";status="missing";}
        }
        row[key]=status=="valid"?json(double(*n)/double(*d)*(key=="yield"?100:1)):json(nullptr);
        row["reason"][key]=why;
        row["status"][key]=status;
        for(auto& r:common)refs.push_back(r);
        std::string id=str(c,"code")+"_"+day+"_"+(annual?"annual":"rolling")+"_"+(whole?"whole":"a")+"_"+key;
        row["metric_ids"][key]=id;
        row["evidence"][key]={{"formula",formula},{"numerator",n?json(*n/100.0):json(nullptr)},
             {"denominator",d?json(*d/100.0):json(nullptr)},{"sources",refs},{"reason",why},
             {"unit",key=="yield"?"%":"倍"},{"formula_version","v0.1"},{"id",id},{"value",row[key]}};
    };
    emit("pe",market,profit,annual?"市值 ÷ 年报归母净利润":"市值 ÷ 最近四季归母净利润",
         !profit?(annual?"缺少归母净利润":"连续四季利润不足"):"",ps);
    emit("pb",market,equity,"市值 ÷ 归母普通股净资产",!equity?"缺少归母普通股净资产":"",bs);
    emit("yield",cash,divMarket,whole?"各股类已实施税前分红 ÷ 公司市值 × 100%":"A 股已实施税前分红 ÷ A 股市值 × 100%",
        divErr.empty()&&!divMarket?"缺少 A 股股数":divErr,ds);
    return row;
}
}
