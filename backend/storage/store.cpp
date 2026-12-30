#include "storage/store.hpp"
#include <map>
#include <fstream>
#include <algorithm>
#include <regex>
#ifdef CS_POSTGRES
#include <libpq-fe.h>
#endif
namespace cs {
#ifdef CS_POSTGRES
struct Db {
    std::unique_ptr<PGconn,decltype(&PQfinish)> conn{PQconnectdb(env("CS_DATABASE_URL").c_str()),PQfinish};
    Db(){
        if(!conn||PQstatus(conn.get())!=CONNECTION_OK||PQsetClientEncoding(conn.get(),"UTF8")!=0)
            throw std::runtime_error("PostgreSQL 连接失败");
    }
    using Result=std::unique_ptr<PGresult,decltype(&PQclear)>;
    Result sql(const std::string& query,const std::vector<std::string>& params={}){
        std::vector<const char*> values;
        for(auto& p:params) values.push_back(p.c_str());
        Result r(params.empty()?PQexec(conn.get(),query.c_str()):
            PQexecParams(conn.get(),query.c_str(),(int)values.size(),nullptr,values.data(),nullptr,nullptr,0),PQclear);
        if(!r||(PQresultStatus(r.get())!=PGRES_COMMAND_OK&&PQresultStatus(r.get())!=PGRES_TUPLES_OK))
            throw std::runtime_error("数据库读写失败，请核对迁移与权限");
        return r;
    }
};
#endif
Store::Store(fs::path root):dir(std::move(root)),pg(!env("CS_DATABASE_URL").empty()){
    if(pg&&fs::exists(dir/".restore-offline.json"))
        throw std::runtime_error("隔离恢复目录禁止连接数据库，请先清空 CS_DATABASE_URL");
    fs::create_directories(dir/"releases");
    fs::create_directories(dir/"private");
    if(pg){
#ifdef CS_POSTGRES
        Db{}.sql(read_file("db/migrations/001_snapshot.sql"));
        Db{}.sql(read_file("db/migrations/002_portfolio.sql"));
        Db{}.sql(read_file("db/migrations/003_saved_screens.sql"));
#else
        throw std::runtime_error("配置了数据库，请启用 CS_POSTGRES 构建");
#endif
    }
}
namespace {
// A release is immutable. Unchanged months, exchange rosters and groups of
// disclosures share files across releases. Only the small manifest and the
// current pointer are published after all their dependencies exist.
using std::string;
string write_part(const fs::path& parts,const json& records){
    const auto bytes=records.dump();
    const auto hash=sha256(bytes);
    const auto path=parts/(hash+".json");
    if(!fs::exists(path)||read_file(path)!=bytes)atomic_write(path,bytes);
    return hash;
}
json read_part(const fs::path& parts,const json& ref){
    const auto& hash=ref.get_ref<const string&>();
    if(hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=string::npos)
        throw std::runtime_error("发布分片编号无效");
    const auto bytes=read_file(parts/(hash+".json"));
    if(sha256(bytes)!=hash)throw std::runtime_error("发布分片校验失败");
    return json::parse(bytes);
}
bool disclosure(const string& key){
    return key=="filings"||key=="shares"||key=="earnings"||key=="financials"||
           key=="cash_notes"||key=="dividends"||key=="dividend_reviews";
}
json split_snapshot(const fs::path& parts,const Market& m,const string& source){
    json snapshot={{"layout","market-parts-v1"},{"source",source},{"updated_at",m.updated},
                   {"records",json::object()},{"quotes",json::object()}};
    auto& batch=snapshot["batch"]=json::object();
    for(const auto& [key,value]:m.data.items())
        if(key!="securities"&&key!="rosters")batch[key]=value;
    if(m.data.contains("rosters")){
        auto& refs=snapshot["rosters"]=json::object();
        for(const auto& [date,roster]:m.data.at("rosters").items())
            refs[date]=write_part(parts,roster);
    }
    // Retain the exact security order used by the original release digest.
    // Keep only iterators until one particular month's data is serialized.
    struct Slice {string code; json::const_iterator begin,end;};
    std::map<string,std::vector<Slice>> months;
    std::map<string,std::vector<const json*>> groups;
    auto& securities=batch["securities"]=json::array();
    for(const auto& company:m.data.at("securities")){
        const auto& code=company.at("code").get_ref<const string&>();
        groups[code.substr(0,4)].push_back(&company);
        json meta=json::object();
        for(const auto& [key,value]:company.items())
            if(key!="quotes"&&!disclosure(key))meta[key]=value;
        securities.push_back(std::move(meta));
        const auto& quotes=company.at("quotes");
        auto it=quotes.begin();
        while(it!=quotes.end()){
            const auto first=it;
            const auto month=it->at("date").get_ref<const string&>().substr(0,7);
            do{++it;}while(it!=quotes.end()&&it->at("date").get_ref<const string&>().starts_with(month));
            months[month].push_back({code,first,it});
        }
    }
    for(const auto& [prefix,group]:groups){
        auto records=json::object();
        for(const auto* company:group){
            auto& entry=records[company->at("code").get_ref<const string&>()];
            for(const auto& [key,value]:company->items())
                if(disclosure(key))entry[key]=value;
        }
        snapshot["records"][prefix]=write_part(parts,records);
    }
    for(const auto& [month,slices]:months){
        auto records=json::object();
        for(const auto& slice:slices){
            auto& quotes=records[slice.code]=json::array();
            for(auto it=slice.begin;it!=slice.end;++it)quotes.push_back(*it);
        }
        snapshot["quotes"][month]=write_part(parts,records);
    }
    return snapshot;
}
json restore_snapshot(const fs::path& parts,json& snapshot){
    auto batch=std::move(snapshot.at("batch"));
    if(!snapshot.contains("layout"))return batch; // V1.0 and pilot releases
    if(snapshot.at("layout")!="market-parts-v1")throw std::runtime_error("未知的发布格式");
    std::map<string,json*> companies;
    for(auto& company:batch.at("securities")){
        companies.emplace(company.at("code").get<string>(),&company);
        company["quotes"]=json::array();
    }
    if(snapshot.contains("rosters")){
        auto& rosters=batch["rosters"]=json::object();
        for(const auto& [date,hash]:snapshot.at("rosters").items())
            rosters[date]=read_part(parts,hash);
    }
    for(const auto& ref:snapshot.at("records")){
        auto records=read_part(parts,ref);
        for(auto& [code,fields]:records.items()){
            auto& company=*companies.at(code);
            for(auto& [key,value]:fields.items())company[key]=std::move(value);
        }
    }
    for(const auto& ref:snapshot.at("quotes")){
        auto monthly=read_part(parts,ref);
        for(auto& [code,rows]:monthly.items()){
            auto& quotes=companies.at(code)->at("quotes");
            for(auto& q:rows)quotes.push_back(std::move(q));
        }
    }
    return batch;
}
}
void Store::publish(const Market& m,const std::string& source)const{
#ifdef CS_POSTGRES
    if(pg){
        Db db;
        db.sql("BEGIN");
        db.sql("INSERT INTO cs.release(id,batch,source_dir) VALUES($1,$2::json,$3) ON CONFLICT DO NOTHING",
            {m.version,m.data.dump(),source});
        db.sql("INSERT INTO cs.active_release VALUES(1,$1,$2) ON CONFLICT(slot) DO UPDATE SET release_id=excluded.release_id,updated_cn=excluded.updated_cn",
            {m.version,m.updated});
        db.sql("COMMIT"); return;
    }
#endif
    auto file=dir/"releases"/(m.version+".json");
    if(!fs::exists(file)){
        if(m.data.value("universe","")=="sse_a")
            atomic_write(file,split_snapshot(file.parent_path()/"parts",m,source).dump());
        else
            atomic_write(file,json{{"batch",m.data},{"source",source},{"updated_at",m.updated}}.dump());
    }
    atomic_write(dir/"current.json",json{{"id",m.version},{"source",source},{"updated_at",m.updated}}.dump());
}
std::shared_ptr<Market> Store::load(std::string& source,const std::string& id)const{
    static const std::regex valid("[0-9a-f]{24}");
    if(!id.empty()&&!std::regex_match(id,valid))throw std::invalid_argument("发布编号错误");
    json batch;
    std::string when,version;
#ifdef CS_POSTGRES
    if(pg){
        auto r=id.empty()?Db{}.sql("SELECT batch,source_dir,updated_cn,id FROM cs.release JOIN cs.active_release ON id=release_id WHERE slot=1"):
            Db{}.sql("SELECT batch,source_dir,to_char(created_at AT TIME ZONE 'Asia/Shanghai','YYYY-MM-DD HH24:MI:SS'),id FROM cs.release WHERE id=$1",{id});
        if(!PQntuples(r.get()))return {};
        batch=json::parse(PQgetvalue(r.get(),0,0)); source=PQgetvalue(r.get(),0,1);
        when=PQgetvalue(r.get(),0,2);version=PQgetvalue(r.get(),0,3);
    }else
#endif
    {
        if(!fs::exists(dir/"current.json"))return {};
        auto current=json::parse(read_file(dir/"current.json"));
        version=id.empty()?current.at("id").get<std::string>():id;
        if(!std::regex_match(version,valid))throw std::runtime_error("发布指针无效");
        auto file=dir/"releases"/(version+".json");
        if(!fs::exists(file))throw std::invalid_argument("找不到发布记录");
        auto snapshot=json::parse(read_file(file));
        auto& meta=id.empty()?current:snapshot;
        source=meta.at("source");when=meta.at("updated_at");
        batch=restore_snapshot(file.parent_path()/"parts",snapshot);
    }
    auto m=std::make_shared<Market>(std::move(batch),when,"real");
    if(m->version!=version)throw std::runtime_error("发布版本与数据不一致");
    return m;
}
json Store::state()const{
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("SELECT state FROM cs.user_state WHERE owner_id='owner'");
        if(PQntuples(r.get()))return json::parse(PQgetvalue(r.get(),0,0));
        return json::object();
    }
#endif
    auto file=dir/"private"/"research.json";
    return fs::exists(file)?json::parse(read_file(file)):json::object();
}
void Store::save(const json& state)const{
#ifdef CS_POSTGRES
    if(pg){
        Db{}.sql("INSERT INTO cs.user_state(owner_id,state) VALUES('owner',$1::jsonb) ON CONFLICT(owner_id) DO UPDATE SET state=excluded.state,updated_at=now()",{state.dump()});
        return;
    }
#endif
    atomic_write(dir/"private"/"research.json",state.dump());
}

