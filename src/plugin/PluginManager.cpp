#include "pch.h"
#include "PluginManager.h"

#include "LuaPlaybackBackend.h"
#include "LuaMusicSource.h"
#include "LuaPlaybackService.h"
#include "PlaybackBackend.h"
#include "MusicSource.h"
#include "PlaybackService.h"

#include <imgui/imgui.h>
#include <nlohmann/json.hpp>
#include <platform/platform.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {

const std::set<std::string>& KnownPermissions() {
    static const std::set<std::string> permissions = {
        "network.http",
        "fs.read:music_dir",
        "audio.output",
    };
    return permissions;
}

bool IsValidPluginId(const std::string& id) {
    if (id.empty() || id.size() > 64 || id == "." || id == "..") return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char ch) {
        return std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.';
    });
}

std::string ReadTextBounded(const std::filesystem::path& path, size_t maxBytes) {
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) throw std::runtime_error("cannot stat file: " + PathToUtf8(path));
    if (size > maxBytes) throw std::runtime_error("file too large: " + PathToUtf8(path));

    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open file: " + PathToUtf8(path));
    std::string data(static_cast<size_t>(size), '\0');
    if (size != 0 && !file.read(data.data(), static_cast<std::streamsize>(size))) {
        throw std::runtime_error("cannot read file: " + PathToUtf8(path));
    }
    return data;
}

std::string PermissionKeyFor(const std::filesystem::path& dir,
                             const std::filesystem::path& root) {
    std::error_code ec;
    std::filesystem::path relative = std::filesystem::relative(dir, root, ec);
    if (ec || relative.empty()) relative = dir.filename();
    std::string key = PathToUtf8(relative);
    std::replace(key.begin(), key.end(), '\\', '/');
    return key;
}

const char* PermissionDescription(const std::string& permission) {
    if (permission == "network.http") return "通过 HTTP/HTTPS 访问网络";
    if (permission == "fs.read:music_dir") return "读取已配置音乐文件夹内的文件（最大 8 MiB）";
    if (permission == "audio.output") return "作为播放后端输出音频";
    return "插件请求的权限";
}

} // namespace

PluginManager::PluginManager(sol::state& lua) : lua_(lua) {
    // 只打开安全子集。base 中的 load/loadfile/dofile/require 不会复制进插件环境。
    lua_.open_libraries(sol::lib::base, sol::lib::string,
                        sol::lib::math, sol::lib::table);
}

PluginManager::~PluginManager() {
    ShutdownAll();
}

void PluginManager::Log(const std::string& message) {
    OutputDebugStringA(("[PluginManager] " + message + "\n").c_str());
}

void PluginManager::LoadAll(const std::filesystem::path& pluginsDir) {
    if (shuttingDown_) return;

    std::error_code ec;
    std::filesystem::path root = std::filesystem::weakly_canonical(pluginsDir, ec);
    if (ec || !std::filesystem::is_directory(root)) {
        Log("plugin directory not found: " + PathToUtf8(pluginsDir));
        return;
    }

    pluginsDir_ = root;
    permissionsPath_ = std::filesystem::current_path() / "config" / "plugin_permissions.json";
    LoadPermissions();

    std::vector<std::filesystem::path> directories;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        std::error_code entryError;
        if (entry.is_directory(entryError) && !entryError) directories.push_back(entry.path());
    }
    std::sort(directories.begin(), directories.end());

    for (const auto& dir : directories) {
        try {
            LoadPluginDir(dir);
        }
        catch (const std::exception& error) {
            Log("failed to load " + PathToUtf8(dir) + ": " + error.what());
        }
        catch (...) {
            Log("failed to load " + PathToUtf8(dir) + ": unknown exception");
        }
    }
}

