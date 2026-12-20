#pragma once

#include "types.hpp"

namespace monolith {

constexpr const char* CONFIG_DIR  = "sdmc:/monolith";
constexpr const char* CONFIG_PATH = "sdmc:/monolith/config.json";
constexpr const char* ART_DIR     = "sdmc:/monolith/art";
constexpr const char* META_DIR    = "sdmc:/monolith/meta";

AppConfig loadConfig();
bool saveConfig(const AppConfig& cfg);

} // namespace monolith