namespace {
fs::path portfolio_file(const fs::path& dir,const std::string& section){
    if(section!="watch"&&section!="ledger")throw std::invalid_argument("组合类别无效");
    return dir/"private"/("portfolio-"+section+".json");
}
}
json Store::portfolio(const std::string& section)const{
    auto file=portfolio_file(dir,section);
    json result={{"revision",0},{"data",json::object()}};
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("SELECT revision,payload FROM cs.portfolio WHERE owner_id='owner' AND section=$1",{section});
        if(PQntuples(r.get())){
            result["revision"]=std::stoll(PQgetvalue(r.get(),0,0));
            result["data"]=json::parse(PQgetvalue(r.get(),0,1));
        }
    }else
#endif
    if(fs::exists(file))result=json::parse(read_file(file));
    if(!result.at("data").is_object()||!result.at("revision").is_number_integer()||result.at("revision")<0)
        throw std::runtime_error("组合记录格式有误");
    return result;
}
void Store::save_portfolio(const std::string& section,long long revision,const json& data)const{
    auto file=portfolio_file(dir,section);
#ifdef CS_POSTGRES
    if(pg){
        auto result=Db{}.sql("INSERT INTO cs.portfolio(owner_id,section,revision,payload) "
            "VALUES('owner',$1,$2::bigint+1,$3::jsonb) ON CONFLICT(owner_id,section) "
            "DO UPDATE SET revision=EXCLUDED.revision,payload=EXCLUDED.payload,updated_at=now() "
            "WHERE cs.portfolio.revision=$2::bigint RETURNING revision",
            {section,std::to_string(revision),data.dump()});
        if(!PQntuples(result.get()))throw std::invalid_argument("组合记录已更新，请刷新后重试");
        return;
    }
#endif
    // The single local writer holds App::portfolio_mutex across read and commit.
    atomic_write(file,json{{"revision",revision+1},{"data",data}}.dump());
}

