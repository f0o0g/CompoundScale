#include "portfolio/ledger.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>

namespace cs {
namespace {
using std::string;
using Int=std::int64_t;
// All money is in fen from entry through replay. The caps keep quantity
// products and basis-point threshold comparisons in signed 64-bit range.
constexpr Int max_shares=1'000'000'000;
constexpr Int max_fen=900'000'000'000'000;

void require(bool ok,const char* why){
    if(!ok)throw std::invalid_argument(why);
}
string field(const json& obj,const char* key,size_t limit=64){
    const auto it=obj.find(key);
    if(it==obj.end()||it->is_null())return {};
    require(it->is_string(),"流水文本格式错误");
    auto text=it->get<string>();
    require(text.size()<=limit&&text.find('\0')==string::npos,"请缩短备注或风险标签，并去掉无效字符");
    const auto first=text.find_first_not_of(" \t\n\r");
    if(first==string::npos)return {};
    return text.substr(first,text.find_last_not_of(" \t\n\r")-first+1);
}
Int hundredths(const json& obj,const char* key,double limit=max_fen/100.0){
    auto it=obj.find(key);
    require(it!=obj.end()&&it->is_number(),"请填写有效金额或百分比");
    const auto x=it->get<double>();
    require(std::isfinite(x)&&x>=0&&x<=limit,"金额或集中度上限超出范围");
    const Int n=std::llround(x*100.);
    require(n/100.==x,"金额和百分比最多保留两位小数");
    return n;
}
Int shares(const json& body){
    auto it=body.find("shares");
    require(it!=body.end()&&it->is_number_integer()&&std::abs(it->get<double>())<=max_shares,
            "股数须为整数，单股累计持仓不超过十亿股");
    return it->get<Int>();
}
Int checked(Int amount){
    require(amount>=-max_fen&&amount<=max_fen,"持仓或交易金额超出记账范围");
    return amount;
}
double yuan(Int n){return n/100.;}
const json* security(const Market& market,const string& code){
    for(const auto& c:market.data.at("securities"))if(c.at("code")==code)return &c;
    return nullptr;
}
std::optional<Int> close_price(const json* c,const string& day){
    if(!c||field(*c,"listed")>day)return {};
    const auto end=field(*c,"delisted");
    if(!end.empty()&&end<=day)return {};
    const auto& quotes=c->at("quotes");
    if(quotes.empty()||quotes.back().at("date")!=day)return {};
    const auto& q=quotes.back();
    if(!q.at("close").is_number()||field(q,"status")=="suspended")return {};
    const auto value=q.at("close").get<double>();
    if(!std::isfinite(value)||value<0.01||value>max_fen/100.)return {};
    return std::llround(value*100.);
}

json transaction(const Market& market,const json& body,const string& id,Int seq){
    const auto code=field(body,"code"),date=field(body,"date"),kind=field(body,"kind");
    const auto* c=security(market,code);
    require(c,"仅可为行情样本中的股票登记流水");
    require(valid_date(date)&&date<=market.dates.back(),"流水日期须有效且不晚于最新收盘日");
    const auto end=field(*c,"delisted");
    require(date>=field(*c,"listed")&&(kind=="dividend"||end.empty()||date<end),"流水日期不在证券上市区间");
    Int count=0,price=0,amount=0,fee=0;
    if(kind=="buy"||kind=="sell"){
        require(date<market.dates.front()||std::binary_search(market.dates.begin(),market.dates.end(),date),
                "买卖日期须为已覆盖的交易日，或早于行情样本起始日");
        count=shares(body);
        price=hundredths(body,"price");
        fee=body.contains("fee")?hundredths(body,"fee"):0;
        require(count>0&&price>0&&price<=max_fen/count,"请检查成交股数、成交价格与总金额");
        amount=count*price;
    }else if(kind=="dividend"){
        amount=hundredths(body,"amount");
        require(amount>0,"分红请登记实际到账的正数金额");
    }else if(kind=="adjust"){
        count=shares(body);
        require(count!=0,"送转或拆合股变动股数不能为零");
    }else throw std::invalid_argument("请选择买入、卖出、实际到账分红或股数调整");
    return {{"id",id},{"seq",seq},{"date",date},{"code",code},{"kind",kind},
            {"name",c->at("name")},{"industry",field(*c,"industry",512)},
            {"price_fen",price},{"amount_fen",amount},{"fee_fen",fee},
            {"shares",count},{"memo",field(body,"memo",2000)}};
}

struct Account {
    string name,industry;
    Int quantity=0,invested=0,cost=0,realized=0,dividends=0,fees=0,value=0;
    bool priced=true;
    void merge(const Account& a){
        invested=checked(invested+a.invested);
        cost=checked(cost+a.cost);
        realized=checked(realized+a.realized);
        dividends=checked(dividends+a.dividends);
        fees=checked(fees+a.fees);
        value=checked(value+a.value);
        priced=priced&&a.priced;
    }
    json totals()const{
        json result={{"cost",yuan(cost)},{"invested",yuan(invested)},{"realized",yuan(realized)},
                     {"fees",yuan(fees)},{"dividends",yuan(dividends)},{"value",nullptr},
                     {"unrealized",nullptr},{"profit",nullptr},{"return_pct",nullptr}};
        if(priced){
            const Int profit=realized+dividends+value-cost;
            result["value"]=yuan(value);
            result["unrealized"]=yuan(value-cost);
            result["profit"]=yuan(profit);
            if(invested)result["return_pct"]=100.*profit/invested;
        }
        return result;
    }
};

// Exact half-up apportionment, without multiplying the whole cost by the
// quantity sold. The last sale absorbs any remaining rounding difference.
Int allocate(Int cost,Int sold,Int held){
    return (cost/held)*sold+((cost%held)*sold+held/2)/held;
}
std::map<string,Account> replay(const json& book,json& transactions){
    std::map<string,Account> accounts;
    if(!book.contains("entries"))return accounts;
    for(const auto& entry:book.at("entries")){
        const auto code=entry.at("code").get<string>();
        const auto& kind=entry.at("kind");
        const Int n=entry.at("shares"),amount=entry.at("amount_fen"),fee=entry.at("fee_fen");
        auto& a=accounts[code];
        a.name=entry.at("name").get<string>();
        a.industry=entry.at("industry").get<string>();
        Int cash=0,gain=0;
        if(kind=="buy"){
            require(a.quantity+n<=max_shares,"单股持仓超过十亿股");
            cash=-amount-fee;
            a.invested=checked(a.invested-cash);
            a.cost=checked(a.cost-cash);
            a.quantity+=n;
        }else if(kind=="sell"){
            require(a.quantity>=n,"按日期和同日录入顺序重算后，卖出股数超过当时持仓");
            const auto basis=allocate(a.cost,n,a.quantity);
            cash=amount-fee;
            gain=checked(cash-basis);
            a.quantity-=n;
            a.cost-=basis;
            a.realized=checked(a.realized+gain);
        }else if(kind=="dividend"){
            require(a.invested>0,"登记分红前须有该股的买入记录，可在清仓后补记到账金额");
            cash=amount;
            a.dividends=checked(a.dividends+amount);
        }else{
            require(kind=="adjust"&&a.quantity>0&&a.quantity+n>0&&a.quantity+n<=max_shares,
                    "股数调整前后须有持仓，且不超过十亿股");
            a.quantity+=n;
        }
        a.fees=checked(a.fees+fee);
        transactions.push_back({{"id",entry.at("id")},{"seq",entry.at("seq")},{"date",entry.at("date")},
            {"code",code},{"name",a.name},{"kind",kind},{"shares",n},{"price",yuan(entry.at("price_fen").get<Int>())},
            {"amount",yuan(amount)},{"fee",yuan(fee)},{"cash_flow",yuan(cash)},{"realized",yuan(gain)},
            {"memo",entry.at("memo")}});
    }
    std::reverse(transactions.begin(),transactions.end());
    return accounts;
}

struct Group {
    string label,code;
    Int count=0,value=0;
    bool priced=true;
    void add(const Account& a){
        ++count;
        priced=priced&&a.priced;
        value=checked(value+a.value);
    }
};
json weight(Int value,const Account& all){
    return all.priced&&all.value?json(100.*value/all.value):json(nullptr);
}
bool exceeds(Int value,Int limit,const Account& all){
    return all.priced&&all.value>0&&value*10000>limit*all.value;
}
const json defaults={{"stock",30},{"industry",50},{"risk",50}};
}

json ledger_view(const Market& market,const json& book){
    const auto& day=market.dates.back();
    const json& limits=book.contains("limits")?book.at("limits"):defaults;
    const auto stock_limit=hundredths(limits,"stock",100);
    auto transactions=json::array(),positions=json::array(),missing=json::array(),groups=json::array();
    auto accounts=replay(book,transactions);
    std::map<string,std::map<string,Group>> blocks;
    Account all;
    for(auto& [code,a]:accounts){
        const auto* c=security(market,code);
        const auto price=close_price(c,day);
        if(c){
            a.name=c->at("name").get<string>();
            a.industry=field(*c,"industry",512);
        }
        string risk=book.contains("risks")?field(book.at("risks"),code.c_str(),240):"";
        if(a.quantity){
            a.priced=price.has_value();
            if(price){
                require(*price<=max_fen/a.quantity,"持仓市值超出记账范围");
                a.value=*price*a.quantity;
            }else missing.push_back(code);

            auto& stock=blocks["stock"][code];
            stock.label=a.name;stock.code=code;stock.add(a);
            auto& sector=blocks["industry"][a.industry];
            sector.label=a.industry.empty()?"未分类":a.industry;sector.add(a);
            auto& group=blocks["risk"][risk];
            group.label=risk.empty()?"未设置":risk;group.add(a);
        }
        auto row=a.totals();
        row.update({{"code",code},{"name",a.name},{"industry",a.industry},{"risk",risk},{"shares",a.quantity},
            {"avg_cost",a.quantity?json(yuan(a.cost)/a.quantity):json(nullptr)},
            {"close",price?json(yuan(*price)):json(nullptr)}});
        positions.push_back(std::move(row));
        all.merge(a);
    }
    for(auto& row:positions){
        const auto& a=accounts.at(row.at("code").get<string>());
        row["weight_pct"]=weight(a.value,all);
        row["exceeded"]=exceeds(a.value,stock_limit,all);
    }
    for(const auto kind:{"stock","industry","risk"}){
        const auto cap=hundredths(limits,kind,100);
        for(const auto& [tag,g]:blocks[kind]){
            groups.push_back({{"kind",kind},{"label",g.label},{"code",g.code},{"count",g.count},
                {"value",g.priced?json(yuan(g.value)):json(nullptr)},{"limit_pct",yuan(cap)},
                {"weight_pct",weight(g.value,all)},{"exceeded",!tag.empty()&&exceeds(g.value,cap,all)}});
        }
    }
    return {{"summary",all.totals()},{"positions",std::move(positions)},{"transactions",std::move(transactions)},
            {"limits",limits},{"groups",std::move(groups)},{"missing",std::move(missing)}};
}

void ledger_change(const Market& market,json& book,const json& body){
    auto candidate=book.is_null()?json::object():book;
    const auto action=field(body,"action");
    if(action=="limits"){
        for(const auto kind:{"stock","industry","risk"})
            candidate["limits"][kind]=yuan(hundredths(body,kind,100));
    }else if(action=="risk"){
        const auto code=field(body,"code");
        require(security(market,code),"请选择样本中的证券");
        require(body.contains("risk")&&body.at("risk").is_string(),"请填写风险标签，清空时请传空字符串");
        auto tag=field(body,"risk",240);
        candidate["risks"][code]=tag;
    }else{
        auto& entries=candidate["entries"];
        if(entries.is_null())entries=json::array();
        if(action=="add"){
            auto seq=candidate.value("next_seq",Int{1});
            entries.push_back(transaction(market,body,random_token().substr(0,32),seq));
            candidate["next_seq"]=seq+1;
        }else{
            require(action=="update"||action=="delete","未知持仓操作");
            const auto id=field(body,"id");
            auto it=std::find_if(entries.begin(),entries.end(),[&](const json& r){return r.at("id")==id;});
            require(it!=entries.end(),"未找到这笔流水，请刷新记录");
            if(action=="delete")entries.erase(it);
            else *it=transaction(market,body,id,it->at("seq").get<Int>());
        }
        std::sort(entries.begin(),entries.end(),[](const json& x,const json& y){
            return x.at("date")==y.at("date")?x.at("seq")<y.at("seq"):x.at("date")<y.at("date");
        });
    }
    // Deleting or editing one trade may invalidate a later sale or dividend.
    // Never commit a partial replay or keep a mutation rejected by validation.
    ledger_view(market,candidate);
    book=std::move(candidate);
}
}
