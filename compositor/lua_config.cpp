#include "lua_config.hpp"

#include <lua.hpp>

#include <cmath>

// Calls return true, or nil and a message. Nothing here raises a Lua error:
// longjmp would skip C++ destructors, and a config typo must not stop the
// rest of the user's config.
namespace lumen::glass {

LuaHost luaHost;

namespace {

using Error = std::string;

int refuse(lua_State* L, const std::string& message) {
    lua_pushnil(L);
    lua_pushlstring(L, message.data(), message.size());
    return 2;
}

const char* text(Result r) {
    switch (r) {
        case Result::ok: return "ok";
        case Result::stale: return "stale";
        case Result::invalid: return "invalid";
        case Result::unavailable: return "unavailable";
        case Result::overBudget: return "over budget";
    }
    return "unknown";
}

struct Pop { // balances the stack on every path
    lua_State* L;
    int top;
    explicit Pop(lua_State* state) : L(state), top(lua_gettop(state)) {}
    ~Pop() { lua_settop(L, top); }
};

// Raw access only: metamethods could raise.
int field(lua_State* L, int table, const char* name) {
    lua_pushstring(L, name);
    return lua_rawget(L, lua_absindex(L, table));
}

bool number(lua_State* L, int index, float& out) {
    if (lua_type(L, index) != LUA_TNUMBER)
        return false;
    const auto v = static_cast<double>(lua_tonumber(L, index));
    out = static_cast<float>(v);
    return std::isfinite(v);
}

std::optional<std::string> string(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TSTRING)
        return std::nullopt;
    std::size_t size = 0;
    const char* s = lua_tolstring(L, index, &size);
    return std::string(s, size);
}

bool tone(lua_State* L, int palette, const char* mode, Tone& out, Error& error) {
    const Pop pop(L);
    if (field(L, palette, mode) != LUA_TTABLE) {
        error = std::string(mode) + " must be a table";
        return false;
    }
    const int t = lua_gettop(L);
    const auto fail = [&](const char* what) {
        error = std::string(mode) + "." + what;
        return false;
    };
    for (const auto& [name, color] : {std::pair{"surfaceContainer", &out.container}, {"rim", &out.rim}, {"caustic", &out.caustic}}) {
        field(L, t, name);
        const auto hex = string(L, -1);
        if (!hex || !parseHex(*hex, *color))
            return fail((std::string(name) + " must be \"#rrggbb\"").c_str());
    }
    if (field(L, t, "sigma") != LUA_TTABLE)
        return fail("sigma must hold three numbers");
    const int sigma = lua_gettop(L);
    for (int i = 0; i < 3; ++i) {
        lua_rawgeti(L, sigma, i + 1);
        if (!number(L, -1, out.sigma[static_cast<std::size_t>(i)]))
            return fail("sigma must hold three numbers");
    }
    field(L, t, "guard");
    return number(L, -1, out.guard) || fail("guard must be a number");
}

// Accepts the published palette snapshot as it is. Other roles are ignored.
bool palette(lua_State* L, int index, Palette& out, Error& error) {
    const Pop pop(L);
    const int t = lua_absindex(L, index);
    if (lua_type(L, t) != LUA_TTABLE) {
        error = "expected a palette table";
        return false;
    }
    field(L, t, "revision");
    const auto revision = string(L, -1);
    if (!revision) {
        error = "revision must be a string";
        return false;
    }
    out.revision = *revision;
    if (field(L, t, "mode") != LUA_TNIL) {
        const auto mode = string(L, -1);
        if (!mode || (*mode != "light" && *mode != "dark")) {
            error = "mode must be \"light\" or \"dark\"";
            return false;
        }
        out.isLight = *mode == "light";
    }
    if (!tone(L, t, "light", out.light, error) || !tone(L, t, "dark", out.dark, error))
        return false;
    if (const char* reason = invalidReason(out)) {
        error = reason;
        return false;
    }
    return true;
}

// ---- window rules --------------------------------------------------------

template <class T>
using Names = std::initializer_list<std::pair<const char*, T>>;

template <class T>
bool oneOf(lua_State* L, int index, Names<T> names, T& out) {
    const auto word = string(L, index);
    for (const auto& [name, value] : names)
        if (word && *word == name) {
            out = value;
            return true;
        }
    return false;
}

// Every entry of a plain list 1..n, and nothing else in the table. `each` leaves the stack as it was.
template <class Fn>
bool list(lua_State* L, int index, std::size_t most, const char* what, Error& error, Fn&& each) {
    const Pop pop(L);
    const int t = lua_absindex(L, index);
    if (lua_type(L, t) != LUA_TTABLE) {
        error = std::string(what) + " must be a list";
        return false;
    }
    const std::size_t count = lua_rawlen(L, t);
    std::size_t entries = 0;
    lua_pushnil(L);
    while (lua_next(L, t)) {
        ++entries;
        lua_pop(L, 1);
    }
    if (entries != count) {
        error = std::string(what) + " must be a list";
        return false;
    }
    if (count > most) {
        error = std::string(what) + " may have at most " + std::to_string(most) + " entries";
        return false;
    }
    for (std::size_t i = 1; i <= count; ++i) {
        lua_rawgeti(L, t, static_cast<lua_Integer>(i));
        if (!each(lua_gettop(L), i)) {
            error = std::string(what) + "[" + std::to_string(i) + "]: " + error;
            return false;
        }
        lua_pop(L, 1);
    }
    return true;
}

bool region(lua_State* L, int t, WindowRegion& out, Error& error) {
    const Pop pop(L);
    if (lua_type(L, t) != LUA_TTABLE) {
        error = "must be a table";
        return false;
    }
    bool edge = false, size = false;
    lua_pushnil(L);
    while (lua_next(L, t)) {
        const auto key = lua_type(L, -2) == LUA_TSTRING ? *string(L, -2) : std::string("(not a string)");
        bool ok = true;
        const char* want = "must be a number";
        if (key == "edge") {
            ok = edge = oneOf<Edge>(L, -1, {{"top", Edge::top}, {"left", Edge::left}, {"bottom", Edge::bottom}, {"right", Edge::right}}, out.edge);
            want = "must be \"top\", \"left\", \"bottom\" or \"right\"";
        } else if (key == "profile") {
            ok = oneOf<Profile>(L, -1, {{"clear_liquid", Profile::clearLiquid}, {"balanced_optical", Profile::balancedOptical}, {"focused_sheet", Profile::focusedSheet}}, out.profile);
            want = "must be \"clear_liquid\", \"balanced_optical\" or \"focused_sheet\"";
        } else if (key == "mode") {
            ok = oneOf<AccentMode>(L, -1, {{"chroma_key", AccentMode::chromaKey}, {"alpha", AccentMode::alpha}}, out.mode);
            want = "must be \"chroma_key\" or \"alpha\"";
        } else if (key == "size")
            ok = size = number(L, -1, out.size);
        else if (key == "inset")
            ok = number(L, -1, out.inset);
        else if (key == "radius")
            ok = number(L, -1, out.radius);
        else if (key == "tolerance")
            ok = number(L, -1, out.tolerance);
        else if (key == "strength")
            ok = number(L, -1, out.strength);
        else {
            ok = false;
            want = "is not a known key";
        }
        if (!ok) {
            error = key + " " + want;
            return false;
        }
        lua_pop(L, 1);
    }
    if (!edge || !size) {
        error = edge ? "size is missing" : "edge is missing";
        return false;
    }
    if (const char* reason = invalidReason(out)) {
        error = reason;
        return false;
    }
    return true;
}

bool rule(lua_State* L, int t, WindowRule& out, Error& error) {
    const Pop pop(L);
    if (lua_type(L, t) != LUA_TTABLE) {
        error = "must be a table";
        return false;
    }
    lua_pushnil(L);
    while (lua_next(L, t)) {
        const auto key = lua_type(L, -2) == LUA_TSTRING ? *string(L, -2) : std::string("(not a string)");
        if (key == "match") {
            const auto pattern = string(L, -1);
            out.match = pattern.value_or("");
            if (!pattern || !out.compile()) {
                error = pattern ? "match is not a valid regular expression: " + *pattern : "match must be a string";
                return false;
            }
        } else if (key == "regions") {
            if (!list(L, -1, maxRegions, "regions", error, [&](int at, std::size_t) { return region(L, at, out.regions.emplace_back(), error); }))
                return false;
        } else if (key == "exclude_fullscreen" && lua_type(L, -1) == LUA_TBOOLEAN)
            out.excludeFullscreen = lua_toboolean(L, -1);
        else {
            error = "unknown key or wrong type: " + key;
            return false;
        }
        lua_pop(L, 1);
    }
    if (out.match.empty() || out.regions.empty()) {
        error = out.match.empty() ? "match is missing" : "regions is missing or empty";
        return false;
    }
    return true;
}

struct Request {
    OptionsV1 options;
    bool attribution{true};
    bool adaptive{true}; // glass follows what is behind it, not the theme
    bool shade{true};    // over the wallpaper, as it asks for
    ToneSets sets;       // who follows whom
    ClearLayers clearLayers; // layers that use Clear-leaning glass
    double tint{standardTint};
    bool tintOnly{}; // a slider moves: everything else stays as it is
    std::optional<Palette> colors;
};

bool request(lua_State* L, Request& out, Error& error) {
    const Pop pop(L);
    if (lua_gettop(L) != 1 || lua_type(L, 1) != LUA_TTABLE) {
        error = "expected one table";
        return false;
    }
    bool tint = false, others = false;
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        const auto key = lua_type(L, -2) == LUA_TSTRING ? *string(L, -2) : std::string("(not a string)");
        const int type = lua_type(L, -1);
        if (key == "enabled" && type == LUA_TBOOLEAN)
            out.options.enabled = static_cast<u32>(lua_toboolean(L, -1));
        else if (key == "budget_mib" && lua_isinteger(L, -1) && lua_tointeger(L, -1) >= 0 && lua_tointeger(L, -1) <= 1024)
            out.options.budgetMiB = static_cast<u32>(lua_tointeger(L, -1));
        else if (key == "attribution" && type == LUA_TBOOLEAN)
            out.attribution = lua_toboolean(L, -1);
        else if (key == "adaptive" && type == LUA_TBOOLEAN)
            out.adaptive = lua_toboolean(L, -1);
        else if (key == "wallpaper_shade" && type == LUA_TBOOLEAN)
            out.shade = lua_toboolean(L, -1);
        else if (key == "glass_tint" && type == LUA_TNUMBER) {
            out.tint = lua_tonumber(L, -1);
            if (!validTint(out.tint)) {
                error = "glass_tint must lie in 0..1";
                return false;
            }
        }
        else if (key == "tone_follows" && type == LUA_TTABLE) {
            const Pop inner(L);
            lua_pushnil(L);
            while (lua_next(L, -2)) {
                const auto who = lua_type(L, -2) == LUA_TSTRING ? string(L, -2) : std::nullopt, whom = string(L, -1);
                if (!who || !whom || who->empty() || whom->empty() || *who == *whom || who->size() > 64 || whom->size() > 64 || out.sets.size() == 16) {
                    error = "tone_follows: must have up to 16 entries like [\"os-tray-menu\"] = \"os-bar\"";
                    return false;
                }
                out.sets.emplace(*who, *whom);
                lua_pop(L, 1);
            }
        }
        else if (key == "clear_layers" && type == LUA_TTABLE) {
            const Pop inner(L);
            lua_pushnil(L);
            while (lua_next(L, -2)) {
                const auto name = string(L, -1);
                if (!lua_isinteger(L, -2) || !name || name->empty() || name->size() > 64 || out.clearLayers.size() == 16) {
                    error = "clear_layers: must be a list of up to 16 non-empty layer namespaces";
                    return false;
                }
                out.clearLayers.push_back(*name);
                lua_pop(L, 1);
            }
        }
        else if (key == "palette") {
            if (!palette(L, -1, out.colors.emplace(), error)) {
                error = "palette: " + error;
                return false;
            }
        } else {
            error = "unknown key or wrong type: " + key;
            return false;
        }
        (key == "glass_tint" ? tint : others) = true;
        lua_pop(L, 1);
    }
    out.tintOnly = tint && !others;
    if (const char* reason = invalidReason(out.options)) {
        error = reason;
        return false;
    }
    return true;
}

} // namespace