namespace {
fs::path screen_path(const fs::path& dir,const std::string& id){
    static const std::regex valid("[0-9a-f]{24}");
    if(!std::regex_match(id,valid))throw std::invalid_argument("选股记录编号无效");
    return dir/"private"/"screens"/(id+".jsonl");
}
}
json Store::saved_screens()const{
    json list=json::array();
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("SELECT summary FROM cs.saved_screen WHERE owner_id='owner'");
        for(int i=0;i<PQntuples(r.get());++i)list.push_back(json::parse(PQgetvalue(r.get(),i,0)));
    }else
#endif
    {
        // A small first line keeps listing independent of the number of stocks saved.
        const auto folder=dir/"private"/"screens";
        if(fs::exists(folder))for(const auto& file:fs::directory_iterator(folder)){
            if(file.path().extension()!=".jsonl")continue;
            std::ifstream input(file.path(),std::ios::binary);
            std::string header;
            if(!std::getline(input,header))throw std::runtime_error("历史选股摘要读取失败");
            list.push_back(json::parse(header));
        }
    }
    std::sort(list.begin(),list.end(),[](const json& a,const json& b){
        return a.at("created_at")!=b.at("created_at")?a.at("created_at")>b.at("created_at"):a.at("id")>b.at("id");
    });
    return {{"screens",std::move(list)}};
}
void Store::save_screen(const json& summary,const json& details)const{
    auto id=summary.at("id").get<std::string>();
    auto file=screen_path(dir,id);
#ifdef CS_POSTGRES
    if(pg){
        Db{}.sql("INSERT INTO cs.saved_screen(owner_id,id,release_id,summary,details) "
                 "VALUES('owner',$1,$2,$3::json,$4::json)",
                 {id,summary.at("release_id").get<std::string>(),summary.dump(),details.dump()});
        return;
    }
#endif
    atomic_write(file,summary.dump()+"\n"+details.dump()+"\n");
}
json Store::saved_screen(const std::string& id)const{
    auto file=screen_path(dir,id);
    json record;
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("SELECT summary,details FROM cs.saved_screen WHERE owner_id='owner' AND id=$1",{id});
        if(!PQntuples(r.get()))return nullptr;
        record=json::parse(PQgetvalue(r.get(),0,0));
        record.update(json::parse(PQgetvalue(r.get(),0,1)));
    }else
