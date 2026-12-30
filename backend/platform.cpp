#include "platform.hpp"
#include <vector>
#include <chrono>
#include <cerrno>
#include <fstream>
#include <ctime>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <thread>
#else
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cs {
InstanceLock::InstanceLock(const fs::path& home){
    constexpr auto busy="实例正在运行或备份中，请先停止同一实例的其他服务或等待备份完成";
    constexpr auto inaccessible="无法锁定实例目录，请检查 .instance.lock 文件类型和读写权限";
    fs::create_directories(home);
    const auto file=home/".instance.lock";
#ifdef _WIN32
    // Match Python's msvcrt.locking at offset zero, including on an empty file.
    handle=CreateFileW(file.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                       nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(handle==INVALID_HANDLE_VALUE)
        throw std::runtime_error(GetLastError()==ERROR_SHARING_VIOLATION?busy:inaccessible);
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(handle,&info)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)){
        CloseHandle(handle);
        throw std::runtime_error(inaccessible);
    }
    OVERLAPPED offset{};
    if(!LockFileEx(handle,LOCKFILE_EXCLUSIVE_LOCK|LOCKFILE_FAIL_IMMEDIATELY,0,1,0,&offset)){
        const auto error=GetLastError();
        CloseHandle(handle);
        throw std::runtime_error(error==ERROR_LOCK_VIOLATION?busy:inaccessible);
    }
#else
    fd=::open(file.c_str(),O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
    if(fd<0)throw std::runtime_error(inaccessible);
    struct stat info{};
    if(::fstat(fd,&info)!=0||!S_ISREG(info.st_mode)){
        ::close(fd);
        throw std::runtime_error(inaccessible);
    }
    if(::flock(fd,LOCK_EX|LOCK_NB)!=0){
        const auto error=errno;
        ::close(fd);
        throw std::runtime_error(error==EWOULDBLOCK?busy:inaccessible);
    }
#endif
}
InstanceLock::~InstanceLock(){
    // Do not unlink. A second process may already have opened the same inode.
#ifdef _WIN32
    OVERLAPPED offset{};
    UnlockFileEx(handle,0,1,0,&offset);
    CloseHandle(handle);
#else
    ::close(fd);
#endif
}
std::string env(const char* name, std::string fallback) {
    auto p = std::getenv(name);
    return p && *p ? p : fallback;
}
std::string now_cn() {
    using namespace std::chrono;
    std::time_t time = system_clock::to_time_t(system_clock::now()+hours(8));
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm,&time);
#else
    gmtime_r(&time,&tm);
#endif
    char buf[32]{};
    std::strftime(buf,sizeof(buf),"%Y-%m-%d %H:%M:%S",&tm);
    return buf;
}
static std::string hex(const unsigned char *b, size_t len) {
    const char *digits="0123456789abcdef";
    std::string text; text.reserve(len*2);
    for(size_t i=0;i<len;++i) {
        text += digits[b[i]>>4]; text += digits[b[i]&15];
    }
    return text;
}
std::string sha256(const std::string& input) {
    unsigned char digest[32]{};
#ifdef _WIN32
    BCRYPT_ALG_HANDLE h{};
    if (BCryptOpenAlgorithmProvider(&h,BCRYPT_SHA256_ALGORITHM,nullptr,0)!=0)
        throw std::runtime_error("无法初始化 SHA-256");
    auto status=BCryptHash(h,nullptr,0,(PUCHAR)input.data(),(ULONG)input.size(),digest,32);
    BCryptCloseAlgorithmProvider(h,0);
    if(status!=0) throw std::runtime_error("无法校验文件");
#else
    if (EVP_Digest(input.data(),input.size(),digest,nullptr,EVP_sha256(),nullptr)!=1)
        throw std::runtime_error("无法校验文件");
#endif
    return hex(digest,32);
}
std::string random_token() {
    unsigned char bytes[32];
#ifdef _WIN32
    if(BCryptGenRandom(nullptr,bytes,sizeof(bytes),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
#else
    if(RAND_bytes(bytes,sizeof(bytes))!=1)
#endif
        throw std::runtime_error("系统随机源不可用");
    return hex(bytes,sizeof(bytes));
}
std::string read_file(const fs::path &p) {
    std::ifstream file(p,std::ios::binary);
    if(!file) throw std::runtime_error("无法打开文件 "+p.filename().string());
    std::string bytes((std::istreambuf_iterator<char>(file)),{});
    if(file.bad()) throw std::runtime_error("文件读取失败");
    return bytes;
}
void atomic_write(const fs::path &p,const std::string &s) {
    fs::create_directories(p.parent_path());
    auto tmp=p;
    tmp+="."+random_token().substr(0,16)+".tmp";
    try {
        std::ofstream out(tmp,std::ios::binary);
        out.write(s.data(),s.size());
        out.close();
        if(!out) throw std::runtime_error("存储写入失败");
#ifdef _WIN32
        // Short-lived readers can deny renaming either file. Retry the same
        // atomic operation, never truncate or delete the published file.
        for(int delay=5;!MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);delay*=2){
            const auto error=GetLastError();
            if(delay>320||(error!=ERROR_SHARING_VIOLATION&&error!=ERROR_LOCK_VIOLATION&&error!=ERROR_ACCESS_DENIED))
                throw std::runtime_error("无法原子发布 "+p.filename().string()+"，Windows 错误 "+std::to_string(error));
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }
#else
        fs::rename(tmp,p);
#endif
    } catch(...) {
        std::error_code ignored;
        fs::remove(tmp,ignored);
        throw;
    }
}
}
