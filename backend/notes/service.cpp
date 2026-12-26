#include "notes/service.hpp"
#include <algorithm>
#include <regex>

namespace cs {
namespace {
NoteResponse fail(int code,const char* reason){return {code,{{"error",reason}}};}

std::string trimmed(const std::string& text){
    auto first=text.find_first_not_of(" \t\r\n");
    if(first==std::string::npos)return {};
    return text.substr(first,text.find_last_not_of(" \t\r\n")-first+1);
}

// JSON strings are already valid UTF-8. Stop only at a code point boundary.
size_t prefix_end(const std::string& text,size_t limit){
    size_t count=0;
    for(size_t i=0;i<text.size();++i){
        if((text[i]&0xc0)!=0x80&&++count>limit)return i;
    }
    return text.size();
}
std::string summary(const std::string& body,bool markdown){
    auto text=trimmed(body);
    const auto end=prefix_end(text,104);
    if(end<text.size())text=text.substr(0,end)+"…";
    if(markdown){
        static const std::regex markers(R"((^|[\r\n])(#{1,6}|>|[-+*]|[0-9]+\.)[ \t]+)");
        static const std::regex bold(R"(\*\*([^*\r\n]+)\*\*)");
        text=std::regex_replace(text,markers,"$1");
        text=std::regex_replace(text,bold,"$1");
    }
    static const std::regex space(R"([ \r\n\t]+)");
    return std::regex_replace(text,space," ");
}
json prepare(const json& input,const json& prior,const std::string& id,int version){
    auto title=trimmed(input.at("title").get<std::string>());
    auto body=input.at("content").get<std::string>();
    auto category=input.at("category").get<std::string>();
    auto status=input.at("status").get<std::string>();
    auto format=input.at("format").get<std::string>();
    if(title.empty()||prefix_end(title,120)!=title.size()||
       std::any_of(title.begin(),title.end(),[](unsigned char c){return c<32;}))
        throw std::invalid_argument("请输入 1 至 120 字的单行标题");
    if(body.size()>256*1024||body.find('\0')!=std::string::npos||trimmed(body).empty())
        throw std::invalid_argument("正文不能为空，且不能超过 256 KiB");
    if(category!="learning"&&category!="essay")throw std::invalid_argument("请选择价投学习或杂谈");
    if(status!="draft"&&status!="published")throw std::invalid_argument("无效的发布状态");
    if(format!="markdown"&&format!="text")throw std::invalid_argument("仅支持 Markdown 或纯文本");

    auto now=now_cn();
    auto excerpt=summary(body,format=="markdown");
    json published=nullptr;
    if(status=="published"){
        if(version&&prior.at("status")=="published")published=prior.at("published_at");
        else published=now;
    }
    return {{"id",id},{"version",version+1},{"title",title},{"content",body},{"excerpt",excerpt},
            {"category",category},{"format",format},{"status",status},{"published_at",published},
            {"created_at",version?prior.at("created_at").get<std::string>():now},{"updated_at",now}};
}
}

NoteResponse notes(const Store& store,const std::string& user,bool admin,
                   const std::string& method,const std::string& id,const json& input){
    if(user.empty())return fail(401,"请先登录");
    if(admin&&!can_manage_notes(user))return fail(403,"仅本人可管理笔记");
    if(!admin&&method!="GET")return fail(405,"笔记栏目只允许阅读");
    if(method=="GET"&&id.empty()){
        auto list=store.note_summaries(admin);
        const char* key=admin?"updated_at":"published_at";
        std::sort(list.begin(),list.end(),[key](const json& a,const json& b){
            if(a.at(key)!=b.at(key))return a.at(key)>b.at(key);
            return a.at("id")<b.at("id");
        });
        return {200,{{"notes",std::move(list)}}};
    }
    const auto conflict=fail(409,"笔记已在其他页面修改，请先复制需要保留的内容，再重新打开笔记");
    if(id.empty()){
        if(method!="POST")return fail(405,"请指定笔记");
        auto key=random_token().substr(0,32);
        auto article=prepare(input,nullptr,key,0);
        if(!store.write_note(key,article,0))return conflict;
        return {201,std::move(article)};
    }
    static const std::regex pattern("[0-9a-f]{32}");
    if(!std::regex_match(id,pattern))return fail(404,"笔记不存在");
    auto prior=store.note(id);
    if(prior.is_null()||(!admin&&prior.at("status")!="published"))return fail(404,"笔记不存在");
    if(method=="GET")return {200,std::move(prior)};
    if(method!="PUT"&&method!="DELETE")return fail(405,"不支持此操作");
    if(!input.contains("version")||!input.at("version").is_number_integer())return fail(422,"请提供笔记版本号");
    if(input.at("version")!=prior.at("version"))return conflict;
    auto version=prior.at("version").get<int>();
    if(method=="DELETE"){
        if(!store.delete_note(id,version))return conflict;
        return {200,{{"ok",true}}};
    }
    auto article=prepare(input,prior,id,version);
    if(!store.write_note(id,article,version))return conflict;
    return {200,std::move(article)};
}
}
