#include "storage/store.hpp"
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
    fs::create_directories(dir/"releases");
    fs::create_directories(dir/"private");
    if(pg){
#ifdef CS_POSTGRES
        Db{}.sql(read_file("db/migrations/001_snapshot.sql"));
        Db{}.sql(read_file("db/migrations/002_portfolio.sql"));
#else
        throw std::runtime_error("配置了数据库，请启用 CS_POSTGRES 构建");
#endif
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
        // Serialize the large batch directly. A JSON initializer containing
        // m.data would copy the entire market tree before serializing it.
        auto snapshot=m.data.dump();
        snapshot.insert(0,"{\"batch\":");
        snapshot+=",\"source\":"+json(source).dump()+",\"updated_at\":"+json(m.updated).dump()+"}";
        atomic_write(file,snapshot);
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
        source=meta.at("source");when=meta.at("updated_at");batch=std::move(snapshot.at("batch"));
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