bool PluginManager::LoadPluginDir(const std::filesystem::path& dir) {
    const std::filesystem::path manifestPath = dir / "plugin.json";
    const std::filesystem::path initPath = dir / "init.lua";
    if (!std::filesystem::is_regular_file(manifestPath)
        || !std::filesystem::is_regular_file(initPath)) {
        return false;
    }

    const std::string manifestText = ReadTextBounded(manifestPath, 64 * 1024);
    const nlohmann::json manifest = nlohmann::json::parse(manifestText);
    if (!manifest.is_object()) throw std::runtime_error("plugin.json must be an object");
    if (!manifest.contains("name") || !manifest["name"].is_string()) {
        throw std::runtime_error("plugin.json requires a string name");
    }

    auto ctx = std::make_shared<LuaPluginContext>();
    ctx->manifestName = manifest["name"].get<std::string>();
    if (!IsValidPluginId(ctx->manifestName)) {
        throw std::runtime_error("invalid plugin name: " + ctx->manifestName);
    }
    ctx->id = ctx->manifestName;
    if (IsIdRegistered(ctx->id)) throw std::runtime_error("duplicate plugin id: " + ctx->id);
    ctx->displayName = ctx->id;
    ctx->version = manifest.value("version", "0.0.0");
    ctx->permissionKey = PermissionKeyFor(dir, pluginsDir_);
    ctx->pluginDir = PathToUtf8(dir);
    ctx->ownerThread = std::this_thread::get_id();

    if (manifest.contains("permissions")) {
        if (!manifest["permissions"].is_array()) {
            throw std::runtime_error("permissions must be an array");
        }
        for (const auto& permission : manifest["permissions"]) {
            if (!permission.is_string()) throw std::runtime_error("permission must be a string");
            const std::string name = permission.get<std::string>();
            if (KnownPermissions().count(name) == 0) {
                throw std::runtime_error("unknown permission: " + name);
            }
            ctx->declaredPermissions.insert(name);
        }
    }

    const auto saved = savedPermissions_.find(ctx->permissionKey);
    if (saved != savedPermissions_.end() && saved->second.pluginName == ctx->manifestName) {
        for (const auto& permission : saved->second.permissions) {
            if (ctx->declaredPermissions.count(permission) != 0) {
                ctx->grantedPermissions.insert(permission);
            }
        }
    }

    CreateSandboxEnvironment(ctx);
    BindPluginApi(ctx);
    BindHostApi(ctx);

    const std::string source = ReadTextBounded(initPath, 1024 * 1024);
    const std::string chunkName = "@" + PathToUtf8(initPath);
    sol::load_result chunk = lua_.load_buffer(source.data(), source.size(), chunkName,
                                               sol::load_mode::text);
    if (!chunk.valid()) {
        sol::error error = chunk;
        throw std::runtime_error(error.what());
    }

    sol::protected_function entry = chunk;
    sol::set_environment(ctx->env, entry);
    sol::protected_function_result result = entry();
    if (!result.valid()) {
        sol::error error = result;
        throw std::runtime_error(error.what());
    }
    if (!ctx->registered) throw std::runtime_error("init.lua did not call plugin.register");
    if (IsIdRegistered(ctx->id)) throw std::runtime_error("duplicate plugin id: " + ctx->id);

    RegisterToRegistry(ctx);
    plugins_.push_back(ctx);
    QueuePermissionRequests(ctx);
    Log("loaded " + ctx->id + " (" + PathToUtf8(dir) + ")");
    return true;
}

void PluginManager::CreateSandboxEnvironment(const std::shared_ptr<LuaPluginContext>& ctx) {
    // 空 fallback 防止插件透过 _G 或环境元表看到宿主全局表。
    sol::table fallback = lua_.create_table();
    ctx->env = sol::environment(lua_, sol::create, fallback);

    static const char* const kBaseGlobals[] = {
        "assert", "collectgarbage", "error", "getmetatable", "ipairs",
        "next", "pairs", "pcall", "print", "rawequal", "rawget", "rawlen",
        "rawset", "select", "setmetatable", "tonumber", "tostring", "type",
        "warn", "xpcall", "_VERSION",
    };
    for (const char* name : kBaseGlobals) {
        sol::object value = lua_.globals()[name];
        if (value.valid()) ctx->env.set(name, value);
    }

    // 标准库表按插件复制，避免一个插件修改 math/table 后影响另一个插件。
    static const char* const kLibraries[] = { "string", "math", "table" };
    for (const char* name : kLibraries) {
        sol::object source = lua_.globals()[name];
        if (source.get_type() != sol::type::table) continue;
        sol::table sourceTable = source;
        sol::table copy = lua_.create_table();
        for (auto& item : sourceTable) copy[item.first] = item.second;
        ctx->env.set(name, copy);
    }

    ctx->env.set("_G", ctx->env);
}

