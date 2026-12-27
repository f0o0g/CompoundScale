#pragma once
#include "platform.hpp"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
namespace cs {
using json = nlohmann::json;
struct Market {
    json data;
    std::vector<std::string> dates;
    std::string version,updated,mode;
    explicit Market(json batch, std::string updated_at, std::string kind);
    bool member(const json& company,const std::string& day) const;
    json coverage(std::string start,std::string end) const;
    json screens(const std::string& date, bool annual, bool whole, bool index) const;
    json history(const std::string& code,const std::string& date,bool whole) const;
    json evidence(const std::string& id) const;
};
json import_batch(const fs::path& dir);
json valuation(const json &company,const std::string &date,bool annual,bool whole);
json percentiles(const json& history,const std::string& day);
json financial_history(const json& company,const std::string& day);
json financial_summary(const json& company,const std::string& day);
bool visible(const std::string& pub, const std::string &date);
std::string publication_key(std::string pub);
bool priced_quote(const json& quote);
bool valid_date(const std::string& date);
}
