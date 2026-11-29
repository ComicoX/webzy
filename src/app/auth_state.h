#pragma once
#include <random>
#include <string>

#include "app/storage.h"
#include "util/json.h"

namespace app {

// Persistent account state. The token is never logged or hardcoded; it lives only in Storage.
struct AuthState {
    std::string client_id;
    std::string token;          // token in use: the active profile's
    std::string account_token;  // the signing-in account's token; needed to switch profiles
    std::string server_id;
    std::string profile_uuid, profile_name;
};

inline std::string random_client_id() {
    std::random_device rd;
    static const char* hex = "0123456789abcdef";
    std::string s;
    for (int i = 0; i < 32; ++i) s.push_back(hex[rd() & 15]);
    return s;
}

inline AuthState load_auth(Storage& st) {
    AuthState a;
    if (auto txt = st.read("auth.json"))
        if (auto j = util::parse_json(*txt)) {
            a.client_id = j->get("clientId").as_string();
            a.token = j->get("token").as_string();
            a.account_token = j->get("accountToken").as_string();
            a.profile_uuid = j->get("profileUuid").as_string();
            a.profile_name = j->get("profileName").as_string();
            a.server_id = j->get("serverId").as_string();
        }
    if (a.account_token.empty()) a.account_token = a.token;  // files from before profiles existed
    return a;
}

inline void save_auth(Storage& st, AuthState& a) {
    if (a.client_id.empty()) a.client_id = random_client_id();
    util::Json j = util::Json::object();
    j.set("clientId", util::Json::string(a.client_id));
    j.set("token", util::Json::string(a.token));
    j.set("serverId", util::Json::string(a.server_id));
    j.set("accountToken", util::Json::string(a.account_token));
    j.set("profileUuid", util::Json::string(a.profile_uuid));
    j.set("profileName", util::Json::string(a.profile_name));
    st.write("auth.json", j.dump());
}

}  // namespace app