#endif
    {
        if(!fs::exists(file))return nullptr;
        auto bytes=read_file(file);
        auto split=bytes.find('\n');
        if(split==std::string::npos)throw std::runtime_error("历史选股记录不完整");
        record=json::parse(bytes.substr(0,split));
        record.update(json::parse(bytes.substr(split+1)));
    }
    return record;
}
bool Store::delete_screen(const std::string& id)const{
    auto file=screen_path(dir,id);
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("DELETE FROM cs.saved_screen WHERE owner_id='owner' AND id=$1 RETURNING id",{id});
        return PQntuples(r.get())!=0;
    }
#endif
    return fs::remove(file);
}

static fs::path plans_path(const fs::path& dir,const std::string& code){
    static const std::regex valid("6[0-9]{5}");
    if(!std::regex_match(code,valid))throw std::invalid_argument("请选择沪市 A 股证券");
    return dir/"private"/"valuations"/(code+".json");
}
json Store::plans(const std::string& code)const{
    const auto file=plans_path(dir,code);
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("SELECT versions FROM cs.valuation_history WHERE owner_id='owner' AND code=$1",{code});
        return PQntuples(r.get())?json::parse(PQgetvalue(r.get(),0,0)):json::array();
    }
#endif
    return fs::exists(file)?json::parse(read_file(file)):json::array();
}
void Store::save_plans(const std::string& code,const json& versions)const{
    const auto file=plans_path(dir,code);
#ifdef CS_POSTGRES
    if(pg){
        Db{}.sql("INSERT INTO cs.valuation_history(owner_id,code,versions) VALUES('owner',$1,$2::jsonb) "
                 "ON CONFLICT(owner_id,code) DO UPDATE SET versions=excluded.versions",{code,versions.dump()});
        return;
    }
#endif
    atomic_write(file,versions.dump());
}