int lua::configure(lua_State* L) {
    Request r;
    Error error;
    if (!request(L, r, error))
        return refuse(L, "configure: " + error);
    if (!luaHost.configure)
        return refuse(L, "configure: plugin is not running");
    if (r.tintOnly) {
        luaHost.setGlassTint(luaHost.instance, r.tint);
        lua_pushboolean(L, 1);
        return 1;
    }
    if (r.colors)
        if (const auto result = luaHost.setPalette(luaHost.instance, std::move(*r.colors)); result != Result::ok)
            return refuse(L, std::string("configure: palette ") + text(result));
    luaHost.setAttribution(luaHost.instance, r.attribution);
    luaHost.setAdaptive(luaHost.instance, r.adaptive);
    luaHost.setShading(luaHost.instance, r.shade);
    luaHost.setToneSets(luaHost.instance, std::move(r.sets));
    if (luaHost.setClearLayers)
        luaHost.setClearLayers(luaHost.instance, std::move(r.clearLayers));
    luaHost.setGlassTint(luaHost.instance, r.tint);
    const auto result = static_cast<Result>(luaHost.configure(luaHost.instance, &r.options));
    if (result != Result::ok)
        return refuse(L, std::string("configure: ") + text(result));
    lua_pushboolean(L, 1);
    return 1;
}

