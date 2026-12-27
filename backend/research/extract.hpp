#pragma once
#include "documents.hpp"
#include <cmath>
#include <map>
#include <optional>
#include <algorithm>

namespace cs::research_impl::extraction {
using std::vector;
inline const std::map<string,vector<string>> labels={
    {"revenue",{"营业总收入","营业收入","总营收","营收","revenue","ytd_revenue"}},
    {"parent",{"归属于母公司股东的净利润","归属于母公司所有者的净利润","归属于上市公司股东的净利润","归属于母公司股东净利润","归母净利润","归母净利","parent_profit","n_income_attr_p","ytd_parent","annual_parent"}},
    {"total",{"合并净利润","净利润","net_profit","n_income","ytd_total","annual_total"}},
    {"equity",{"归属于母公司所有者权益合计","归属于母公司股东权益合计","归属于上市公司股东的净资产","归属于母公司所有者的权益","归母净资产","归母权益","total_hldr_eqy_exc_min_int","equity"}},
    {"assets",{"资产总计","总资产","资产总额","total_assets"}},
    {"liabilities",{"负债合计","负债总额","总负债","total_liab"}},
    {"cashflow",{"经营活动产生的现金流量净额","经营现金流净额","经营性现金流净额","经营净现金流","n_cashflow_act","operating_cash_flow"}},
    {"shares",{"总股本","股份总数","shares_yi"}},
    {"dps",{"每股现金红利","每股现金股利","每股派发现金红利","每股分红","每股股息","每10股派发现金红利","每10股派","每10股分红","dps"}},
    {"price",{"收盘价","close"}}
};
inline string clip(const string& line,size_t max=320){
    size_t end=std::min(max,line.size());
    while(end>0&&end<line.size()&&(static_cast<unsigned char>(line[end])&0xc0)==0x80)--end;
    return line.substr(0,end);
}
inline bool has(SV s,SV token){return s.find(token)!=SV::npos;}
inline void replace(string& text,SV a,SV b){
    size_t pos=0;
    while((pos=text.find(a,pos))!=string::npos){
        text.replace(pos,a.size(),b);pos+=b.size();
    }
}
inline string unit(SV s){
    for(auto name:{"亿元","百万元","万元","千元","元","亿股","万股","股"})
        if(has(s,name))return name;
    return {};
}
inline double scale(const string& name){
    if(name=="亿元"||name=="亿股")return 1.;
    if(name=="百万元")return .01;
    if(name=="万元"||name=="万股")return .0001;
    return name=="千元"?.00001:.00000001;
}
inline void add(J& items,const string& key,double value,const string& location,const string& excerpt){
    if(!std::isfinite(value)||std::abs(value)>1e10||items.size()>=160)return;
    if(key=="price"||key=="shares"){if(value<=0)return;}
    else if((key=="dps"||key=="assets"||key=="liabilities")&&value<0)return;
    if(std::count_if(items.begin(),items.end(),[&](const J& item){return item.at("field")==key;})>=16)return;
    items.push_back({{"field",key},{"value",value},{"location",location},{"excerpt",clip(excerpt)}});
}
struct Hit {size_t pos;string key,token;};
inline vector<Hit> matches(const string& line){
    vector<Hit> found;
    for(const auto& [key,words]:labels)for(auto& word:words){
        size_t from=0;
        while((from=line.find(word,from))!=string::npos&&found.size()<100){
            found.push_back({from,key,word});from+=word.size();
        }
    }
    std::sort(found.begin(),found.end(),[](auto& a,auto& b){
        return a.pos!=b.pos?a.pos<b.pos:a.token.size()>b.token.size();
    });
    vector<Hit> result;
    for(const auto& h:found){
        if(!result.empty()&&h.pos<result.back().pos+result.back().token.size())continue;
        result.push_back(h);
    }
    return result;
}
// Preserve quoted thousands separators, but never concatenate comparative columns.
inline string table_row(string raw,bool csv){
    if(csv){
        bool quoted=false;
        for(auto& ch:raw){
            if(ch=='"')quoted=!quoted;
            if(ch==','&&!quoted)ch='\t';
        }
    }
    string row,cell;
    std::istringstream cells(raw);
    while(std::getline(cells,cell,'\t')){
        if(!csv){
            auto eq=cell.find('=');
            if(eq!=string::npos&&eq>0&&eq<16)cell.erase(0,eq+1);
        }
        if(!row.empty())row+='\t';
        row+=cell.empty()||cell=="\"\""?"〔空值〕":cell;
    }
    return row;
}
inline std::optional<double> read_number(string text,const Hit& hit,const string& fallback,string& basis){
    if(has(text,"〔空值〕")&&text.find("〔空值〕")<text.find_first_of("0123456789"))return {};
    auto at=text.find_first_of("0123456789");
    if(at==string::npos||at>72)return {};
    auto prefix=text.substr(0,at);
    for(auto skip:{"增长","同比","环比","占比","增幅","增速","降幅","下降","率","变动","扣除非经常","上年","百分点","--","不适用","null","缺失","%"})
        if(has(prefix,skip))return {};
    if(at>0&&text[at-1]=='.')return {};
    size_t end=at;
    while(end<text.size()&&text[end]>='0'&&text[end]<='9')++end;
    // Only a 3-digit group is a thousands separator.
    if(end-at<=3)while(end+3<text.size()&&text[end]==','&&
        text.find_first_not_of("0123456789",end+1)==end+4)end+=4;
    if(end<text.size()&&text[end]==','){
        auto last=text.substr(end+1);
        if(last.size()==3&&last.find_first_not_of("0123456789")==string::npos)end+=4;
    }
    if(end<text.size()&&text[end]=='.'){
        ++end;while(end<text.size()&&text[end]>='0'&&text[end]<='9')++end;
    }
    string number=text.substr(at,end-at);
    std::erase(number,',');
    double value;
    if(std::from_chars(number.data(),number.data()+number.size(),value).ec!=std::errc())return {};
    auto tail=text.substr(end);
    const auto i=tail.find_first_not_of(" \t\"*");
    tail=i==string::npos?"":tail.substr(i);
    if(tail.starts_with("%")||tail.starts_with("年")||tail.starts_with("倍")||tail.starts_with("e+")||tail.starts_with("e-")||
       tail.starts_with("美元")||tail.starts_with("港元")||tail.starts_with("港币")||tail.starts_with("至")||tail.starts_with("~"))return {};
    while(!prefix.empty()&&std::isspace(static_cast<unsigned char>(prefix.back())))prefix.pop_back();
    if(prefix.ends_with('-')||prefix.ends_with('(')||prefix.ends_with("负"))value=-value;
    if(hit.key=="dps"||hit.key=="price"){
        basis="元/股";
        if(has(hit.token,"10")){basis="元/10股";value/=10;}
    }else{
        string u;
        for(auto name:{"亿元","百万元","万元","千元","元","亿股","万股","股"})
            if(tail.starts_with(name)){u=name;break;}
        if(u.empty()&&tail.starts_with("亿"))u=hit.key=="shares"?"亿股":"亿元";
        if(u.empty()&&tail.starts_with("万"))u=hit.key=="shares"?"万股":"万元";
        if(u.empty())u=unit(prefix);
        if(hit.key=="shares"){
            if(!has(u,"股"))u=hit.token=="shares_yi"?"亿股":"股";
        }else if(u.empty()||has(u,"股"))u=fallback;
        basis=u;value*=scale(u);
    }
    return value;
}
struct Reader {
    J& items;
    string code,unitName;
    bool predicted=false,matchedCode=false;
    void scan(const string& source,const string& text){
        std::istringstream input(text);
        string line;
        while(std::getline(input,line)){
            if(line.size()>12000)continue;
            replace(line,"（","(");replace(line,"）",")");replace(line,"％","%");
            replace(line,"−","-");replace(line,"－","-");replace(line,"，",",");
            replace(line,"　"," ");replace(line,"**","");replace(line,"每 10 股","每10股");
            replace(line,"每 10股","每10股");replace(line,"每10 股","每10股");
            auto at=line.find("单位");
            if(at!=string::npos){
                auto u=unit(clip(line.substr(at),32));
                if(has(u,"元"))unitName=u;
            }
            for(auto marker:{"证券代码","股票代码","公司代码","ts_code","\"code\""}){
                auto p=line.find(marker);
                if(p==string::npos)continue;
                p=line.find_first_of("0123456789",p);
                if(p!=string::npos&&p+6<=line.size()&&line.find_first_not_of("0123456789",p)>=p+6){
                    check(line.substr(p,6)==code,"资料中的证券代码与所选股票不一致，请核对来源");
                    matchedCode=true;
                }
            }
            auto hits=matches(line);
            for(size_t i=0;i<hits.size();++i){
                const auto& hit=hits[i];
                size_t from=hit.pos+hit.token.size(),to=i+1<hits.size()?hits[i+1].pos:line.size();
                const auto before=line.substr(0,hit.pos);
                if(before.ends_with("扣非")||before.ends_with("扣除非经常性损益的")||before.ends_with("少数股东")||
                    before.ends_with("母公司")||before.ends_with("上年")||before.ends_with("加权平均"))continue;
                string basis;
                auto value=read_number(line.substr(from,to-from),hit,unitName,basis);
                if(!value)continue;
                if(has(line,"预测")||has(line,"预计")||has(line,"假设")||has(line,"预估"))predicted=true;
                add(items,hit.key,*value,source+" · "+basis,hit.pos<130?line:line.substr(hit.pos));
            }
        }
    }
};
}
