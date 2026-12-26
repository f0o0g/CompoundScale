#pragma once
#include <filesystem>
#include <string>

namespace cs {
namespace fs = std::filesystem;
std::string sha256(const std::string&);
std::string random_token();
std::string read_file(const fs::path&);
void atomic_write(const fs::path&,const std::string&);
std::string env(const char* name, std::string fallback = {});
std::string now_cn();
}
