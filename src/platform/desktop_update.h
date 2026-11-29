#pragma once
#include "app/update.h"
namespace platform::desktop {
bool managed_install();
util::Result<bool> install_update(const app::UpdatePackage& package);
}
