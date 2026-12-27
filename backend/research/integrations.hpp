#pragma once
#include "platform.hpp"
#include <nlohmann/json.hpp>
#include <functional>

namespace cs {
struct Credentials {
    std::string key,source,revision;
    bool enabled{};
};
Credentials credentials(const fs::path& dir,const std::string& provider);
// Only for testing the fixed-host HTTP boundary offline.
using ProviderCall=std::function<nlohmann::json(const std::string& api,const nlohmann::json& payload)>;
nlohmann::json integrations(const fs::path& dir,const nlohmann::json& body,const ProviderCall& call={});
nlohmann::json tushare_lookup(const fs::path& dir,const std::string& code,const std::string& day,
                              const std::string& period,const ProviderCall& call={});
}
