#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include "provider/models.h"

namespace plex {

struct ClientIdentity {
    std::string client_id;  // persistent random id
    std::string product = "Webzy";
    std::string version = WEBZY_BUILD_VERSION;
    std::string platform = "Linux";
    std::string device_name = "Webzy";
};

struct Pin { int64_t id = 0; std::string code; };

// A Plex Home member ("profile"). `protected_` = needs a 4-digit PIN to switch to.
struct HomeUser {
    std::string uuid, name, thumb;
    bool admin = false, guest = false, restricted = false, protected_ = false;
};

struct Connection { std::string uri; bool local = false, relay = false; };
struct ServerInfo {
    std::string name, client_identifier, access_token;
    bool owned = false;
    std::vector<Connection> connections;
};

// Compatibility names for existing Plex parsing and playback code.
using provider::Library;
using provider::MediaStream;
using provider::Chapter;
using provider::MediaPart;
using provider::MediaVersion;
using provider::Person;
using provider::PlaybackMarker;
using provider::PreplayTracks;
using provider::MediaItem;
using provider::Hub;
using provider::Page;

}  // namespace plex