void PluginManager::BindPluginApi(const std::shared_ptr<LuaPluginContext>& ctx) {
    sol::table plugin = ctx->env.create_named("plugin");
    plugin.set("id", ctx->id);
    plugin.set("version", ctx->version);
    plugin.set("directory", ctx->pluginDir);
    plugin.set("has_permission", [ctx](const std::string& permission) {
        return ctx->HasPermission(permission);
    });

    sol::state* luaPtr = &lua_;
    plugin.set("register", [ctx, luaPtr](sol::table spec) {
        if (ctx->registered) throw std::runtime_error("plugin.register called more than once");

        sol::object typeObject = spec["type"];
        if (typeObject.get_type() != sol::type::string) {
            throw std::runtime_error("plugin.register requires a string type");
        }
        const std::string type = typeObject.as<std::string>();
        if (type == "service") ctx->type = PluginType::Service;
        else if (type == "playback_backend") ctx->type = PluginType::PlaybackBackend;
        else if (type == "music_source") ctx->type = PluginType::MusicSource;
        else throw std::runtime_error("unknown plugin type: " + type);

        sol::object nameObject = spec["name"];
        if (nameObject.get_type() != sol::type::string) {
            throw std::runtime_error("plugin.register requires a string name");
        }
        const std::string name = nameObject.as<std::string>();
        if (name != ctx->manifestName) {
            throw std::runtime_error("plugin.register name must match plugin.json");
        }

        sol::object displayName = spec["displayName"];
        if (displayName.get_type() == sol::type::string) {
            ctx->displayName = displayName.as<std::string>();
        }

        sol::object permissions = spec["permissions"];
        if (permissions.get_type() != sol::type::lua_nil) {
            if (permissions.get_type() != sol::type::table) {
                throw std::runtime_error("plugin.register permissions must be a table");
            }
            sol::table permissionTable = permissions;
            for (auto& item : permissionTable) {
                sol::object value = item.second;
                if (value.get_type() != sol::type::string) {
                    throw std::runtime_error("plugin.register permission must be a string");
                }
                const std::string permission = value.as<std::string>();
                if (ctx->declaredPermissions.count(permission) == 0) {
                    throw std::runtime_error("undeclared permission: " + permission);
                }
            }
        }

        sol::object exports = spec["exports"];
        if (exports.get_type() != sol::type::lua_nil && exports.get_type() != sol::type::table) {
            throw std::runtime_error("plugin.register exports must be a table");
        }
        ctx->exports = exports.get_type() == sol::type::table
            ? exports.as<sol::table>() : luaPtr->create_table();
        ctx->registered = true;
    });
}

bool PluginManager::IsIdRegistered(const std::string& id) const {
    for (const auto& plugin : plugins_) {
        if (plugin->id == id) return true;
    }
    for (const auto& descriptor : PlaybackServiceRegistry::GetInstance().GetDescriptors()) {
        if (descriptor.id == id) return true;
    }
    for (const auto& descriptor : PlaybackBackendRegistry::GetInstance().GetDescriptors()) {
        if (descriptor.id == id) return true;
    }
    for (const auto& descriptor : MusicSourceRegistry::GetInstance().GetDescriptors()) {
        if (descriptor.id == id) return true;
    }
    return false;
}

