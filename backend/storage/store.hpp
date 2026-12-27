#pragma once
#include "market.hpp"
#include <memory>
namespace cs {
struct Store {
    fs::path dir;
    bool pg;
    explicit Store(fs::path root);
    std::shared_ptr<Market> load(std::string& source, const std::string &id="") const;
    void publish(const Market& market,const std::string& source) const;
    json state() const;
    void save(const json& state) const;
    json plans(const std::string& code) const;
    void save_plans(const std::string& code,const json& versions) const;
    json saved_screens() const;
    json saved_screen(const std::string& id) const;
    void save_screen(const json& summary,const json& details) const;
    bool delete_screen(const std::string& id) const;
    json portfolio(const std::string& section) const;
    void save_portfolio(const std::string& section,long long revision,const json& data) const;
    json note_summaries(bool include_drafts) const;
    json note(const std::string& id) const;
    bool write_note(const std::string& id,const json& article,int version) const;
    bool delete_note(const std::string& id,int version) const;
};
}
