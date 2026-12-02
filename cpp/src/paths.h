#pragma once

#include "common.h"

namespace tpk {

std::wstring app_dir();
std::wstring data_dir();
void ensure_data_dir();

}  // namespace tpk
