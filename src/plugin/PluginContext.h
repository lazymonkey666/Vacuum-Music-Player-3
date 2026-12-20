#pragma once

#ifndef SOL_ALL_SAFETIES_ON
#define SOL_ALL_SAFETIES_ON 1
#endif

#include <sol/sol.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

enum class PluginType {
    Service,
    PlaybackBackend,
    MusicSource,
};

// 一个已加载插件的完整状态。env/exports 都是 sol 引用，必须在 lua_ 存活期间释放。
struct LuaPluginContext {
    std::string id;                    // plugin.register 的 name，同时须与 manifest 一致
    std::string displayName;
    std::string manifestName;
    std::string version;
    std::string permissionKey;         // 相对 plugins/ 的目录路径，用于持久化授权
    std::string pluginDir;             // 插件目录绝对路径（UTF-8）

    PluginType type = PluginType::Service;
    bool registered = false;

    sol::environment env;
    sol::table exports;

    std::set<std::string> declaredPermissions;
    std::set<std::string> grantedPermissions;

    // Lua state 不是线程安全的。后台线程（例如 PreparePlayback）通过这里把调用投递到主线程。
    std::thread::id ownerThread;
    std::mutex callMutex;
    std::condition_variable callCv;
    std::deque<std::function<void()>> callQueue;
    bool shuttingDown = false;

    bool HasPermission(const std::string& permission) const {
        return grantedPermissions.count(permission) > 0;
    }

    void BeginShutdown() {
        {
            std::lock_guard<std::mutex> lock(callMutex);
            shuttingDown = true;
        }
        callCv.notify_all();
    }

    // 只能在 ownerThread 上调用。交换队列后执行，避免 Lua 回调再次入队时持锁。
    void DrainMainThread() {
        std::deque<std::function<void()>> local;
        {
            std::lock_guard<std::mutex> lock(callMutex);
            local.swap(callQueue);
        }
        for (auto& call : local) {
            try { call(); }
            catch (...) {}
        }
    }
};
