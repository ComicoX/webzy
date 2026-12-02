#pragma once
#include "emby/auth.h"
#include "watch_together/plex_resolver.h"
namespace watch_together {
// Work only against the active, authenticated Emby catalog. Use OWP's shared
// identifiers and duration matcher; same-server hints are not credentials.
util::Result<std::vector<Copy>> resolve_emby(provider::Catalog&,const owp::Media&,Cancelled={});
std::optional<owp::Media> describe_emby(provider::Catalog&,const Copy&,Cancelled={});
Copy emby_copy(const emby::DirectPlayback&);
}
