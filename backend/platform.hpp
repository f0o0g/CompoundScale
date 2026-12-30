#pragma once
#include <filesystem>
#include <string>

namespace cs {
namespace fs = std::filesystem;
// A persistent lock file, shared with the offline backup tool. The OS owns
// the lock, so even an interrupted process cannot leave a stale lock behind.
class InstanceLock {
#ifdef _WIN32
    void* handle;
#else
    int fd;
#endif
public:
    explicit InstanceLock(const fs::path& home);
    ~InstanceLock();
    InstanceLock(const InstanceLock&)=delete;
    InstanceLock& operator=(const InstanceLock&)=delete;
};
std::string sha256(const std::string&);
std::string random_token();
std::string read_file(const fs::path&);
void atomic_write(const fs::path&,const std::string&);
std::string env(const char* name, std::string fallback = {});
std::string now_cn();
}
