#pragma once
#include "process.hpp"
#include "platform.hpp"
#include "service.hpp"
#include <cctype>
#include <charconv>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>
namespace cs::research_impl {
using J = nlohmann::json;
using std::string;
using SV = std::string_view;

inline void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
inline string field(const J& obj,const char* key,size_t max=128,bool required=true) {
    auto value=obj.value(key,string{});
    check(value.size()<=max && value.find('\0')==string::npos,"文本太长或包含无效字符");
    check(!required || value.find_first_not_of(" \r\n\t")!=string::npos,"请填写必需的字段");
    return value;
}
inline void write_private(const fs::path& path,const string& content) {
    std::ofstream stream(path,std::ios::binary|std::ios::trunc);
    stream.write(content.data(),std::streamsize(content.size()));
    stream.close();
    check(bool(stream),"无法写入个人资料目录");
}
inline J read_parts(const fs::path& dir,const J& doc) {
    auto path=dir/(doc.at("id").get<string>()+".parts.json");
    std::ifstream in(path,std::ios::binary);
    check(bool(in),"提取内容不可读取，请恢复备份或重新上传");
    auto parts=J::parse(in);
    check(parts.is_array() && doc.at("parts_hash")==sha256(parts.dump()),"资料内容发生变化，请重新上传核对");
    return parts;
}
inline void append_part(J& parts,string label,string text) {
    if (text.find_first_not_of(" \r\n\t")==string::npos) return;
    check(parts.size()<25000 && text.find('\0')==string::npos,"请拆分过大的文件或换用 UTF-8 文本");
    parts.push_back({{"index",parts.size()},{"label",std::move(label)},{"text",std::move(text)}});
}

// Read only cell values. No external entities, links, formulas, macros or styles
// are executed. Coordinates are retained so a missing column cannot shift data.
inline string xml_value(SV raw) {
    string out;
    while (!raw.empty()) {
        if (raw.front()!='&') {out+=raw.front(); raw.remove_prefix(1); continue;}
        auto end=raw.find(';');
        check(end!=SV::npos && end<16,"表格中的字符编码异常");
        auto code=raw.substr(1,end-1);
        if (code=="amp") out+='&';
        else if (code=="lt") out+='<';
        else if (code=="gt") out+='>';
        else if (code=="quot") out+='"';
        else if (code=="apos") out+='\'';
        else {
            bool hex=code.starts_with("#x");
            check(code.starts_with("#"),"不支持外部 XML 实体");
            code.remove_prefix(hex ? 2 : 1);
            unsigned cp=0;
            auto r=std::from_chars(code.data(),code.data()+code.size(),cp,hex ? 16 : 10);
            check(r.ec==std::errc() && r.ptr==code.data()+code.size() && cp>0 && cp<=0x10ffff,
                  "表格中的字符编码异常");
            if (cp<128) out+=char(cp);
            else {
                int n=cp<2048 ? 1 : cp<65536 ? 2 : 3;
                out+=char((n==1?192:n==2?224:240)|(cp>>(n*6)));
                while(n) { --n; out+=char(128|((cp>>(n*6))&63)); }
            }
        }
        raw.remove_prefix(end+1);
    }
    return out;
}
template<class F>
void nodes(SV xml,const string& tag,F fn) {
    const string a="<"+tag,b="</"+tag+">";
    size_t p=0;
    while ((p=xml.find(a,p))!=SV::npos) {
        p+=a.size();
        if (p==xml.size() || SV(" \t\r\n/>").find(xml[p])==SV::npos) continue;
        const size_t gt=xml.find('>',p);
        check(gt!=SV::npos,"表格标签不完整");
        auto attr=xml.substr(p,gt-p);
        p=gt+1;
        if (attr.ends_with('/')) {fn(attr,SV{}); continue;}
        const size_t end=xml.find(b,p);
        check(end!=SV::npos,"表格内容不完整");
        fn(attr,xml.substr(p,end-p));
        p=end+b.size();
    }
}
inline string attribute(SV attr,const string& key) {
    size_t p=attr.find(" "+key+"=");
    if (p==SV::npos) return {};
    p+=key.size()+2;
    check(p<attr.size() && (attr[p]=='"' || attr[p]=='\''),"表格属性异常");
    auto end=attr.find(attr[p],p+1);
    check(end!=SV::npos,"表格属性不完整");
    return xml_value(attr.substr(p+1,end-p-1));
}
inline string cell_text(SV xml,const string& tag) {
    string s;
    nodes(xml,tag,[&](SV,SV value){s+=xml_value(value);});
    return s;
}
inline void spreadsheet(const fs::path& dir,const string& stored,J& parts) {
    string list=tool(dir,"tar",{"-tf",stored},512*1024);
    std::istringstream files(list);
    std::vector<string> sheets;
    bool shared=false;
    for (string name; std::getline(files,name);) {
        if (name.ends_with('\r')) name.pop_back();
        if (name=="xl/sharedStrings.xml") shared=true;
        const string prefix="xl/worksheets/sheet";
        if (name.starts_with(prefix) && name.ends_with(".xml") && name.size()>prefix.size()+4) {
            auto num=name.substr(prefix.size(),name.size()-prefix.size()-4);
            if (num.size()<6 && num.find_first_not_of("0123456789")==string::npos) sheets.push_back(name);
        }
    }
    check(!sheets.empty() && sheets.size()<=48,"请上传包含 1 至 48 个工作表的 XLSX");
    size_t remaining=32*1024*1024, text_budget=12*1024*1024;
    auto extract=[&](const string& member){
        auto s=tool(dir,"tar",{"-xOf",stored,member},remaining);
        remaining-=s.size();
        check(s.find("<!DOCTYPE")==string::npos,"不支持含 DTD 的表格");
        return s;
    };
    std::vector<string> strings;
    if (shared) nodes(extract("xl/sharedStrings.xml"),"si",[&](SV,SV si){
        check(strings.size()<200000,"表格共享文本过多");
        strings.push_back(cell_text(si,"t"));
    });
    for (const auto& file:sheets) {
        string xml=extract(file);
        size_t rownum=0;
        nodes(xml,"row",[&](SV meta,SV row){
            ++rownum;
            string line, num=attribute(meta,"r");
            nodes(row,"c",[&](SV attr,SV cell){
                auto ref=attribute(attr,"r"), type=attribute(attr,"t");
                string value=cell_text(cell,type=="inlineStr"?"t":"v");
                if (type=="s" && !value.empty()) {
                    size_t i=0;
                    auto r=std::from_chars(value.data(),value.data()+value.size(),i);
                    check(r.ec==std::errc() && r.ptr==value.data()+value.size() && i<strings.size(),"表格引用失效");
                    value=strings[i];
                }
                string s=ref+"="+(value.empty() ? "〔空值〕" : value)+"\t";
                check(s.size()<=text_budget,"表格展开后过大，请拆分");
                text_budget-=s.size();
                line+=s;
            });
            append_part(parts,file.substr(file.find_last_of('/')+1)+" · 第 "+
                        (num.empty()?std::to_string(rownum):num)+" 行",line);
        });
    }
}
inline J upload(J& state,const J& body,const fs::path& dir) {
    auto filename=field(body,"filename",255);
    check(filename.find_first_of("/\\\r\n")==string::npos,"文件名无效");
    const string& bytes=body.at("content").get_ref<const string&>();
    check(!bytes.empty() && bytes.size()<=32*1024*1024,"请选择 1 字节至 32 MB 的资料");
    auto dot=filename.rfind('.');
    check(dot!=string::npos,"文件名缺少扩展名");
    auto ext=filename.substr(dot);
    for (char& c:ext) c=char(std::tolower(static_cast<unsigned char>(c)));
    check(ext==".pdf" || ext==".xlsx" || ext==".txt" || ext==".csv" || ext==".md" || ext==".json",
          "支持文字版 PDF、XLSX、CSV、Markdown、JSON 和 TXT");
    if (ext==".pdf") check(bytes.starts_with("%PDF-"),"无效的 PDF 文件");
    if (ext==".xlsx") check(bytes.starts_with("PK\003\004"),"无效的 XLSX 文件");
    auto id="doc-"+random_token(), stored=id+ext;
    fs::create_directories(dir);
#ifndef _WIN32
    fs::permissions(dir,fs::perms::owner_all,fs::perm_options::replace);
#endif
    write_private(dir/stored,bytes);
    J parts=J::array();
    string warning;
    try {
        if (ext==".xlsx") {
            spreadsheet(dir,stored,parts);
            warning="按单元格原始值显示。请核对日期、单位及公式缓存值，空值不计为零。";
        } else {
            const bool pdf=ext==".pdf";
            string text=pdf ? tool(dir,"pdftotext",{"-layout","-enc","UTF-8",stored,"-"},16*1024*1024) : bytes;
            if (text.starts_with("\xef\xbb\xbf")) text.erase(0,3);
            if(ext==".json")text=J::parse(text).dump(2);
            size_t start=0,num=0,missing=0;
            bool quoted=false;
            for (size_t i=0;i<=text.size();++i) {
                if (i<text.size() && ext==".csv" && text[i]=='"') quoted=!quoted;
                if (i<text.size() && (quoted || text[i]!=(pdf?'\f':'\n'))) continue;
                auto raw=text.substr(start,i-start);
                if (raw.ends_with('\r')) raw.pop_back();
                auto n=parts.size();
                append_part(parts,"第 "+std::to_string(++num)+(pdf?" 页":" 行"),std::move(raw));
                if (pdf && i<text.size() && parts.size()==n) ++missing;
                start=i+1;
            }
            check(!quoted,"CSV 引号未闭合，请修正后重新上传");
            if (missing) warning=std::to_string(missing)+" 页没有可提取文字，已跳过。可上传 TXT 补充。";
        }
        check(!parts.empty(),"未提取到文字。扫描件请换用文字版 PDF 或上传 UTF-8 文本。");
        check(parts.dump().size()<=20*1024*1024,"提取内容过大，请拆分");
    } catch (const J::exception&) {
        parts=J::array(); warning="文本编码无效，请转换为 UTF-8 后重新上传。";
    } catch (const std::runtime_error& e) {
        parts=J::array(); warning=e.what();
        if (ext==".pdf") warning+=" 请核对 pdftotext 安装及 PDF 文件。";
        if (ext==".xlsx") warning+=" 请核对 bsdtar 安装及 XLSX 文件。";
    }
    auto extracted=parts.dump();
    write_private(dir/(id+".parts.json"),extracted);
    int version=1;
    for (const auto& doc:state["documents"])
        if (doc["filename"]==filename) ++version;
    J doc={{"id",id},{"version",version},{"filename",filename},{"file",stored},{"sha256",sha256(bytes)},{"uploaded_at",now_cn()},
           {"parts_hash",sha256(extracted)},{"status",parts.empty()?"unreadable":"ready"},
           {"warning",warning},{"count",parts.size()}};
    state["documents"].push_back(doc);
    doc["parts"]=std::move(parts);
    return doc;
}
}