void PluginManager::RegisterToRegistry(const std::shared_ptr<LuaPluginContext>& ctx) {
    switch (ctx->type) {
    case PluginType::Service: {
        PlaybackServiceDescriptor descriptor;
        descriptor.id = ctx->id;
        descriptor.displayName = ctx->displayName;
        descriptor.configKey = "service_plugin_" + ctx->id + "_enabled";
        descriptor.defaultEnabled = true;
        descriptor.userConfigurable = true;
        descriptor.creator = [ctx]() -> std::unique_ptr<IPlaybackService> {
            return std::make_unique<LuaPlaybackService>(ctx);
        };
        PlaybackServiceRegistry::GetInstance().Register(descriptor);
        break;
    }
    case PluginType::PlaybackBackend: {
        PlaybackBackendDescriptor descriptor;
        descriptor.id = ctx->id;
        descriptor.displayName = ctx->displayName;
        descriptor.creator = [ctx]() -> std::unique_ptr<IPlaybackBackend> {
            return std::make_unique<LuaPlaybackBackend>(ctx);
        };
        PlaybackBackendRegistry::GetInstance().Register(descriptor);
        break;
    }
    case PluginType::MusicSource: {
        SourceDescriptor descriptor;
        descriptor.id = ctx->id;
        descriptor.displayName = ctx->displayName;
        descriptor.creator = [ctx]() -> std::unique_ptr<IMusicSource> {
            return std::make_unique<LuaMusicSource>(ctx);
        };
        MusicSourceRegistry::GetInstance().Register(descriptor);
        break;
    }
    }
}

void PluginManager::UnregisterFromRegistry(const std::shared_ptr<LuaPluginContext>& ctx) {
    switch (ctx->type) {
    case PluginType::Service:
        PlaybackServiceRegistry::GetInstance().Unregister(ctx->id);
        break;
    case PluginType::PlaybackBackend:
        PlaybackBackendRegistry::GetInstance().Unregister(ctx->id);
        break;
    case PluginType::MusicSource:
        MusicSourceRegistry::GetInstance().Unregister(ctx->id);
        break;
    }
}

void PluginManager::LoadPermissions() {
    if (permissionsLoaded_) return;
    permissionsLoaded_ = true;
    if (!std::filesystem::exists(permissionsPath_)) return;

    try {
        const std::string text = ReadTextBounded(permissionsPath_, 1024 * 1024);
        const nlohmann::json root = nlohmann::json::parse(text);
        if (!root.is_object() || !root.contains("plugins") || !root["plugins"].is_object()) {
            throw std::runtime_error("invalid permission file");
        }
        for (const auto& item : root["plugins"].items()) {
            const std::string& key = item.key();
            const auto& value = item.value();
            if (!value.is_object() || !value.contains("name") || !value["name"].is_string()
                || !value.contains("permissions") || !value["permissions"].is_array()) {
                continue;
            }
            SavedPermissionRecord record;
            record.pluginName = value["name"].get<std::string>();
            for (const auto& permission : value["permissions"]) {
                if (permission.is_string()) {
                    const std::string name = permission.get<std::string>();
                    if (KnownPermissions().count(name) != 0) record.permissions.insert(name);
                }
            }
            savedPermissions_[key] = std::move(record);
        }
    }
    catch (const std::exception& error) {
        Log(std::string("cannot load permissions: ") + error.what());
        savedPermissions_.clear();
    }
}

void PluginManager::SavePermissions() {
    if (permissionsPath_.empty()) return;
    nlohmann::json root;
    root["version"] = 1;
    root["plugins"] = nlohmann::json::object();
    for (const auto& item : savedPermissions_) {
        nlohmann::json record;
        record["name"] = item.second.pluginName;
        record["permissions"] = item.second.permissions;
        root["plugins"][item.first] = std::move(record);
    }

    std::error_code ec;
    std::filesystem::create_directories(permissionsPath_.parent_path(), ec);
    if (ec) {
        Log("cannot create permission directory: " + ec.message());
        return;
    }
    std::ofstream file(permissionsPath_, std::ios::binary | std::ios::trunc);
    if (!file) {
        Log("cannot write permission file: " + PathToUtf8(permissionsPath_));
        return;
    }
    file << root.dump(2) << '\n';
}

