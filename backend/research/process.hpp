#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace cs::research_impl {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

#ifdef _WIN32
struct Handle {
    HANDLE h = nullptr;
    void reset() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); h = nullptr; }
    ~Handle() { reset(); }
};
#endif

// Only fixed switches, internal filenames and validated XLSX member names reach
// argv. No shell, no secrets on the command line, no extraction to the filesystem.
inline std::string tool(const fs::path& cwd, const std::string& name,
                        std::vector<std::string> args, size_t cap,
                        const std::string& input = {}) {
    const auto fail = std::runtime_error("本地工具不可用、超时或文件无法解析");
    if (input.size() > 512) throw fail;
    const auto deadline = Clock::now() + std::chrono::seconds(name == "curl" ? 85 : 20);
    std::string result;
    std::array<char, 32768> buf;
#ifdef _WIN32
    std::wstring cmd;
    if (name == "tar" || name == "curl") {
        wchar_t system[MAX_PATH]{};
        if (!GetSystemDirectoryW(system, MAX_PATH)) throw fail;
        cmd = (fs::path(system) / (name + ".exe")).wstring();
    } else if (auto local=fs::absolute(".var/tools/poppler-26.09.0/Library/bin/pdftotext.exe"); fs::is_regular_file(local)) {
        cmd=local.wstring();
    } else {
        wchar_t pdf[MAX_PATH]{};
        auto len = SearchPathW(nullptr,L"pdftotext.exe",nullptr,MAX_PATH,pdf,nullptr);
        if (!len || len >= MAX_PATH) throw fail;
        cmd = pdf;
    }
    const auto exe = cmd;
    cmd = L"\"" + cmd + L"\"";
    for (const auto& arg : args) {
        if (arg.find('"') != std::string::npos) throw fail;
        cmd += L" \"" + std::wstring(arg.begin(),arg.end()) + L"\"";
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    Handle in_r, in_w, out_r, out_w, err;
    if (!CreatePipe(&in_r.h,&in_w.h,&sa,1024) || !CreatePipe(&out_r.h,&out_w.h,&sa,65536)
        || !SetHandleInformation(in_w.h,HANDLE_FLAG_INHERIT,0)
        || !SetHandleInformation(out_r.h,HANDLE_FLAG_INHERIT,0)) throw fail;
    DWORD n = 0;
    if (!input.empty() && (!WriteFile(in_w.h,input.data(),DWORD(input.size()),&n,nullptr)
                             || n != input.size())) throw fail;
    in_w.reset();
    err.h = CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_WRITE|FILE_SHARE_READ,&sa,OPEN_EXISTING,0,nullptr);
    STARTUPINFOW si{};
    si.cb=sizeof(si); si.dwFlags=STARTF_USESTDHANDLES;
    si.hStdInput=in_r.h; si.hStdOutput=out_w.h; si.hStdError=err.h;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,
                        nullptr,cwd.c_str(),&si,&pi)) throw fail;
    Handle process{pi.hProcess}, thread{pi.hThread};
    out_w.reset(); in_r.reset();
    for (;;) {
        if (Clock::now() >= deadline || result.size()>cap) {
            TerminateProcess(process.h,1);
            WaitForSingleObject(process.h,2000);
            throw fail;
        }
        DWORD avail=0;
        if (PeekNamedPipe(out_r.h,nullptr,0,nullptr,&avail,nullptr) && avail) {
            if (!ReadFile(out_r.h,buf.data(),std::min<DWORD>(avail,DWORD(buf.size())),&n,nullptr)) throw fail;
            result.append(buf.data(),n);
        } else if (WaitForSingleObject(process.h,5)==WAIT_OBJECT_0) {
            if (PeekNamedPipe(out_r.h,nullptr,0,nullptr,&avail,nullptr) && avail) continue;
            DWORD code;
            if (!GetExitCodeProcess(process.h,&code) || code!=0) throw fail;
            break;
        }
    }
#else
    const std::string exe = "/usr/bin/" + (name=="tar" ? "bsdtar" : name);
    std::vector<char*> argv{const_cast<char*>(exe.c_str())};
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    int in[2],out[2];
    if (pipe2(in,O_CLOEXEC)) throw fail;
    if (pipe2(out,O_CLOEXEC)) { close(in[0]); close(in[1]); throw fail; }
    bool wrote = input.empty() || write(in[1],input.data(),input.size()) == ssize_t(input.size());
    close(in[1]);
    pid_t pid=wrote ? fork() : -1;
    if (!pid) {
        int err=open("/dev/null",O_WRONLY);
        if (chdir(cwd.c_str()) || dup2(in[0],0)<0 || dup2(out[1],1)<0 || dup2(err,2)<0) _exit(127);
        char locale[]="LANG=C.UTF-8";
        char* env[]{locale,nullptr};
        execve(exe.c_str(),argv.data(),env);
        _exit(127);
    }
    close(in[0]); close(out[1]);
    if (pid<0) {close(out[0]); throw fail;}
    int status=0;
    bool eof=false;
    while (Clock::now()<deadline && result.size()<=cap) {
        pollfd pfd{out[0],POLLIN,0};
        int ready=poll(&pfd,1,200);
        if (!ready || (ready<0 && errno==EINTR)) continue;
        if (ready<0) break;
        auto n=read(out[0],buf.data(),buf.size());
        if (n<=0) {eof=(n==0); break;}
        result.append(buf.data(),size_t(n));
    }
    close(out[0]);
    if (!eof) kill(pid,SIGKILL);
    while (waitpid(pid,&status,0)<0) if (errno!=EINTR) throw fail;
    if (!eof || !WIFEXITED(status) || WEXITSTATUS(status)) throw fail;
#endif
    return result;
}
}
