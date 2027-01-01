#pragma once

// hl.plugin.lumen_glass. Lua only, no Hyprland types: see tests/lua_test.cpp.
#include "core.hpp"

namespace lumen::glass {

struct Stat {
    enum class Kind : unsigned char { integer, boolean, text, real } kind{};
    u64 number{};
    std::string text{};
    double value{};
};
using Stats = std::vector<std::pair<const char*, Stat>>;

// The host's side of the calls. Implementations report through Result.
struct LuaHost : ControlV1 {
    Result (*setPalette)(void*, Palette&&) noexcept{};
    void (*setAttribution)(void*, bool) noexcept{};
    void (*setAdaptive)(void*, bool) noexcept{};
    void (*setShading)(void*, bool) noexcept{};
    void (*setGlassTint)(void*, double) noexcept{}; // 0 to 1
    void (*setToneSets)(void*, ToneSets&&) noexcept{};
    void (*setClearLayers)(void*, ClearLayers&&) noexcept{};
    void (*stats)(void*, Stats&){};
    Result (*setWindowRules)(void*, WindowRules&&) noexcept{};
};
extern LuaHost luaHost; // all null while the plugin is not running

namespace lua {
int set_palette(lua_State*);
int set_window_rules(lua_State*);
}

} // namespace lumen::glass
