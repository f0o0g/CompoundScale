#include "portfolio/impact.hpp"
#include "research/fiscal.hpp"
#include <iostream>
#include <stdexcept>

using namespace cs;
namespace {
using std::string;
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
const string date="2025-10-31",period="2025-09-30",listed="2003-11-18",pub="2025-10-30";
json report(const string& stamp,double profit){
    return {{"period",period},{"pub",stamp},{"source","合成三季报"},{"profit",profit*1e8},{"revenue",640e8}};
}
json company(){
    return {{"code","600900"},{"listed",listed},{"earnings",json::array({report(pub,240)})},
            {"shares",json::array({json{{"date","2025-01-01"},{"pub","2025-01-02"},{"total",245e8},{"a",245e8}}})}};
}
json forecast(string code="600900"){
    auto actual=fiscal_impl::facts(report(pub,240));
    json card={{"group","filings"},{"id","filing-"+period},{"period",period},{"pub",pub},{"values",actual}};
    json ctx={{"code",code},{"listed",listed},{"target_year",2025},{"share_class","A"},{"date",date},
              {"period",period},{"actual",actual},{"cards",json::array({card})}};
    json row={{"code",code},{"target_year",2025},{"period",period},{"context",ctx}};
    auto& x=row["draft"]["scenarios"]["base"];
    auto& base=row["result"]["scenarios"]["base"];
    base={{"profit",300},{"revenue",800}};
    if(code=="600900"){
        x={{"method","industry"},{"mode",0},{"power",600},{"tariff",0.25}};
        base["operations"]={{"power",600}};
    }else if(code=="601600"){
        x={{"method","industry"},{"mode",0},{"price",20000},{"volume",100}};
        base["operations"]={{"realized_price",20000},{"volume",100}};
    }else x={{"method","margin"},{"revenue",160},{"parent_margin",0}};
    return row;
}
json price(){
    json row;
    row["prices"]["target_date"]="2026-10-31";
    row["valuation"]["scenarios"]["base"]["flows"]=json::array();
    row["valuation"]["buy_limit"]=nullptr;
    return row;
}
json observed(const json& basis,const string& key,double value){
    for(auto f:operating_fields(basis))if(f.at("field")==key){
        f.update({{"pub","2026-01-05 14:00:00"},{"source","运营公告表一"},{"value",value}});
        return f;
    }
    throw std::runtime_error("operating assumption missing");
}
void operations(){
    const auto hydro=fiscal_basis(forecast(),price());
    auto body=observed(hydro,"base.power",570);
    auto diff=operating_change(hydro,body);
    check(diff.at("old")==600&&diff.at("delta")==-30&&diff.at("pct")==-5&&diff.at("source")=="运营公告表一"
          &&diff.at("field")=="base.power"&&diff.at("impact")==true,"hydro change");
    check(operating_change(hydro,body)==diff,"unstable observation");
    auto stock=company();
    auto issued=body;
    issued["field"]="volume";
    issued["pub"]="2026-01-05 15:00:01";
    stock["operations"]=json::array({issued,json{{"pub",false}},json{{"field",nullptr}},nullptr});
    check(fiscal_changes(hydro,stock,"2026-01-05").empty(),"operating result leaked past close");
    auto incoming=fiscal_changes(hydro,stock,"2026-01-06");
    check(incoming.size()==1&&incoming[0]["delta"]==-30&&incoming[0]["impact"]==true,"local operating publication");
    issued["pub"]="2026-01-06 15:00:00";
    issued["cancelled"]=true;
    stock["operations"].push_back(issued);
    incoming=fiscal_changes(hydro,stock,"2026-01-06");
    check(incoming.size()==1&&incoming[0]["value"].is_null()&&incoming[0]["impact"]==true,"withdrawn volume");
    issued["period"]="2025-12-31";
    issued["cancelled"]=false;
    stock["operations"]=json::array({issued});
    incoming=fiscal_changes(hydro,stock,"2026-01-06");
    check(incoming.size()==1&&incoming[0]["delta"].is_null()&&incoming[0]["impact"]==false,"unknown reporting window");
    auto split=forecast();
    split["draft"]["scenarios"]["base"]["known_months"]=1;
    auto derived=operating_change(fiscal_basis(split,price()),body);
    check(derived.at("field")==""&&derived.at("missing")!="","known months counted twice");
    const auto aluminum=fiscal_basis(forecast("601600"),price());
    body=observed(aluminum,"base.price",21000);
    body.update({{"period","2025-10"},{"unit","美元/吨"},{"scope","含税现货价"}});
    diff=operating_change(aluminum,body);
    const string gap=diff.at("missing");
    check(gap.find("2025-11")!=string::npos&&gap.find("2025-12")!=string::npos&&gap.find("单位")!=string::npos
          &&gap.find("含税")!=string::npos&&diff.at("delta").is_null()&&diff.at("pct").is_null()&&
          diff.at("old")==20000&&diff.at("impact")==false&&diff.at("field")=="","mismatched price compared");
    const auto generic=fiscal_basis(forecast("600001"),price());
    diff=operating_change(generic,observed(generic,"base.revenue",170));
    check(diff.at("field")=="base.revenue"&&diff.at("delta")==10,"generic revenue");
    diff=operating_change(generic,observed(generic,"base.parent_margin",2));
    check(diff.at("pct").is_null()&&diff.at("delta")==2,"percentage from zero");
    body=observed(generic,"base.revenue",170);
    body["value"]=nullptr;
    bool rejected=false;
    try{operating_change(generic,body);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"missing operating value treated as zero");
}
void disclosures(){
    const auto basis=fiscal_basis(forecast(),price());
    auto c=company();
    auto manual=forecast();
    manual["context"]["cards"]=json::array();
    check(fiscal_changes(fiscal_basis(manual,price()),c,date).empty(),"manual anchor confirmed unchanged");
    manual["context"]["actual"]["profit"]=250;
    auto backfill=fiscal_changes(fiscal_basis(manual,price()),c,date);
    check(backfill.size()==1&&backfill[0]["delta"]==-10,"late report vs manual anchor");
    auto past=report("2025-11-03 12:00",200);
    past["period"]="2025-06-30";
    c["earnings"].push_back(past);
    check(fiscal_changes(basis,c,"2025-11-03").empty(),"unrelated filing");
    for(const string stamp:{"2025-11-03 15:00:00","2025-11-03 15:00:01","2025-11-03"}){
        auto issuer=c;
        issuer["earnings"].push_back(report(stamp,215));
        auto same=fiscal_changes(basis,issuer,"2025-11-03");
        check(same.size()==(stamp=="2025-11-03 15:00:00"?1:0),"close cutoff");
        auto next=fiscal_changes(basis,issuer,"2025-11-04");
        check(next.size()==1&&next[0]["delta"]==-25&&next[0]["impact"]==true&&next[0]["kind"]=="filing","correction");
        check(next==fiscal_changes(basis,issuer,"2025-11-05"),"unstable correction");
    }
    c["earnings"].push_back(report("2025-11-03",240));
    check(fiscal_changes(basis,c,"2025-11-04").empty(),"unchanged values");
    auto annual=report("2026-03-12",280);
    annual["period"]="2025-12-31";
    c["earnings"].push_back(annual);
    auto news=fiscal_changes(basis,c,"2026-03-13");
    check(news.size()==1&&news[0]["delta"]==-20&&news[0]["details"].size()==2,"annual comparison");
    auto cap=company();
    cap["shares"].push_back({{"date","2025-11-05"},{"pub","2025-11-03"},{"a",255e8},{"total",255e8}});
    check(fiscal_changes(basis,cap,"2025-11-04").empty(),"early capital change");
    auto shares=fiscal_changes(basis,cap,"2025-11-05");
    check(shares.size()==1&&shares[0]["kind"]=="shares"&&shares[0]["delta"]==10,"share comparison");
}
void dividends(){
    auto c=company(),quote=price();
    const auto b=fiscal_basis(forecast(),quote);
    check(fiscal_changes(b,c,"2026-10-31").empty(),"premature expiry");
    auto expired=fiscal_changes(b,c,"2026-11-02");
    check(expired.size()==1&&expired[0]["invalid"]==true&&expired[0]["kind"]=="expired","target expiry");
    json flow={{"id","p1"},{"included",true},{"dps",0.6},{"ex_date","2026-06-01"},{"pay_date","2026-06-05"}};
    quote["valuation"]["scenarios"]["base"]["flows"].push_back(flow);
    auto basis=fiscal_basis(forecast(),quote);
    check(fiscal_changes(basis,c,"2026-05-29").empty(),"ex-date premature");
    auto missed=fiscal_changes(basis,c,"2026-06-01");
    check(missed.size()==1&&missed[0]["kind"]=="ex"&&missed[0]["invalid"]==true,"included dividend did not expire");
    check(missed==fiscal_changes(basis,c,"2026-06-02"),"duplicate loss of rights");
    auto pending_ex=quote;
    pending_ex["valuation"]["scenarios"]["base"]["flows"][0]["ex_date"]=nullptr;
    auto unpaid=fiscal_basis(forecast(),pending_ex);
    check(fiscal_changes(unpaid,c,"2026-06-01").empty()&&
          fiscal_changes(unpaid,c,"2026-06-05").at(0).at("invalid")==true,"undated dividend after payment");
    c["dividends"]=json::array({json{{"id","p1"},{"year",2025},{"pub","2026-05-12"},{"ex","2026-06-04"},
        {"paid","2026-06-08"},{"per_ten",7},{"source","合成实施公告"}}});
    auto update=fiscal_changes(basis,c,"2026-06-01");
    check(update.size()==1&&update[0]["kind"]=="dividend"&&update[0]["old"]==0.6
        &&update[0]["value"]==0.7&&update[0]["invalid"]==false,"revised dividend");
    check(fiscal_changes(basis,c,"2026-06-04").at(0).at("invalid")==true,"revised ex-date");
    auto aliased=c;
    aliased["dividend_aliases"]["p1"]="reviewed";
    aliased["dividends"][0]["id"]="reviewed";
    aliased["dividends"][0]["dps_a"]=0.2;
    auto conflict=fiscal_changes(basis,aliased,"2026-06-01");
    check(conflict.size()==1&&conflict.at(0).at("kind")=="dividend"&&conflict[0]["value"].is_null()&&
          !conflict[0]["missing"].get<string>().empty(),"payment conflict or duplicate");
    c["dividends"][0]["cancelled"]=true;
    auto cancelled=fiscal_changes(basis,c,"2026-06-04");
    check(cancelled.size()==1&&cancelled[0]["invalid"]==true&&cancelled[0]["value"].is_null(),"cancelled cash flow");
    flow["included"]=false;
    quote["valuation"]["scenarios"]["base"]["flows"][0]=flow;
    check(fiscal_changes(fiscal_basis(forecast(),quote),company(),"2026-06-05").empty(),"ignored cash flow invalidated");
}
}
int main()try{
    operations();
    disclosures();
    dividends();
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
