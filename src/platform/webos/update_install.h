#pragma once
#include "app/update.h"
namespace platform::webos {
// Requests installation with the TV's existing developer installer permissions.
// A successful result is a handoff, NOT proof that the new package installed.
util::Result<bool> install_update(const app::UpdatePackage& package);
}
