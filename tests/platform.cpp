#include "platform.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace fs=std::filesystem;
int main() try {
    const auto dir=fs::temp_directory_path()/("cs-io-"+cs::random_token().substr(0,16));
    if(!fs::create_directory(dir))throw std::runtime_error("temporary directory already exists");
    struct Scratch {
        fs::path dir;
        ~Scratch(){std::error_code ignored;fs::remove_all(dir,ignored);}
    } cleanup{dir};
    const auto path=dir/"job.json";
    cs::atomic_write(path,"original");
#ifdef _WIN32
    // An open Windows reader blocks replacement until it closes.
    std::ifstream reader(path);
    if(!reader)throw std::runtime_error("unable to open published file");
    std::jthread release([&]{
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        reader.close();
    });
#endif
    cs::atomic_write(path,"updated");
    if(cs::read_file(path)!="updated")throw std::runtime_error("unable to publish after temporary contention");
#ifdef _WIN32
    std::ifstream held(path);
    if(!held)throw std::runtime_error("unable to hold published file");
    bool failed=false;
    try{cs::atomic_write(path,"unpublished");}catch(const std::runtime_error&){failed=true;}
    if(!failed||cs::read_file(path)!="updated")throw std::runtime_error("lost published file on failure");
    for(const auto& entry:fs::directory_iterator(dir))
        if(entry.path()!=path)throw std::runtime_error("temporary file left behind");
#endif
    const auto home=dir/u8"本地 实例";
    {
        cs::InstanceLock owner(home);
        cs::InstanceLock independent(dir/"another");
        bool blocked=false;
        try{cs::InstanceLock duplicate(home);}
        catch(const std::runtime_error& e){blocked=std::string(e.what()).find("实例正在运行")!=std::string::npos;}
        if(!blocked)throw std::runtime_error("duplicate instance was not blocked");
    }
    cs::InstanceLock reopened(home);
    return 0;
} catch(const std::exception& e){
    std::cerr<<e.what()<<"\n";
    return 1;
}
