#pragma once
#include "net/http.h"
#include "util/result.h"
#include <string>
#include <string_view>
namespace app {
// Official public release repository. Empty in a context disables checks.
inline constexpr std::string_view kUpdateRepository = "ComicoX/webzy";
inline constexpr std::string_view kUpdateAppId = "io.github.comicox.webzy";
struct UpdateRelease { std::string version, notes; bool available=false; };
struct UpdatePackage { std::string version, url, sha256; };
bool valid_update_repository(std::string_view repo);
util::Result<UpdateRelease> check_update(net::IHttpClient& http,std::string_view repo,std::string_view installed,std::string_view platform="webos");
util::Result<UpdatePackage> update_package(net::IHttpClient& http,std::string_view repo,std::string_view version, std::string_view platform = "webos");
}
