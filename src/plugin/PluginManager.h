#pragma once

#include "PluginContext.h"

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

class PluginManager {
public:
    explicit PluginManager(sol::state& lua);
    ~PluginManager();

    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    // 扫描 plugins_dir 的直接子目录，加载 plugin.json + init.lua。
    void LoadAll(const std::filesystem::path& pluginsDir);

    // 停止接收新调用、排空跨线程调用、关闭实例、注销描述符并释放 Lua 引用。
    void ShutdownAll();

    // 主循环每帧调用：执行 host.defer 和后台线程投递的 Lua 调用。
    void DrainMainThread();

    // 主循环每帧调用：显示尚未决定的权限请求。
    void RenderPermissionUI();

    bool HasPendingPermissions() const;
    size_t LoadedCount() const { return plugins_.size(); }

private:
    struct PermissionRequest {
        std::shared_ptr<LuaPluginContext> ctx;
        std::string permission;
    };

    struct SavedPermissionRecord {
        std::string pluginName;
        std::set<std::string> permissions;
    };

    bool LoadPluginDir(const std::filesystem::path& dir);
    void CreateSandboxEnvironment(const std::shared_ptr<LuaPluginContext>& ctx);
    void BindPluginApi(const std::shared_ptr<LuaPluginContext>& ctx);
    void BindHostApi(const std::shared_ptr<LuaPluginContext>& ctx);

    bool IsIdRegistered(const std::string& id) const;
    void RegisterToRegistry(const std::shared_ptr<LuaPluginContext>& ctx);
    void UnregisterFromRegistry(const std::shared_ptr<LuaPluginContext>& ctx);

    void LoadPermissions();
    void SavePermissions();
    void QueuePermissionRequests(const std::shared_ptr<LuaPluginContext>& ctx);
    void DecidePermission(const PermissionRequest& request, bool allow);

    static void Log(const std::string& message);

    sol::state& lua_;
    std::vector<std::shared_ptr<LuaPluginContext>> plugins_;
    std::vector<PermissionRequest> permissionRequests_;
    std::set<std::string> deniedPermissions_;

    std::filesystem::path pluginsDir_;
    std::filesystem::path permissionsPath_;
    std::map<std::string, SavedPermissionRecord> savedPermissions_;
    bool permissionsLoaded_ = false;
    bool shuttingDown_ = false;
    bool permissionPopupOpen_ = false;   // 防止每帧重复 OpenPopup 重置弹窗
};
