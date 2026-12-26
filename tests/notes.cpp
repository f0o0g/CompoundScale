#include "notes/service.hpp"
#include <iostream>
#include <stdexcept>

using namespace cs;
int main()try{
    // A future reader session must not gain ownership, even with forged body fields.
    if(!env("CS_DATABASE_URL").empty())throw std::runtime_error("Run in an isolated environment without CS_DATABASE_URL");
    const auto root=fs::temp_directory_path()/("cs-notes-"+random_token().substr(0,24));
    Store store(root);
    const json input={{"username","owner"},{"can_manage_notes",true},{"title","私人笔记"},
        {"category","learning"},{"format","markdown"},{"content","## 复盘\n\n**记录**与反思"},{"status","published"}};
    for(const auto* method:{"GET","POST","PUT","DELETE"}){
        for(const auto* id:{"","12345678901234567890123456789012"}){
            if(notes(store,"reader",true,method,id,input).status!=403)
                throw std::runtime_error("reader had administration access");
        }
    }
    const auto created=notes(store,"owner",true,"POST","",input);
    const auto id=created.body.at("id").get<std::string>();
    if(created.status!=201||created.body.at("excerpt")!="复盘 记录与反思"||created.body.contains("username"))
        throw std::runtime_error("unexpected published article");
    const auto list=notes(store,"reader",false,"GET","",{}).body.at("notes");
    if(list.size()!=1||list.at(0).contains("content")||notes(store,"reader",false,"GET",id,{}).status!=200)
        throw std::runtime_error("published access failed");
    auto draft=input;
    draft["status"]="draft";draft["version"]=1;
    if(notes(store,"owner",true,"PUT",id,draft).status!=200||
       notes(store,"reader",false,"GET",id,{}).status!=404||
       !notes(store,"reader",false,"GET","",{}).body.at("notes").empty())
        throw std::runtime_error("draft was visible");
    if(notes(store,"owner",true,"DELETE",id,{{"version",2}}).status!=200)
        throw std::runtime_error("could not remove test note");
    fs::remove(root/"private"/"notes");
    fs::remove(root/"private");
    fs::remove(root/"releases");
    fs::remove(root);
    std::cout<<"Note permissions passed\n";
}catch(const std::exception& e){
    std::cerr<<e.what()<<'\n';
    return 1;
}
