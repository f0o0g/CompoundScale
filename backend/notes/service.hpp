#pragma once
#include "storage/store.hpp"

namespace cs {
inline bool can_manage_notes(const std::string& user){return user=="owner";}
struct NoteResponse {
    int status;
    json body;
};
NoteResponse notes(const Store& store,const std::string& user,bool admin,
                   const std::string& method,const std::string& id,const json& input);
}
