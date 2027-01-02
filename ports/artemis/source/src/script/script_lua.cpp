#include "script_internal.hpp"
#include "script_compat.hpp"
#include "../host/png_metadata.hpp"
#include "../host/wall_clock.hpp"
#include <emscripten/emscripten.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace artemis {
namespace script_detail {

namespace {

ScriptImpl* implFromLua(lua_State* L) {
    void* ud = lua_touserdata(L, 1);
    if (ud) {
        if (lua_getmetatable(L, 1)) {
            luaL_getmetatable(L, "artemis.e");
            bool ok = lua_rawequal(L, -1, -2) != 0;
            lua_pop(L, 2);
            if (ok) return static_cast<LuaCtx*>(ud)->impl;
        }
    }
    lua_getfield(L, LUA_REGISTRYINDEX, "artemis.impl");
    ScriptImpl* s = static_cast<ScriptImpl*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return s;
}

std::string luaStr(lua_State* L, int idx);

int scriptOsDate(lua_State* L) {
    // Match Lua's argument/error order before sampling the clock. Unlike the
    // script date variable, os.date consumes the full signed time_t.
    (void)luaL_optstring(L, 1, "%c");
    const auto seconds = lua_isnoneornil(L, 2)
        ? wallClockSeconds() : wholeUnixSeconds(luaL_checknumber(L, 2));
    if (lua_gettop(L) < 2) lua_settop(L, 2);
    lua_pushnumber(L, static_cast<lua_Number>(seconds));
    lua_replace(L, 2);

    // Lua 5.1.5's os_date uses no upvalues. Reuse it in the same Lua frame
    // for UTC/local conversion, table fields and format handling.
    const auto formatDate = lua_tocfunction(L, lua_upvalueindex(1));
    if (!formatDate) return luaL_error(L, "os.date formatter unavailable");
    return formatDate(L);
}

int invokeGlobalHaltHandler(lua_State* L) {
    const int savedTop = lua_gettop(L);
    lua_getglobal(L, "__halt__");
    if (lua_type(L, -1) != LUA_TFUNCTION) {
        lua_settop(L, savedTop);
        return luaL_error(L, "halt handler not found: _G.__halt__");
    }
    lua_call(L, 0, 0);
    lua_settop(L, savedTop);
    return 0;
}

ScriptImpl* implUpvalue(lua_State* L) {
    return static_cast<ScriptImpl*>(lua_touserdata(L, lua_upvalueindex(1)));
}

int debug_getchunknames(lua_State* L) {
    ScriptImpl* impl = implUpvalue(L);
    lua_newtable(L);
    if (!impl) return 1;
    int n = 0;
    for (const auto& name : impl->chunkNames_) {
        lua_pushlstring(L, name.data(), name.size());
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

int debug_sethalt(lua_State* L) {
    ScriptImpl* impl = implUpvalue(L);
    if (!impl) { lua_pushboolean(L, 0); return 1; }
    ScriptImpl::HaltSite site;
    if (lua_type(L, 1) == LUA_TSTRING) site.chunk = luaStr(L, 1);
    else if (!impl->chunkNames_.empty()) site.chunk = impl->chunkNames_.back();
    if (lua_type(L, 2) == LUA_TNUMBER) site.line = static_cast<int>(lua_tonumber(L, 2));
    if (lua_type(L, 3) == LUA_TSTRING) site.op = luaStr(L, 3);
    else site.op = "halt";
    impl->haltSites_.push_back(std::move(site));
    lua_pushboolean(L, 1);
    return 1;
}

int debug_gethalts(lua_State* L) {
    ScriptImpl* impl = implUpvalue(L);
    lua_newtable(L);
    if (!impl) return 1;
    int n = 0;
    for (const auto& site : impl->haltSites_) {
        lua_newtable(L);
        lua_pushlstring(L, site.chunk.data(), site.chunk.size());
        lua_setfield(L, -2, "chunk");
        lua_pushinteger(L, site.line);
        lua_setfield(L, -2, "line");
        lua_pushlstring(L, site.op.data(), site.op.size());
        lua_setfield(L, -2, "op");
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

int debug_clearhalt(lua_State* L) {
    ScriptImpl* impl = implUpvalue(L);
    if (impl) impl->haltSites_.clear();
    lua_pushboolean(L, 1);
    return 1;
}

std::string luaStr(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TSTRING && lua_type(L, idx) != LUA_TNUMBER &&
        lua_type(L, idx) != LUA_TBOOLEAN) return {};
    size_t len = 0;
    const char* s = lua_tolstring(L, idx, &len);
    if (!s) return {};
    return std::string(s, len);
}

// Lua integers truncate binary64 toward zero. The original conversion
// uses INT_MIN on NaN, infinity and values outside the signed range.
int scriptInteger(double value) {
    return std::abs(value) < 2147483648. ? static_cast<int>(value) : std::numeric_limits<int>::min();
}

int e_call(lua_State* L) {
    ScriptImpl* impl = implFromLua(L);
    if (!impl) return 0;
    size_t len = 0;
    const char* s = lua_tolstring(L, lua_upvalueindex(1), &len);
    std::string name = s ? std::string(s, len) : std::string();
    // The method name lives until after the span is closed. Do not serialize
    // arbitrary Lua values here: reading them can invoke script metamethods.
    diagnostics::Span span("lua", name);
    if constexpr (diagnostics::enabled) artemis::trace("lua", "arguments", name, lua_gettop(L) - 1);
    const int results = impl->luaGenericCommand(L, name);
    artemis::trace("lua", "results", name, results);
    span.finish(Status::ok); // returned to Lua; nil/false are valid Lua results
    return results;
}

int e_index(lua_State* L) {
    int t = lua_type(L, 2);
    if (t != LUA_TSTRING && t != LUA_TNUMBER) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushvalue(L, 2);
    lua_pushcclosure(L, e_call, 1);
    return 1;
}

int e_tostring(lua_State* L) {
    lua_pushliteral(L, "artemis.e");
    return 1;
}

const char* kPlutoBootstrap = R"LUA(
pluto = {}
-- A data-only format for the player's isolated saves. Preserve cycles and
-- shared references; never compile a string originating from a save slot.
local concat, format, sub, find = table.concat, string.format, string.sub, string.find
function pluto.persist(...)
  local root = select(select('#', ...), ...)
  local seen, nextId, parts = {}, 0, {'AP1'}
  local function put(v, depth)
    if depth > 128 then error('save nesting limit') end
    local kind = type(v)
    local value
    if kind == 'nil' then value = 'z'
    elseif kind == 'boolean' then value = v and 't' or 'f'
    elseif kind == 'number' then
      if v ~= v or math.abs(v) == math.huge then error('non-finite save number') end
      value = 'n' .. format('%.17g', v) .. ':'
    elseif kind == 'string' then value = 's' .. #v .. ':' .. v
    elseif kind == 'table' then
      if seen[v] then value = 'r' .. seen[v] .. ':'
      else
        local mt = getmetatable(v)
        -- Like the VM, use the raw metamethod: an inherited __index must
        -- neither grant permission nor run while inspecting the value.
        local policy = nil
        if type(mt) == 'table' then policy = rawget(mt, '__persist') end
        if policy == false then error('Metatable forbade persistence') end
        if policy ~= nil and policy ~= true and type(policy) ~= 'function' then
          error('__persist not nil, boolean, or function')
        end
        if type(policy) == 'function' then
          nextId = nextId + 1
          seen[v] = nextId
          local ok, payload = pcall(policy, v)
          if not ok then error('persist failed: ' .. tostring(payload)) end
          local name = rawget(mt, '__persist_name') or rawget(mt, '__name') or ''
          if type(name) ~= 'string' then error('invalid persist name') end
          parts[#parts + 1] = 'P'
          put(name, depth + 1)
          put(payload, depth + 1)
          value = 'p' .. nextId .. ':'
        else
          nextId = nextId + 1
          seen[v] = nextId
          parts[#parts + 1] = '{'
          for k, item in pairs(v) do put(k, depth + 1); put(item, depth + 1) end
          value = '}'
        end
      end
    else error('unsupported save value: ' .. kind) end
    parts[#parts + 1] = value
  end
  put(root, 0)
  return concat(parts)
end
function pluto.unpersist(_, data)
  if type(data) ~= 'string' or sub(data, 1, 3) ~= 'AP1' then return nil end
  local pos, refs = 4, {}
  local function get(depth)
    if depth > 128 or pos > #data then error('invalid save graph') end
    local tag = sub(data, pos, pos)
    pos = pos + 1
    if tag == 'z' then return nil end
    if tag == 't' or tag == 'f' then return tag == 't' end
    if tag == 'P' then
      -- The writer assigns the object's reference *before* traversing its
      -- payload. It can occur in the payload itself, or again in a sibling.
      local result = {}
      refs[#refs + 1] = result
      local name = get(depth + 1)
      if type(name) ~= 'string' then error('invalid persist name') end
      local payload = get(depth + 1)
      -- AP1 closes a custom value with the last reference allocated so far,
      -- not necessarily this object's id. Check it before invoking user code.
      local suffix = 'p' .. #refs .. ':'
      if sub(data, pos, pos + #suffix - 1) ~= suffix then error('invalid persist trailer') end
      pos = pos + #suffix
      local mt = pluto.metatables and pluto.metatables[name]
      if type(mt) == 'table' then
        setmetatable(result, mt)
        if type(mt.__unpersist) == 'function' then mt.__unpersist(result, payload) end
      end
      return result
    end
    if tag == '{' then
      local result = {}
      refs[#refs + 1] = result
      while sub(data, pos, pos) ~= '}' do
        local key = get(depth + 1)
        if key == nil or result[key] ~= nil then error('invalid save key') end
        result[key] = get(depth + 1)
      end
      pos = pos + 1
      return result
    end
    local sep = find(data, ':', pos, true)
    if not sep or sep - pos > 32 then error('invalid save token') end
    local number = tonumber(sub(data, pos, sep - 1))
    if not number or number ~= number or math.abs(number) == math.huge then error('bad save number') end
    pos = sep + 1
    if tag == 'n' then return number end
    if number < 0 or number ~= math.floor(number) then error('invalid save index') end
    if tag == 'r' and refs[number] then return refs[number] end
    if tag ~= 's' or number > #data - pos + 1 then error('bad save value') end
    pos = pos + number
    return sub(data, pos - number, pos - 1)
  end
  local result = get(0)
  if pos ~= #data + 1 then error('trailing save data') end
  return result
end
pluto.metatables = pluto.metatables or {}
)LUA";

} // namespace

std::string ScriptImpl::luaValueToString(lua_State* L, int idx) {
    int t = lua_type(L, idx);
    if (t == LUA_TNIL || t == LUA_TNONE) return {};
    if (t == LUA_TSTRING) return luaStr(L, idx);
    if (t == LUA_TNUMBER) {
        double d = lua_tonumber(L, idx);
        if (std::floor(d) == d && std::fabs(d) < 1e15) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(d));
            return buf;
        }
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.17g", d);
        return buf;
    }
    if (t == LUA_TBOOLEAN) {
        return lua_toboolean(L, idx) ? "1" : "0";
    }
    return {};
}

void ScriptImpl::luaPushFields(lua_State* L, const Fields& f) {
    lua_createtable(L, 0, static_cast<int>(f.size()));
    for (const auto& kv : f) {
        lua_pushlstring(L, kv.second.data(), kv.second.size());
        lua_setfield(L, -2, kv.first.c_str());
    }
}

void ScriptImpl::luaPushVar(lua_State* L, const std::string& value) {
    lua_pushlstring(L, value.data(), value.size());
}

Fields ScriptImpl::luaTableToFields(lua_State* L, int idx) {
    Fields fields;
    if (!lua_istable(L, idx)) return fields;
    const int abs = idx < 0 ? lua_gettop(L) + idx + 1 : idx;
    lua_pushnil(L);
    while (lua_next(L, abs) != 0) {
        const int key = lua_type(L, -2), value = lua_type(L, -1);
        if ((key == LUA_TNUMBER || key == LUA_TSTRING) &&
            (value == LUA_TSTRING || value == LUA_TNUMBER || value == LUA_TBOOLEAN)) {
            const auto field = key == LUA_TSTRING ? luaStr(L, -2)
                : std::to_string(std::max(1, scriptInteger(lua_tonumber(L, -2))) - 1);
            fields[field] = luaValueToString(L, -1);
        }
        lua_pop(L, 1);
    }
    return fields;
}

bool ScriptImpl::luaReadTag(lua_State* L, int idx, AsbTag& tag) {
    if (lua_type(L, idx) == LUA_TSTRING) {
        tag.name = luaStr(L, idx);
        return !tag.name.empty();
    }
    if (!lua_istable(L, idx)) return false;
    const int abs = idx < 0 ? lua_gettop(L) + idx + 1 : idx;
    lua_pushnil(L);
    while (lua_next(L, abs) != 0) {
        const int key = lua_type(L, -2), value = lua_type(L, -1);
        if (key == LUA_TNUMBER) {
            if (scriptInteger(lua_tonumber(L, -2)) == 1 && value == LUA_TSTRING)
                tag.name = luaStr(L, -1);
        } else if (key == LUA_TSTRING) {
            if (value == LUA_TSTRING) {
                tag.args[luaStr(L, -2)] = luaStr(L, -1);
            } else if (value == LUA_TNUMBER) {
                // Tag fields, unlike status or key codes, narrow to binary32
                // before floor. Never coerce a numeric-looking string.
                const auto number = static_cast<float>(lua_tonumber(L, -1));
                tag.args[luaStr(L, -2)] = std::to_string(scriptInteger(std::floor(number)));
            }
        }
        lua_pop(L, 1);
    }
    return !tag.name.empty();
}

Fields ScriptImpl::luaArgsToFields(lua_State* L, int first) {
    Fields f;
    int top = lua_gettop(L);
    if (first > top) return f;
    if (first == top && lua_istable(L, first)) {
        return luaTableToFields(L, first);
    }
    int pos = 0;
    for (int i = first; i <= top; ++i) {
        int t = lua_type(L, i);
        if (t == LUA_TSTRING || t == LUA_TNUMBER || t == LUA_TBOOLEAN) {
            f[std::to_string(pos++)] = luaValueToString(L, i);
        }
    }
    return f;
}

void ScriptImpl::registerDebugExtension(lua_State* L) {
    if (!L) return;
    lua_newtable(L);
    lua_pushlightuserdata(L, this);
    struct Entry { const char* name; lua_CFunction fn; };
    const Entry entries[] = {
        {"getchunknames", debug_getchunknames},
        {"gethalts", debug_gethalts},
        {"clearhalt", debug_clearhalt},
        {"sethalt", debug_sethalt},
    };
    for (const auto& e : entries) {
        lua_pushvalue(L, -1);
        lua_pushcclosure(L, e.fn, 1);
        lua_setfield(L, -3, e.name);
    }
    lua_pop(L, 1);
    lua_setglobal(L, "debug");
}

void ScriptImpl::recordChunkName(const std::string& chunk) {
    if (chunk.empty()) return;
    if (std::find(chunkNames_.begin(), chunkNames_.end(), chunk) == chunkNames_.end()) {
        if (chunkNames_.size() >= 128) chunkNames_.erase(chunkNames_.begin());
        chunkNames_.push_back(chunk);
    }
}

bool ScriptImpl::registryGetIntegerChecked(lua_State* L, int key, lua_Number& out) {
    if (!L) return false;
    lua_pushinteger(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool ok = lua_type(L, -1) == LUA_TNUMBER;
    if (ok) out = lua_tonumber(L, -1);
    lua_pop(L, 1);
    if (!ok) lastError_ = "registry entry is not a number";
    return ok;
}

bool ScriptImpl::registryGetStringChecked(lua_State* L, int key, std::string& out) {
    if (!L) return false;
    lua_pushinteger(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool ok = lua_type(L, -1) == LUA_TSTRING;
    if (ok) out = luaStr(L, -1);
    lua_pop(L, 1);
    if (!ok) lastError_ = "registry entry is not a string";
    return ok;
}

int ScriptImpl::assignBooleanRef(lua_State* L, int& ref, bool value) {
    if (!L) return LUA_NOREF;
    if (ref != LUA_NOREF) { luaL_unref(L, LUA_REGISTRYINDEX, ref); ref = LUA_NOREF; }
    lua_pushboolean(L, value ? 1 : 0);
    ref = luaL_ref(L, LUA_REGISTRYINDEX);
    return ref;
}

std::string ScriptImpl::buildScriptErrorMessage(const std::string& chunk, int line,
                                                const std::string& msg) {
    std::string src = chunk;
    if (src.empty() && !stack_.empty()) src = stack_.back().path;
    if (!src.empty() && src[0] == '@') src.erase(0, 1);
    return src + ":" + std::to_string(line) + ": " + msg;
}

void ScriptImpl::queueEvent(Event event) {
    if (exiting_ || !fatal_.empty()) return;
    if (pendingEvents_.size() >= 256) { fail("pending event queue overflow"); return; }
    pendingEvents_.push_back(std::move(event));
}

void ScriptImpl::processPendingEvents() {
    if (drainingEvents_ || luaDepth_ || pendingEvents_.empty()) return;
    drainingEvents_ = true;
    // Snapshot the budget. Notifications posted by a handler run next frame.
    // Input and HTTP notifications must still run while the script is waiting.
    std::size_t budget = std::min<std::size_t>(64, pendingEvents_.size());
    while (!pendingEvents_.empty() && budget-- && !exiting_ && fatal_.empty()) {
        auto ev = std::move(pendingEvents_.front());
        pendingEvents_.erase(pendingEvents_.begin());
        deliver(ev.name, std::move(ev.args));
        if (ev.dragStart) host_.finishDragStart(ev.dragStart);
    }
    drainingEvents_ = false;
}

bool ScriptImpl::invokeHalt() {
    // Original #4843: VM halt (opcode 38) calls the global __halt__ handler.
    // A missing handler is the precise error already modeled above.
    if (!L_) { fail("halt: lua state unavailable"); return false; }
    if (luaDepth_ >= 40) { fail("callback nesting limit: halt"); return false; }
    const int base = lua_gettop(L_);
    lua_pushcfunction(L_, invokeGlobalHaltHandler);
    ++luaDepth_;
    const int rc = lua_pcall(L_, 0, 0, 0);
    --luaDepth_;
    if (rc) {
        const std::string msg = luaValueToString(L_, -1);
        lua_settop(L_, base);
        fail("halt: " + msg);
        return false;
    }
    lua_settop(L_, base);
    trace("halt", "__halt__", 0);
    return true;
}

void ScriptImpl::openLua() {
    if (L_) return;
    L_ = luaL_newstate();
    if (!L_) return;
    luaL_openlibs(L_);

    // The script VM is untrusted game content: keep reads on the VFS and
    // do not expose host filesystem, process, package loader, or debug entry points.
    const char* blocked[] = {"io", "package", "debug", "dofile", "loadfile",
                             "require", "module", "newproxy", "loadlib", "load"};
    for (const char* g : blocked) {
        lua_pushnil(L_);
        lua_setglobal(L_, g);
    }
    lua_newtable(L_);
    int osNew = lua_gettop(L_);
    lua_getglobal(L_, "os");
    if (lua_istable(L_, -1)) {
        const char* safeOs[] = {"time", "clock", "date", "difftime"};
        for (const char* k : safeOs) {
            lua_getfield(L_, -1, k);
            if (std::strcmp(k, "date") == 0 && lua_iscfunction(L_, -1))
                lua_pushcclosure(L_, scriptOsDate, 1);
            lua_setfield(L_, osNew, k);
        }
    }
    lua_pop(L_, 1);
    lua_setglobal(L_, "os");
    lua_getglobal(L_, "string");
    if (lua_istable(L_, -1)) {
        lua_pushnil(L_);
        lua_setfield(L_, -2, "dump");
    }
    lua_pop(L_, 1);

    registerLua();
    luaReady_ = true;
}

void ScriptImpl::closeLua() {
    if (L_) {
        lua_close(L_);
        L_ = nullptr;
    }
    luaReady_ = false;
    tagFilterRef_ = eventFilterRef_ = eventHandlerRef_ = logFilterRef_ = LUA_NOREF;
    namedInputHandler_.clear();
}

void ScriptImpl::registerLua() {
    lua_pushlightuserdata(L_, this);
    lua_setfield(L_, LUA_REGISTRYINDEX, "artemis.impl");

    luaL_newmetatable(L_, "artemis.e");
    lua_pushliteral(L_, "artemis.e");
    lua_setfield(L_, -2, "__metatable");
    lua_pushcfunction(L_, e_index);
    lua_setfield(L_, -2, "__index");
    lua_pushcfunction(L_, e_tostring);
    lua_setfield(L_, -2, "__tostring");
    lua_pop(L_, 1);

    registerDebugExtension(L_);

    LuaCtx* ctx = static_cast<LuaCtx*>(lua_newuserdata(L_, sizeof(LuaCtx)));
    ctx->impl = this;
    luaL_getmetatable(L_, "artemis.e");
    lua_setmetatable(L_, -2);
    lua_setglobal(L_, "e");

    int rc = luaL_loadbuffer(L_, kPlutoBootstrap, std::strlen(kPlutoBootstrap), "@pluto");
    if (rc == 0) {
        rc = lua_pcall(L_, 0, 0, 0);
    }
    if (rc != 0) {
        fail("save codec: " + luaValueToString(L_, -1));
        lua_pop(L_, 1);
    }
    const char* loadGuard = R"LUA(
local ls = loadstring
if ls then
  loadstring = function(s, n)
    if type(s) == 'string' and s:byte(1) == 27 then return nil, 'binary chunks disabled' end
    return ls(s, n)
  end
end
if string then string.dump = nil end
)LUA";
    if (luaL_loadbuffer(L_, loadGuard, std::strlen(loadGuard), "@sandbox") == 0) {
        if (lua_pcall(L_, 0, 0, 0) != 0) {
            if constexpr (diagnostics::enabled) trace("sandbox-error", luaValueToString(L_, -1), 0);
            lua_pop(L_, 1);
        }
    } else {
        lua_pop(L_, 1);
    }
    tagFilterRef_ = eventFilterRef_ = eventHandlerRef_ = LUA_NOREF;
}

bool ScriptImpl::includeFile(const std::string& path) {
    if (!L_ || luaDepth_ >= 40) return false;
    Bytes bytes;
    std::string p = path;
    if (!readResource(p, bytes, false)) {
        const auto sep = p.find_last_of("/\\");
        const bool hasExt = p.find('.', sep == std::string::npos ? 0 : sep + 1) != std::string::npos;
        if (!hasExt && readResource(p + ".lua", bytes, false)) {
            p += ".lua";
        } else {
            trace("include-failed", path, 0);
            if (luaDepth_ < 32) {
                int base = lua_gettop(L_);
                lua_getglobal(L_, "error_message");
                if (lua_isfunction(L_, -1)) {
                    lua_pushlstring(L_, path.data(), path.size());
                    lua_pushliteral(L_, " not found");
                    lua_pushliteral(L_, "");
                    luaDepth_++;
                    lua_pcall(L_, 3, 0, 0);
                    luaDepth_--;
                }
                lua_settop(L_, base);
            }
            return false;
        }
    }

    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        bytes.erase(bytes.begin(), bytes.begin() + 3);
    }
    int base = lua_gettop(L_);
    if ((!bytes.empty() && bytes.front() == 27) ||
        (bytes.size() >= 4 && std::memcmp(bytes.data(), "ASB\0", 4) == 0)) {
        trace("include-binary", path, bytes.size());
        return false;
    }
    std::string chunk = "@" + p;
    int rc = luaL_loadbuffer(L_, reinterpret_cast<const char*>(bytes.data()), bytes.size(), chunk.c_str());
    if (rc == 0) {
        luaDepth_++;
        rc = lua_pcall(L_, 0, 0, 0);
        luaDepth_--;
    }
    if (rc != 0) {
        std::string err = luaValueToString(L_, -1);
        fail(p + ": " + err);
        lua_settop(L_, base);
        return false;
    }
    lua_settop(L_, base);
    trace("include", p, static_cast<std::int64_t>(bytes.size()));
    return true;
}

bool ScriptImpl::execLuaChunk(const std::string& src, const std::string& chunkName) {
    if (!L_ || (!src.empty() && src.front() == 27)) return false;
    recordChunkName(chunkName);
    int base = lua_gettop(L_);
    int rc = luaL_loadbuffer(L_, src.data(), src.size(), chunkName.c_str());
    if (rc == 0) {
        luaDepth_++;
        rc = lua_pcall(L_, 0, 0, 0);
        luaDepth_--;
    }
    if (rc != 0) {
        std::string err = luaValueToString(L_, -1);
        fail(buildScriptErrorMessage(chunkName, 0, err));
        lua_settop(L_, base);
        return false;
    }
    lua_settop(L_, base);
    return true;
}

bool ScriptImpl::callLuaGlobal(const std::string& fn, const Fields* extra, std::string* callbackError) {
    if (!L_ || fn.empty()) return false;
    if (luaDepth_ > 40) {
        trace("lua-depth", fn, 0);
        return false;
    }
    int base = lua_gettop(L_);
    size_t dot = fn.find('.');
    std::string first = fn.substr(0, dot);
    lua_getglobal(L_, first.c_str());
    size_t pos = dot;
    while (pos != std::string::npos) {
        if (!lua_istable(L_, -1)) {
            lua_settop(L_, base);
            trace("lua-missing", fn, 0);
            return false;
        }
        size_t next = fn.find('.', pos + 1);
        std::string seg = fn.substr(pos + 1, next == std::string::npos ? std::string::npos : next - pos - 1);
        lua_getfield(L_, -1, seg.c_str());
        lua_remove(L_, -2);
        pos = next;
    }
    if (!lua_isfunction(L_, -1)) {
        lua_settop(L_, base);
        trace("lua-missing", fn, 0);
        return false;
    }
    lua_getglobal(L_, "e");
    int nargs = 1;
    if (extra) {
        luaPushFields(L_, *extra);
        ++nargs;
    }
    luaDepth_++;
    int rc = lua_pcall(L_, nargs, 0, 0);
    luaDepth_--;
    if (rc != 0) {
        std::string err = luaValueToString(L_, -1);
        if (callbackError) *callbackError = err;
        else fail(fn + ": " + err);
        lua_settop(L_, base);
        return false;
    }
    lua_settop(L_, base);
    return true;
}

bool ScriptImpl::interceptInput(const Event& event) {
    if (namedInputHandler_.empty()) return false;
    // The named hook receives one decimal edge code, not a DOM event table.
    const char* code = nullptr;
    if (event.canvasMouse) {
        if (event.name == "mousedown") code = "0";
        else if (event.name == "mouseup") code = "1";
    } else if (event.touchMs >= 0) {
        if (event.name == "touchstart") code = "2";
        else if (event.name == "touchend" || event.name == "touchcancel") code = "3";
    }
    if (!code) return false;
    // Callbacks may replace or unregister themselves. Successful delivery
    // consumes the edge regardless of the Lua function's return value.
    const auto handler = namedInputHandler_;
    const Fields payload{{"type", code}};
    std::string error;
    if (callLuaGlobal(handler, &payload, &error)) return true;
    std::fprintf(stderr, "[Lua] onInputEvent %s: %s\n", handler.c_str(),
                 error.empty() ? "callback unavailable" : error.c_str());
    if (namedInputHandler_ == handler) namedInputHandler_.clear();
    return false;
}

bool ScriptImpl::callHandler(const std::string& key, const Event* ev) {
    if (!L_ || eventHandlerRef_ == LUA_NOREF) return false;
    Fields ef;
    if (ev) {
        ef = ev->args;
        ef["type"] = ev->name;
        ef["name"] = ev->name;
    }
    int base = lua_gettop(L_);
    lua_rawgeti(L_, LUA_REGISTRYINDEX, eventHandlerRef_);
    if (!lua_istable(L_, -1)) {
        lua_settop(L_, base);
        return false;
    }
    lua_getfield(L_, -1, key.c_str());
    if (lua_isstring(L_, -1)) {
        std::string fn = luaStr(L_, -1);
        lua_settop(L_, base);
        if (fn.empty()) return false;
        return callLuaGlobal(fn, ev ? &ef : nullptr);
    }
    if (!lua_isfunction(L_, -1)) {
        lua_settop(L_, base);
        return false;
    }
    lua_getglobal(L_, "e");
    int nargs = 1;
    if (ev) {
        luaPushFields(L_, ef);
        ++nargs;
    }
    if (luaDepth_ > 40) {
        lua_settop(L_, base);
        return false;
    }
    luaDepth_++;
    int rc = lua_pcall(L_, nargs, 0, 0);
    luaDepth_--;
    if (rc != 0) {
        std::string err = luaValueToString(L_, -1);
        fail(key + ": " + err);
        lua_settop(L_, base);
        return false;
    }
    lua_settop(L_, base);
    return true;
}

bool ScriptImpl::callTagFilter(const std::string& name, const Fields& args, bool& handled) {
    handled = false;
    if (!L_ || tagFilterRef_ == LUA_NOREF) return false;
    int base = lua_gettop(L_);
    lua_rawgeti(L_, LUA_REGISTRYINDEX, tagFilterRef_);
    if (!lua_istable(L_, -1)) { lua_settop(L_, base); return false; }
    lua_getfield(L_, -1, name.c_str());
    if (!lua_isfunction(L_, -1)) { lua_settop(L_, base); return false; }
    lua_getglobal(L_, "e");
    luaPushFields(L_, args);
    if (luaDepth_ > 40) { lua_settop(L_, base); return false; }
    luaDepth_++;
    int rc = lua_pcall(L_, 2, 1, 0);
    luaDepth_--;
    if (rc != 0) {
        std::string err = luaValueToString(L_, -1);
        fail("tag filter " + name + ": " + err);
        handled = true;
        lua_settop(L_, base);
        return false;
    }
    handled = lua_isnumber(L_, -1) ? lua_tonumber(L_, -1) != 0 : lua_toboolean(L_, -1) != 0;
    lua_settop(L_, base);
    return true;
}

int ScriptImpl::callEventFilter(const std::string& name, const Fields& args) {
    if (!L_ || eventFilterRef_ == LUA_NOREF) return 0;
    int base = lua_gettop(L_);
    lua_rawgeti(L_, LUA_REGISTRYINDEX, eventFilterRef_);
    if (!lua_isfunction(L_, -1)) { lua_settop(L_, base); return 0; }
    lua_getglobal(L_, "e");
    lua_pushlstring(L_, name.data(), name.size());
    luaPushFields(L_, args);
    if (luaDepth_ > 40) { lua_settop(L_, base); return 0; }
    luaDepth_++;
    int rc = lua_pcall(L_, 3, 1, 0);
    luaDepth_--;
    if (rc != 0) {
        std::string err = luaValueToString(L_, -1);
        if constexpr (diagnostics::enabled) trace("eventfilter-error", name + " :: " + err, 0);
        fail("event filter " + name + ": " + err);
        lua_settop(L_, base);
        return 1;
    }
    int r = 0;
    if (lua_isnumber(L_, -1)) r = static_cast<int>(lua_tonumber(L_, -1));
    else if (lua_isboolean(L_, -1)) r = lua_toboolean(L_, -1) ? 1 : 0;
    lua_settop(L_, base);
    return r;
}

std::string ScriptImpl::evalLuaExpression(const std::string& expr, bool* ok) {
    if (ok) *ok = false;
    if (!L_) return {};
    double result;
    if (compat::evaluateNumericExpression(expr, result)) {
        lua_pushnumber(L_, result);
        auto value = luaValueToString(L_, -1);
        lua_pop(L_, 1);
        if (ok) *ok = true;
        return value;
    }
    int base = lua_gettop(L_);
    lua_newtable(L_);
    int envIdx = lua_gettop(L_);
    lua_newtable(L_);
    lua_getglobal(L_, "_G");
    lua_setfield(L_, -2, "__index");
    lua_setmetatable(L_, envIdx);
    auto setLeaf = [&](int tableIdx, const std::string& key, const std::string& val) {
        char* end = nullptr;
        double d = std::strtod(val.c_str(), &end);
        if (!val.empty() && end && *end == '\0') lua_pushnumber(L_, d);
        else if (val == "true") lua_pushboolean(L_, 1);
        else if (val == "false") lua_pushboolean(L_, 0);
        else lua_pushlstring(L_, val.data(), val.size());
        lua_setfield(L_, tableIdx, key.c_str());
    };
    const auto expose = [&](const Fields::value_type& kv) {
        std::vector<std::string> parts;
        std::size_t s = 0;
        while (s <= kv.first.size()) {
            std::size_t dot = kv.first.find('.', s);
            std::string p = kv.first.substr(s, dot == std::string::npos ? std::string::npos : dot - s);
            if (!p.empty()) parts.push_back(p);
            if (dot == std::string::npos) break;
            s = dot + 1;
        }
        if (parts.empty()) return;
        if (parts.size() == 1) {
            setLeaf(envIdx, parts[0], kv.second);
            return;
        }
        lua_pushvalue(L_, envIdx);
        for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
            lua_pushlstring(L_, parts[i].data(), parts[i].size());
            lua_rawget(L_, -2);
            if (!lua_istable(L_, -1)) {
                lua_pop(L_, 1);
                lua_newtable(L_);
                lua_pushvalue(L_, -1);
                lua_setfield(L_, -3, parts[i].c_str());
                lua_remove(L_, -2);
            } else {
                lua_remove(L_, -2);
            }
        }
        setLeaf(lua_gettop(L_), parts.back(), kv.second);
        lua_pop(L_, 1);
    };
    for (const auto& kv : vars_) expose(kv);
    if (const auto locals = activeLocals())
        for (const auto& kv : *locals) expose(kv);
    std::string src = "return (" + expr + ")";
    int rc = luaL_loadbuffer(L_, src.data(), src.size(), "@expr");
    if (rc != 0) {
        lua_pop(L_, 1);
        src = "return " + expr;
        rc = luaL_loadbuffer(L_, src.data(), src.size(), "@expr");
        if (rc != 0) {
            lua_settop(L_, base);
            return {};
        }
    }
    lua_pushvalue(L_, envIdx);
    lua_setfenv(L_, -2);
    luaDepth_++;
    rc = lua_pcall(L_, 0, 1, 0);
    luaDepth_--;
    if (rc != 0) {
        if constexpr (diagnostics::enabled) trace("expr-error", expr + " :: " + luaValueToString(L_, -1), 0);
        lua_settop(L_, base);
        return {};
    }
    std::string r = luaValueToString(L_, -1);
    if (ok) *ok = true;
    lua_settop(L_, base);
    return r;
}

bool ScriptImpl::evalCondition(const std::string& expr) {
    if (!L_) return false;
    std::string expanded = expandDollar(expr, true);
    if (expanded.empty()) return false;
    double result;
    if (compat::evaluateNumericExpression(expanded, result)) return result != 0;
    // Lua uses ~=. Never rewrite the contents of a quoted string, including
    // values substituted by expandDollar().
    char quote = 0;
    for (std::size_t i = 0; i < expanded.size(); ++i) {
        const char c = expanded[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) quote = 0;
        } else if (c == '\'' || c == '"') quote = c;
        else if (c == '!' && i + 1 < expanded.size() && expanded[i + 1] == '=') expanded[i] = '~';
    }
    int base = lua_gettop(L_);
    std::string src = "return (" + expanded + ")";
    int rc = luaL_loadbuffer(L_, src.data(), src.size(), "@cond");
    if (rc != 0) {
        lua_settop(L_, base);
        trace("cond-syntax", expr, 0);
        return false;
    }
    luaDepth_++;
    rc = lua_pcall(L_, 0, 1, 0);
    luaDepth_--;
    if (rc != 0) {
        if constexpr (diagnostics::enabled) trace("cond-error", expr + " :: " + luaValueToString(L_, -1), 0);
        lua_settop(L_, base);
        return false;
    }
    bool truth = lua_toboolean(L_, -1) != 0;
    if (truth && lua_isnumber(L_, -1)) {
        truth = lua_tonumber(L_, -1) != 0.0;
    }
    lua_settop(L_, base);
    return truth;
}

void ScriptImpl::writeDebug(const char* channel, std::string message) {
    // A malformed log line must not replace an unrelated script failure.
    if (charset_ != ScriptCharset::utf8) {
        auto saved = std::move(lastError_);
        if (!convertText(message, TextTarget::host)) message = "[Lua] " + lastError_;
        lastError_ = std::move(saved);
    }
    host_.dispatch({channel, {{"message", std::move(message)}}});
}

// The Lua API and binding errors write directly. Script and parser output goes
// through the script's LogFilter. Raw messages still obey the level gate.
void ScriptImpl::luaDebug(lua_State* L, int level, const std::string& data, bool raw) {
    if (!debug_.accepts(level)) return;
    std::string prefix;
    if (!raw) {
        lua_Debug frame{};
        if (lua_getstack(L, 1, &frame) && lua_getinfo(L, "Sl", &frame) &&
            frame.source && frame.source[0] == '@') {
            prefix = std::string(frame.source + 1) + "(" + std::to_string(frame.currentline) + "): ";
        } else prefix = "Lua: ";
    }
    writeDebug("debug", prefix + data.c_str());
}

void ScriptImpl::debugPrint(int level, int line, const std::string& data, const std::string& path) {
    auto message = path + "(" + std::to_string(line) + "): " + data.c_str();
    if (message.size() >= 10240) message.resize(10239);
    if (logFilterRef_ != LUA_NOREF) {
        // The filter may replace itself, run nested tags or suspend for a
        // resource read. Its result decides whether this line reaches stderr.
        if (luaDepth_ >= 40) { fail("callback nesting limit: log filter"); return; }
        const int base = lua_gettop(L_);
        lua_rawgeti(L_, LUA_REGISTRYINDEX, logFilterRef_);
        lua_getglobal(L_, "e");
        lua_pushstring(L_, message.c_str());
        ++luaDepth_;
        const int rc = lua_pcall(L_, 2, 1, 0);
        --luaDepth_;
        if (rc || lua_type(L_, -1) != LUA_TNUMBER) {
            const auto error = rc ? luaValueToString(L_, -1) : "expected numeric log filter result";
            lua_settop(L_, base);
            luaL_unref(L_, LUA_REGISTRYINDEX, logFilterRef_);
            logFilterRef_ = LUA_NOREF;
            trace("log-filter-error", {}, level);
            if (debug_.accepts(1))
                writeDebug("debugprint", "[Lua] LogFilter: " + error);
        } else {
            const int result = scriptInteger(lua_tonumber(L_, -1));
            lua_settop(L_, base);
            trace("log-filter", {}, result);
            if (result != 0) return;
        }
    }
    writeDebug("debugprint", std::move(message));
}

int ScriptImpl::luaGenericCommand(lua_State* L, const std::string& name) {
    auto argCount = [&]() { return lua_gettop(L) - 1; };
    auto argString = [&](int i) -> std::string {
        if (argCount() < i) return {};
        return luaValueToString(L, i + 1);
    };
    auto hasArg = [&](int i) -> bool {
        return argCount() >= i && !lua_isnil(L, i + 1);
    };
    auto pushBool = [&](bool b) -> int { lua_pushboolean(L, b ? 1 : 0); return 1; };
    auto pushNil = [&]() -> int { lua_pushnil(L); return 1; };

    if (name == "__tostring") {
        lua_pushliteral(L, "artemis.e");
        return 1;
    }
    const auto argumentError = [&](const std::string& method) {
        lastError_ = method + "の引数が不正です";
        trace("argument-error", lastError_, 1);
        luaDebug(L, 1, lastError_);
    };
    // These bindings report a platform restriction even for well-typed
    // arguments. The web host's similarly named commands are not substitutes.
    if (name == "writeClipboard" || name == "callShellExecute" || name == "initNis" ||
        name == "setUseGlobalCapture" || name == "callOeAPI" || name == "dumpMemoryStatus") {
        const bool dump = name == "dumpMemoryStatus";
        const int required = name == "writeClipboard" ? LUA_TSTRING :
                             name == "setUseGlobalCapture" ? LUA_TBOOLEAN :
                             name == "initNis" ? LUA_TNUMBER : LUA_TTABLE;
        if (!dump && lua_type(L, 2) != required) {
            argumentError(name);
        } else {
            const char* platform = dump ? "Vita" : name == "callOeAPI" ? "Switch" : "Windows";
            lastError_ = name + "は" + platform + "のみをサポートします";
            trace("platform-unavailable", lastError_, 2);
        }
        // An empty object result pushes one nil, unlike a void method.
        return dump || name == "callShellExecute" || name == "initNis" ? pushNil() : 0;
    }
    if ((name == "file" || name == "isFileExists" || name == "include" ||
         name == "loadPngComments") && lua_type(L, 2) != LUA_TSTRING) {
        argumentError(name);
        return name == "include" ? 0 : pushNil();
    }
    if (name == "tag" || name == "enqueueTag") {
        AsbTag tag;
        if (!luaReadTag(L, 2, tag)) {
            argumentError("tag");
            return pushBool(false);
        }
        lua_Debug frame{};
        if (debug_.enabled && lua_getstack(L, 1, &frame) && lua_getinfo(L, "Sl", &frame) &&
            frame.source && frame.source[0] == '@') tag.line = -frame.currentline;
        if (name == "tag") return pushBool(processTag(tag.name, tag.args, false, false, tag.line));
        pendingCommands().push_back(std::move(tag));
        return pushBool(true);
    }
    if (name == "include") {
        std::string p = argString(1);
        if (p.empty()) return pushBool(false);
        return pushBool(includeFile(p));
    }
    if (name == "var") {
        std::string vname;
        bool hasData = false;
        std::string data;
        std::string system;
        if (lua_istable(L, 2)) {
            lua_getfield(L, 2, "name");
            vname = luaValueToString(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, 2, "system");
            if (!lua_isnil(L, -1)) system = luaValueToString(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, 2, "data");
            if (!lua_isnil(L, -1)) { hasData = true; data = luaValueToString(L, -1); }
            lua_pop(L, 1);
        } else {
            vname = argString(1);
            if (hasArg(2)) { hasData = true; data = argString(2); }
            if (hasArg(3)) system = argString(3);
        }
        if (vname.empty()) return pushNil();
        const auto flag = [&](const char* key) {
            if (!lua_istable(L, 2)) return false;
            lua_getfield(L, 2, key);
            const bool enabled = !lua_isnil(L, -1) && luaValueToString(L, -1) != "0";
            lua_pop(L, 1);
            return enabled;
        };
        const auto local = flag("writelocal") ? activeLocals() : nullptr;
        if (system == "var_exist" && lua_istable(L, 2))
            return pushBool(processTag("var", luaTableToFields(L, 2), false, true));
        if (system == "file_update_time" && lua_istable(L, 2)) {
            Fields fields{{"name", vname}, {"system", system}};
            if (local) fields["writelocal"] = "1";
            for (auto key : {"file", "format"}) {
                lua_getfield(L, 2, key);
                if (!lua_isnil(L, -1)) fields[key] = luaValueToString(L, -1);
                lua_pop(L, 1);
            }
            return pushBool(processTag("var", fields, false, true));
        }
        if (system == "get_layer_info" && lua_istable(L, 2)) {
            lua_getfield(L, 2, "id");
            const auto id = luaValueToString(L, -1);
            lua_pop(L, 1);
            Fields fields{{"name", vname}, {"system", system}, {"id", id}};
            if (local) fields["writelocal"] = "1";
            return pushBool(processTag("var", fields, false, true));
        }
        if (system == "delete") {
            if (local) local->erase(vname);
            else if (vars_.erase(vname) && vname.rfind("g.", 0) == 0) globalsDirty_ = true;
            return pushBool(true);
        }
        if (system == "save") {
            return pushBool(saveVars(vname));
        }
        if (system == "load") {
            return pushBool(loadVars(vname));
        }
        if (hasData) {
            if (!data.empty() && data[0] == '$') {
                bool eok = false;
                std::string ev = evalLuaExpression(data.substr(1), &eok);
                if (eok) data = ev;
            }
            if (local) (*local)[vname] = data;
            else setVar(vname, data);
            luaPushVar(L, data);
            return 1;
        }
        bool found = false;
        std::string v = getVar(vname, &found);
        luaPushVar(L, found ? v : "0");
        return 1;
    }
    if (name == "random") {
        // This is the engine's random method, not Lua math.random. Only
        // the var tag applies caller-supplied bounds to the shared draw.
        lua_pushnumber(L, nextScriptRandom());
        return 1;
    }
    if (name == "now" || name == "getFrameNumber") {
        // File I/O may have suspended Lua since the frame was sampled.
        // Only the monotonic clock advances while the runner is suspended.
        const auto value = name == "now" ? static_cast<std::uint64_t>(emscripten_get_now())
                                         : host_.frame().number;
        lua_pushnumber(L, static_cast<lua_Number>(value & 0x7fffffffU));
        return 1;
    }
    if (name == "file") {
        std::string p = argString(1);
        Bytes b;
        if (p.empty() || !readResource(p, b, false)) return pushNil();
        lua_pushlstring(L, reinterpret_cast<const char*>(b.data()), b.size());
        return 1;
    }
    if (name == "isFileExists") {
        std::string p = argString(1);
        return pushBool(!p.empty() && existsResource(p));
    }
    if (name == "setMagicPath") {
        std::string nm, p;
        if (lua_istable(L, 2)) {
            Fields f = luaTableToFields(L, 2);
            auto getAny = [&](std::initializer_list<const char*> keys) -> std::string {
                for (const char* k : keys) {
                    auto it = f.find(k);
                    if (it != f.end() && !it->second.empty()) return it->second;
                }
                return {};
            };
            nm = getAny({"name", "nm", "key", "0"});
            p = getAny({"path", "value", "1"});
        } else {
            nm = argString(1);
            p = argString(2);
        }
        if (!nm.empty() && !p.empty()) {
            magicPaths_[nm] = p;
            if constexpr (diagnostics::enabled) trace("magic-path", nm + "=" + p, 0);
        }
        return pushBool(!nm.empty() && !p.empty());
    }
    if (name == "setEventHandler" && lua_istable(L, 2)) {
        // Movie input handlers are patched in and out without disturbing
        // onEnterFrame, onSave or onLoad. Keep a private table, not the caller's.
        if (eventHandlerRef_ == LUA_NOREF) {
            lua_newtable(L);
            eventHandlerRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, eventHandlerRef_);
        const int handlers = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, 2) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING &&
                (lua_isfunction(L, -1) || lua_type(L, -1) == LUA_TSTRING)) {
                const bool input = luaStr(L, -2) == "onInputEvent";
                const bool named = lua_type(L, -1) == LUA_TSTRING;
                if (input) namedInputHandler_ = named ? luaStr(L, -1) : std::string{};
                lua_pushvalue(L, -2);
                if (named && (input || !lua_objlen(L, -2))) lua_pushnil(L);
                else lua_pushvalue(L, -2);
                lua_rawset(L, handlers);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return 0;
    }
    if (name == "setEventHandler") {
        argumentError(name);
        return 0;
    }
    if (name == "setTagFilter" || name == "setEventFilter" || name == "setLogFilter") {
        const bool tags = name == "setTagFilter";
        if (lua_type(L, 2) != (tags ? LUA_TTABLE : LUA_TFUNCTION)) {
            argumentError(name);
            return 0;
        }
        int& ref = tags ? tagFilterRef_ : name == "setEventFilter" ? eventFilterRef_ : logFilterRef_;
        // Pin the replacement before releasing the previous registry slot.
        lua_pushvalue(L, 2);
        const int replacement = luaL_ref(L, LUA_REGISTRYINDEX);
        if (ref != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, ref);
        ref = replacement;
        return 0;
    }
    if (name == "setScriptStatus") {
        if (lua_type(L, 2) != LUA_TNUMBER) {
            argumentError(name);
            return 0;
        }
        const int n = scriptInteger(lua_tonumber(L, 2));
        scriptStatus_ = n;
        // A status write is not a completion notification for active text.
        if (!wait_.showingText()) {
            if (n == 0) {
                clearWait(true);
                runnerStopped_ = false;
            }
            if (n == 3) runnerStopped_ = true;
        }
        if constexpr (diagnostics::enabled) trace("script-status", std::to_string(n), n);
        return 0;
    }
    if (name == "getScriptStatus") {
        lua_pushinteger(L, scriptStatus_);
        return 1;
    }
    if (name == "getScriptWaitReason") {
        const auto& reason = !wait_.active && endingWait_ ? *endingWait_ : wait_;
        lua_newtable(L);
        if (reason.timed) {
            lua_pushnumber(L, std::fmod(reason.untilMs, 4294967296.0));
            lua_setfield(L, -2, "time");
        }
        if (reason.text != WaitState::Text::none) {
            lua_pushinteger(L, 1);
            lua_setfield(L, -2, reason.text == WaitState::Text::show ? "textTween" : "textClearTween");
        }
        const auto channel = [&](const char* key, const std::string& value) {
            if (value.empty()) return;
            lua_pushlstring(L, value.data(), value.size());
            lua_setfield(L, -2, key);
        };
        channel("sound", reason.sound);
        channel("video", reason.video);
        return 1;
    }
    if (name == "getScriptBlock") {
        if (!stack_.empty()) {
            const Runner& r = stack_.back();
            if (r.kind == Runner::Kind::Asb && r.asb) {
                // label whose tag index is <= pos, choose nearest
                std::string best = r.label;
                std::size_t bestPos = 0;
                for (const auto& kv : r.asb->labels) {
                    if (kv.second <= r.pos && kv.second >= bestPos) {
                        best = kv.first;
                        bestPos = kv.second;
                    }
                }
                lua_pushlstring(L, best.data(), best.size());
                return 1;
            }
            lua_pushlstring(L, r.label.data(), r.label.size());
            return 1;
        }
        lua_pushliteral(L, "block_00000");
        return 1;
    }
    if (name == "getScriptSize") {
        if (lua_type(L, 2) != LUA_TSTRING) {
            argumentError(name);
            return pushNil();
        }
        // Loading for inspection must not change the active stack or run a tag.
        const auto file = luaStr(L, 2);
        Runner script;
        if (file.empty() || !loadRunner(file, script)) {
            lastError_ = "getScriptSizeの引数が不正です。指定されたファイルは見つかりません";
            trace("script-size-error", lastError_, 1);
            return pushNil();
        }
        cacheScript(resolvePath(file), script);
        const auto count = script.size();
        trace("script-size", file, count);
        lua_pushinteger(L, static_cast<lua_Integer>(count));
        return 1;
    }
    if (name == "getScriptStack") {
        lua_createtable(L, static_cast<int>(stack_.size()), 0);
        int n = 0;
        for (const Runner& r : stack_) {
            luaPushFields(L, {{"file", r.path}});
            lua_pushinteger(L, static_cast<lua_Integer>(r.pos));
            lua_setfield(L, -2, "index");
            lua_newtable(L);
            // The active block uses key 0 for its first command; saved
            // callers start at 1. The outer sequence always starts at 1.
            int index = &r == &stack_.back() ? 0 : 1;
            for (const auto& item : r.reserved) {
                luaPushFields(L, {{"command", item.name}});
                lua_pushinteger(L, item.line);
                lua_setfield(L, -2, "line");
                luaPushFields(L, item.args);
                lua_setfield(L, -2, "parameter");
                lua_rawseti(L, -2, index++);
            }
            lua_setfield(L, -2, "reservedCommands");
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }
    if (name == "setScriptStack") {
        if (!lua_istable(L, 2)) return pushBool(false);
        const auto count = lua_objlen(L, 2);
        if (!count || count > 1024) return pushBool(false);
        // Validate without publishing a partial stack or discarding the
        // old wait, even if the last command of the last frame is invalid.
        std::vector<Runner> restored;
        restored.reserve(count);
        for (std::size_t i = 1; i <= count; ++i) {
            lua_rawgeti(L, 2, i);
            if (!lua_istable(L, -1)) return pushBool(false);
            const Command frame{"stack", luaTableToFields(L, -1)};
            const auto file = frame.get("file");
            const auto label = frame.get("label", frame.get("block", "top"));
            auto& r = restored.emplace_back();
            if (file.empty()) {
                if (!frame.args.count("file") || !frame.args.count("index")) return pushBool(false);
                r.kind = Runner::Kind::Commands;
            } else if (!prepareRunner(r, file, label.empty() ? "top" : label)) return pushBool(false);
            // Also accept snapshots written by the earlier player (one-based count).
            lua_pushliteral(L, "index");
            lua_rawget(L, -2);
            const bool indexed = !lua_isnil(L, -1);
            if (!indexed) {
                lua_pop(L, 1);
                lua_pushliteral(L, "count");
                lua_rawget(L, -2);
            }
            if (!lua_isnil(L, -1)) {
                if (!lua_isnumber(L, -1)) return pushBool(false);
                const auto size = r.size();
                const double next = lua_tonumber(L, -1) - (indexed ? 0 : 1);
                if (!(next >= 0 && next <= size && next == std::floor(next))) return pushBool(false);
                r.pos = static_cast<std::size_t>(next);
            }
            lua_pop(L, 1);
            lua_pushliteral(L, "reservedCommands");
            lua_rawget(L, -2);
            if (!lua_isnil(L, -1)) {
                if (!lua_istable(L, -1)) return pushBool(false);
                const auto len = lua_objlen(L, -1);
                if (len > static_cast<std::size_t>(std::numeric_limits<int>::max())) return pushBool(false);
                for (std::size_t j = 0; j <= len; ++j) {
                    lua_rawgeti(L, -1, static_cast<int>(j));
                    if (!j && lua_isnil(L, -1)) { lua_pop(L, 1); continue; }
                    if (!lua_istable(L, -1)) return pushBool(false);
                    const Command record{"reserved", luaTableToFields(L, -1)};
                    auto command = record.get("command", record.get("name"));
                    lua_pushliteral(L, "parameter");
                    lua_rawget(L, -2);
                    if (command.empty() || !lua_istable(L, -1)) return pushBool(false);
                    r.reserved.push_back({std::move(command), luaTableToFields(L, -1),
                                          scriptInteger(record.number("line", -1))});
                    lua_pop(L, 2);
                }
            }
            lua_pop(L, 2);
        }
        for (const auto& r : restored) cacheScript(resolvePath(r.path), r);
        // Only retire the old frames after every incoming command validated.
        replaceFrames(std::move(restored));
        return pushBool(true);
    }
    if (name == "getMousePoint") {
        lua_newtable(L);
        lua_pushnumber(L, mouseX_);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, mouseY_);
        lua_setfield(L, -2, "y");
        return 1;
    }
    if (name == "getTouchCount") {
        lua_pushinteger(L, static_cast<lua_Integer>(touches_.size()));
        return 1;
    }
    if (name == "getTouchPoint") {
        const auto points = touchPoints();
        lua_createtable(L, 0, static_cast<int>(points.size()));
        for (const auto& point : points) {
            lua_createtable(L, 0, 2);
            lua_pushinteger(L, point.x);
            lua_setfield(L, -2, "x");
            lua_pushinteger(L, point.y);
            lua_setfield(L, -2, "y");
            lua_rawseti(L, -2, point.id);
        }
        return 1;
    }
    if (name == "isDown" || name == "isDownEdge" || name == "isUpEdge" || name == "isPush" ||
        name == "isDecide") {
        if (lua_type(L, 2) != LUA_TNUMBER) {
            argumentError(name);
            return pushNil();
        }
        const KeyFlag flag = name == "isPush" ? pushed : name == "isDown" ? held :
            name == "isDownEdge" ? downEdge : name == "isUpEdge" ? upEdge : decide;
        return pushBool(keyActive(scriptInteger(lua_tonumber(L, 2)), flag));
    }
    if (name == "setFlickSensitivity" || name == "setUseMultiTouch") {
        if (lua_type(L, 2) != LUA_TNUMBER) {
            argumentError(name);
            return 0;
        }
        const int setting = scriptInteger(lua_tonumber(L, 2));
        if (name == "setUseMultiTouch") touchLimit_ = setting;
        else flickThreshold_ = setting;
        trace(name == "setUseMultiTouch" ? "set-use-multitouch" : "flick-sensitivity", {}, setting);
        return 0;
    }
    if (name == "overrideKey") {
        if (!lua_istable(L, 2)) {
            argumentError(name);
            return 0;
        }
        // Only numeric fields present on the table count. In particular, a
        // missing field must not run __index or coerce a numeric string.
        const auto readOverride = [&](const char* field) {
            lua_pushstring(L, field);
            lua_rawget(L, 2);
            const int value = lua_type(L, -1) == LUA_TNUMBER ? scriptInteger(lua_tonumber(L, -1)) : -1;
            lua_pop(L, 1);
            return value;
        };
        const int key = readOverride("key");
        if (key != -1 && static_cast<std::size_t>(key) >= keyOverrides_.size()) {
            argumentError(name);
            return 0;
        }
        const int status = readOverride("status");
        // No status releases the override. Explicit zero suppresses the
        // physical state for the rest of this frame, until replaced.
        const std::uint8_t state = status == -1 ? 0 : (status & 0x3e) | overridden;
        if (key == -1) keyOverrides_.fill(state);
        else keyOverrides_[key] = state;
        if constexpr (diagnostics::enabled)
            trace("override-key", key == -1 ? "all" : std::to_string(key), status);
        return 0;
    }
    if (name == "setUseTouchHold") {
        if (!lua_isboolean(L, 2)) {
            argumentError(name);
            return 0;
        }
        touchHold_ = lua_toboolean(L, 2) != 0;
        trace("set-use-touchhold", touchHold_ ? "1" : "0", 0);
        return 0;
    }
    if (name == "bindSurface" || name == "bindSurfaceFile" || name == "bindSurfaceAsync" || name == "unbindSurface" ||
        name == "clearSurfaceLoadQueue" || name == "isLoadingSurface") {
        const bool named = lua_type(L, 2) == LUA_TSTRING;
        if (!named && name != "isLoadingSurface" && name != "clearSurfaceLoadQueue") {
            argumentError(name);
            return 0;
        }
        if (name == "bindSurfaceAsync") {
            // This WebAssembly binding reports an unavailable operation;
            // the underlying manager's queue is not an asynchronous Lua API.
            lastError_ = "bindSurfaceAsyncはWebAssemblyをサポートしません";
            trace("surface-error", lastError_, 2);
            return 0;
        }
        Fields args;
        if (named && name != "clearSurfaceLoadQueue") args["file"] = resolvePath(argString(1));
        const Reply result = host_.dispatch({name, args});
        if (result.status != Status::ok) {
            trace("surface-error", result.value);
            return pushBool(false);
        }
        if (name == "clearSurfaceLoadQueue" || name == "unbindSurface") return 0;
        return pushBool(result.value != "0");
    }
    if (name == "loadPngComments") {
        const auto path = argString(1);
        if (path.empty()) return pushNil();
        image::PngComments comments;
        std::string error;
        bool parsed = false;
        if (auto stream = host_.files().openLooseStream(path, error)) {
            parsed = image::readPngMetadata(*stream, comments, error);
        } else if (error.empty()) {
            Bytes bytes;
            if (!readResource(path, bytes, false)) return pushNil();
            parsed = image::readPngMetadata(bytes.data(), bytes.size(), comments, error);
        }
        if (!parsed) {
            trace("png-comments-error", error);
            return pushNil();
        }
        if (comments.empty()) return pushNil();
        lua_createtable(L, 0, static_cast<int>(comments.size()));
        for (const auto& [key, value] : comments) {
            lua_pushlstring(L, value.data(), value.size());
            lua_setfield(L, -2, key.c_str());
        }
        return 1;
    }
    if (name == "saveToMemory") {
        std::string image;
        if (!encodeSnapshot(Snapshot::memory, image, &lastError_)) {
            trace("memory-save-error", lastError_);
            return pushNil();
        }
        lua_pushlstring(L, image.data(), image.size());
        return 1;
    }
    if (name == "loadFromMemory") {
        if (lua_type(L, 2) != LUA_TSTRING) argumentError(name);
        else if (!restoreSnapshot(Snapshot::memory, luaStr(L, 2), &lastError_))
            trace("memory-load-error", lastError_);
        return 0;
    }
    if (name == "setHttpResponse") {
        if (lua_type(L, 2) != LUA_TSTRING) {
            argumentError(name);
            return 0;
        }
        // The original setter copies a C string, not a Lua function reference.
        httpCallback_ = lua_tostring(L, 2);
        return 0;
    }
    if (name == "debug") {
        if (!debug_.enabled) return 0;
        if (lua_type(L, 2) == LUA_TSTRING) {
            luaDebug(L, 0, luaStr(L, 2));
            return 0;
        }
        if (!lua_istable(L, 2)) { argumentError(name); return 0; }
        int level = 0;
        bool raw = false;
        std::string data;
        lua_pushnil(L);
        while (lua_next(L, 2)) {
            const auto key = lua_type(L, -2) == LUA_TSTRING ? luaStr(L, -2) : std::string{};
            const int type = lua_type(L, -1);
            if (key == "data" && type == LUA_TSTRING) data = luaStr(L, -1);
            else if (key == "level" && type == LUA_TNUMBER) level = scriptInteger(lua_tonumber(L, -1));
            else if (key == "raw" && type == LUA_TBOOLEAN) raw = lua_toboolean(L, -1);
            else {
                lua_pop(L, 2);
                argumentError(name);
                return 0;
            }
            lua_pop(L, 1);
        }
        luaDebug(L, level, data, raw);
        return 0;
    }
    if (name == "debugSkip") {
        if (lua_istable(L, 2)) {
            lua_pushliteral(L, "index");
            lua_rawget(L, 2);
            const int index = lua_type(L, -1) == LUA_TNUMBER ? scriptInteger(lua_tonumber(L, -1)) : -1;
            lua_pop(L, 1);
            if (index != -1) {
                // Writing a zero target disables seeking without an arrival.
                debugSkip_ = index != 0;
                debugSkipIndex_ = debugSkip_ ? std::optional<int>(index) : std::nullopt;
                trace("debugSkip", debugSkip_ ? "1" : "0", index);
                return 0;
            }
        }
        setDebugSkip(lua_isnumber(L, 2) ? lua_tonumber(L, 2) != 0 : lua_toboolean(L, 2) != 0);
        return 0;
    }
    if (name == "restoreFontCache") {
        if (lua_type(L, 2) != LUA_TSTRING) {
            argumentError(name);
            return pushNil();
        }
        auto result = host_.dispatch({name, {{"path", resolvePath(argString(1))}}});
        if (result.status != Status::ok) {
            lastError_ = result.value;
            trace("font-cache-error", lastError_);
            return pushNil();
        }
        return 0;
    }
    if (name == "convertEncoding") {
        Reply r = host_.dispatch({name, luaArgsToFields(L, 2)});
        if (r.status != Status::ok) {
            if constexpr (diagnostics::enabled) trace("host-error", name + ": " + r.value);
            return pushNil();
        }
        lua_pushlstring(L, r.value.data(), r.value.size());
        return 1;
    }

    // Unknown e method: delegate to a same-named host command.
    Fields args = luaArgsToFields(L, 2);
    std::string out;
    bool ok = false;
    dispatchGeneric(name, args, out, ok);
    if (!ok) { trace("unhandled-method", name); return pushNil(); }
    if (!out.empty()) {
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    }
    lua_pushboolean(L, 1);
    return 1;
}

} // namespace script_detail
} // namespace artemis