int lua::set_palette(lua_State* L) {
    Palette p;
    Error error;
    if (!palette(L, 1, p, error))
        return refuse(L, "set_palette: " + error);
    if (!luaHost.setPalette)
        return refuse(L, "set_palette: plugin is not running");
    if (const auto result = luaHost.setPalette(luaHost.instance, std::move(p)); result != Result::ok)
        return refuse(L, std::string("set_palette: ") + text(result));
    lua_pushboolean(L, 1);
    return 1;
}

// All of the new list or nothing of it. An empty one takes every accent away.
int lua::set_window_rules(lua_State* L) {
    WindowRules rules;
    Error error;
    if (lua_gettop(L) != 1)
        return refuse(L, "set_window_rules: expected one list");
    if (!list(L, 1, maxRules, "rules", error, [&](int at, std::size_t) { return rule(L, at, rules.emplace_back(), error); }))
        return refuse(L, "set_window_rules: " + error);
    if (!luaHost.setWindowRules)
        return refuse(L, "set_window_rules: plugin is not running");
    if (const auto result = luaHost.setWindowRules(luaHost.instance, std::move(rules)); result != Result::ok)
        return refuse(L, std::string("set_window_rules: ") + text(result));
    lua_pushboolean(L, 1);
    return 1;
}

int lua::ready(lua_State* L) {
    lua_pushboolean(L, luaHost.ready && luaHost.ready(luaHost.instance));
    return 1;
}

int lua::stats(lua_State* L) {
    Stats values;
    if (luaHost.stats)
        luaHost.stats(luaHost.instance, values);
    lua_createtable(L, 0, static_cast<int>(values.size()));
    for (const auto& [name, value] : values) {
        switch (value.kind) {
            case Stat::Kind::integer: lua_pushinteger(L, static_cast<lua_Integer>(value.number)); break;
            case Stat::Kind::boolean: lua_pushboolean(L, value.number != 0); break;
            case Stat::Kind::text: lua_pushlstring(L, value.text.data(), value.text.size()); break;
            case Stat::Kind::real: lua_pushnumber(L, value.value); break;
        }
        lua_setfield(L, -2, name);
    }
    return 1;
}

} // namespace lumen::glass
