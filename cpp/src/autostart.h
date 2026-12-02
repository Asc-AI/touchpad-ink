#pragma once

#include "common.h"

namespace tpk {

std::wstring startup_command();
bool startup_enabled();
std::wstring startup_stored_command();
bool startup_enable();
bool startup_disable();
std::optional<bool> startup_toggle();
bool startup_refresh();

}  // namespace tpk
