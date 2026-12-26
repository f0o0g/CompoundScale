#include "research/review.hpp"
#include "research/industry.hpp"
#include <cmath>
#include <map>
#include <stdexcept>

namespace cs {
namespace {
using std::string;

void require(bool ok,const char* message){
    if(!ok)throw std::invalid_argument(message);
}

const json& stored(const json& state,const string& code){
    static const json empty=json::object();
    if(!state.contains("industry_reviews")||!state.at("industry_reviews").contains(code))return empty;
    return state.at("industry_reviews").at(code);
}

// One observation per issuer and fiscal year. A revision on the same cutoff day
// supersedes an earlier version only if it, too, predates the annual release.
json statistics(const json& versions){
    std::map<int,const json*,std::greater<int>> latest;
    for(const auto& row:versions){
        if(!row.contains("first_pub")||row.value("retrospective",true)||row.at("actual").is_null())continue;
        auto date=row.at("date").get<string>(),saved=row.at("saved_at").get<string>().substr(0,10);
        auto published=row.at("first_pub").get<string>().substr(0,10);
        if(!valid_date(date)||!valid_date(saved)||date>=published||saved>=published)continue;
        auto& best=latest[row.at("year").get<int>()];
        if(!best||best->at("date")<date||(best->at("date")==date&&best->at("version")<row.at("version")))best=&row;
    }
    json rows=json::array(),metrics=json::object();
    for(const auto& entry:latest)rows.push_back(entry.second->at("id"));
    for(auto key:{"revenue","net_profit","profit","eps"}){
        int count=0,rates=0,high=0,low=0;
        double bias=0,absolute=0,relative=0;
        for(const auto& entry:latest){
            const auto& error=entry.second->at("errors").at(key);
            if(!error.at("delta").is_number())continue;
            const auto delta=error.at("delta").get<double>();
            if(!std::isfinite(delta))continue;
            ++count;
            bias+=delta;absolute+=std::abs(delta);
            if(delta>0)++high;
            if(delta<0)++low;
            if(error.at("pct").is_number()){
                auto pct=error.at("pct").get<double>();
                if(std::isfinite(pct)){relative+=std::abs(pct);++rates;}
            }
        }
        metrics[key]={{"count",count},{"pct_count",rates},{"high",high},{"low",low},
                      {"bias",count?json(bias/count):json(nullptr)},
                      {"mae",count?json(absolute/count):json(nullptr)},
                      {"mape",rates?json(relative/rates):json(nullptr)}};
    }
    return {{"ids",rows},{"metrics",metrics}};
}

string read_text(const json& body,const char* key){
    require(body.contains(key)&&body.at(key).is_string(),"复盘字段缺失或格式不正确");
    auto value=body.at(key).get<string>();
    require(value.size()<=6000&&value.find('\0')==string::npos,"每项复盘文字最多 6000 字节，不能含空字符");
    auto start=value.find_first_not_of(" \t\r\n");
    if(start==string::npos)return {};
    return value.substr(start,value.find_last_not_of(" \t\r\n")-start+1);
}
}

json industry_reviews(const Market& market,const json& state,const string& code){
    const auto data=industry_versions(market,state,code);
    const auto& notes=stored(state,code);
    json result=json::object(),fields=json::object();
    for(const auto& v:data.at("versions")){
        auto id=v.at("id").get<string>();
        if(notes.contains(id))result[id]=notes.at(id);
    }
    for(int mode=0;mode<3;++mode){
        for(const auto& field:industry_fields(code,mode))
            fields[field.at("key").get<string>()]={{"label",field.at("label")},{"unit",field.at("unit")}};
    }
    return {{"reviews",result},{"stats",statistics(data.at("versions"))},{"as_of",data.at("as_of")},
            {"release_id",market.version},{"fields",fields}};
}

json industry_review_save(const Market& market,json& state,const json& body){
    const auto code=read_text(body,"code"),id=read_text(body,"version_id");
    require(!body.contains("release_id")||body.at("release_id")==market.version,"年报批次已更新，请导出未保存的文字并刷新核对");
    const auto data=industry_versions(market,state,code);
    const json* target=nullptr;
    for(const auto& v:data.at("versions"))if(v.at("id")==id&&v.at("code")==code){target=&v;break;}
    require(target,"未找到对应公司的预测版本");
    const auto& notes=stored(state,code);
    const auto current=notes.contains(id)?notes.at(id).at("revision").get<long long>():0LL;
    require(body.contains("revision")&&body.at("revision").is_number_integer()&&body.at("revision")==current,
            "复盘已在其他页面更新，请先导出当前文字再刷新记录");

    // Store the evidence viewed at save time, without editing forecast inputs or actuals.
    json review={{"code",code},{"version_id",id},{"revision",current+1},{"saved_at",now_cn()},
                 {"release_id",market.version},{"as_of",data.at("as_of")},{"actual",target->at("actual")}};
    bool filled=false;
    for(auto key:{"cause","lesson","trigger","source"}){
        auto text=read_text(body,key);
        if(!text.empty())filled=true;
        review[key]=text;
    }
    require(filled,"请填写至少一项复盘内容");
    state["industry_reviews"][code][id]=review;
    return review;
}
}