namespace {
const std::regex note_id("[0-9a-f]{32}");
fs::path note_path(const fs::path& dir,const std::string& id){
    if(!std::regex_match(id,note_id))throw std::invalid_argument("笔记编号无效");
    return dir/"private"/"notes"/(id+".json");
}
}

json Store::note_summaries(bool include_drafts)const{
    auto list=json::array();
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("SELECT article - 'content' FROM cs.note WHERE $1::boolean OR article->>'status'='published'",
                         {include_drafts?"true":"false"});
        for(int i=0;i<PQntuples(r.get());++i)list.push_back(json::parse(PQgetvalue(r.get(),i,0)));
        return list;
    }
#endif
    const auto folder=dir/"private"/"notes";
    if(fs::exists(folder)){
        for(const auto& entry:fs::directory_iterator(folder)){
            auto file=entry.path();
            if(file.extension()!=".json"||!std::regex_match(file.stem().string(),note_id))continue;
            auto item=json::parse(read_file(file));
            if(!include_drafts&&item.at("status")!="published")continue;
            item.erase("content");
            list.push_back(std::move(item));
        }
    }
    return list;
}

json Store::note(const std::string& id)const{
    const auto file=note_path(dir,id);
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("SELECT article FROM cs.note WHERE id=$1",{id});
        return PQntuples(r.get())?json::parse(PQgetvalue(r.get(),0,0)):json(nullptr);
    }
#endif
    return fs::exists(file)?json::parse(read_file(file)):json(nullptr);
}

// The HTTP handler serializes file operations. Database writes also check the
// version in the same statement so a second process cannot replace newer text.
bool Store::write_note(const std::string& id,const json& article,int version)const{
    const auto file=note_path(dir,id);
#ifdef CS_POSTGRES
    if(pg){
        auto r=version==0?
            Db{}.sql("INSERT INTO cs.note(id,article) VALUES($1,$2::jsonb) ON CONFLICT DO NOTHING RETURNING id",{id,article.dump()}):
            Db{}.sql("UPDATE cs.note SET article=$2::jsonb WHERE id=$1 AND (article->>'version')::int=$3::int RETURNING id",
                     {id,article.dump(),std::to_string(version)});
        return PQntuples(r.get())==1;
    }
#endif
    if(version==0&&fs::exists(file))return false;
    atomic_write(file,article.dump());
    return true;
}

bool Store::delete_note(const std::string& id,int version)const{
    const auto file=note_path(dir,id);
#ifdef CS_POSTGRES
    if(pg){
        auto r=Db{}.sql("DELETE FROM cs.note WHERE id=$1 AND (article->>'version')::int=$2::int RETURNING id",
                         {id,std::to_string(version)});
        return PQntuples(r.get())==1;
    }
#else
    (void)version;
#endif
    return fs::remove(file);
}
}