void PluginManager::QueuePermissionRequests(const std::shared_ptr<LuaPluginContext>& ctx) {
    for (const auto& permission : ctx->declaredPermissions) {
        if (ctx->HasPermission(permission)) continue;
        const std::string key = ctx->permissionKey + "\n" + permission;
        if (deniedPermissions_.count(key) != 0) continue;
        permissionRequests_.push_back({ ctx, permission });
    }
}

void PluginManager::DecidePermission(const PermissionRequest& request, bool allow) {
    const std::string key = request.ctx->permissionKey + "\n" + request.permission;
    auto& saved = savedPermissions_[request.ctx->permissionKey];
    saved.pluginName = request.ctx->manifestName;
    if (allow) {
        request.ctx->grantedPermissions.insert(request.permission);
        saved.permissions.insert(request.permission);
        deniedPermissions_.erase(key);
    }
    else {
        request.ctx->grantedPermissions.erase(request.permission);
        saved.permissions.erase(request.permission);
        deniedPermissions_.insert(key);
    }
    SavePermissions();
}

void PluginManager::DrainMainThread() {
    for (const auto& plugin : plugins_) plugin->DrainMainThread();
}

void PluginManager::RenderPermissionUI() {
    if (permissionRequests_.empty() || ImGui::GetCurrentContext() == nullptr) return;

    const PermissionRequest request = permissionRequests_.front();
    const std::string popupId = "插件权限###" + request.ctx->permissionKey
        + "::" + request.permission;
    if (!permissionPopupOpen_) {
        ImGui::OpenPopup(popupId.c_str());
        permissionPopupOpen_ = true;
    }
    ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal(popupId.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("插件请求权限");
        ImGui::Separator();
        ImGui::Text("插件：%s", request.ctx->displayName.c_str());
        ImGui::TextDisabled("ID：%s    版本：%s", request.ctx->id.c_str(),
                            request.ctx->version.c_str());
        ImGui::TextWrapped("权限：%s", request.permission.c_str());
        ImGui::TextWrapped("说明：%s", PermissionDescription(request.permission.c_str()));
        ImGui::TextDisabled("目录：%s", request.ctx->permissionKey.c_str());
        ImGui::Separator();

        const bool allow = ImGui::Button("允许", ImVec2(120, 0));
        ImGui::SameLine();
        const bool deny = ImGui::Button("拒绝", ImVec2(120, 0));
        if (allow || deny) {
            DecidePermission(request, allow);
            ImGui::CloseCurrentPopup();
            permissionPopupOpen_ = false;
            permissionRequests_.erase(permissionRequests_.begin());
        }
        ImGui::EndPopup();
    }
}

bool PluginManager::HasPendingPermissions() const {
    return !permissionRequests_.empty();
}

void PluginManager::ShutdownAll() {
    if (shuttingDown_) return;
    shuttingDown_ = true;

    // 先停止新的跨线程调用，再排空已经进入队列的调用，避免后台线程永久等待。
    for (const auto& plugin : plugins_) plugin->BeginShutdown();
    DrainMainThread();

    // Registry 先销毁代理实例，保证它们不再访问 Lua。
    PlaybackServiceRegistry::GetInstance().ShutdownAll();
    PlaybackBackendRegistry::GetInstance().ShutdownAll();

    // IMusicSource 没有 Shutdown，直接为这类插件补一次 Lua 收尾。
    for (auto it = plugins_.rbegin(); it != plugins_.rend(); ++it) {
        if ((*it)->type == PluginType::MusicSource) {
            lua_plugin::CallVoid(*it, "shutdown");
        }
    }

    for (const auto& plugin : plugins_) UnregisterFromRegistry(plugin);

    // 某些现有业务会捕获 shared_ptr<IMusicSource> 到 detached 线程。
    // 主动断开 Lua 引用，确保即使 ctx 稍后被后台线程释放，也不会在 lua_ 销毁后 unref。
    for (const auto& plugin : plugins_) {
        plugin->env = sol::lua_nil;
        plugin->exports = sol::lua_nil;
    }

    permissionRequests_.clear();
    permissionPopupOpen_ = false;
    deniedPermissions_.clear();
    plugins_.clear();
}
