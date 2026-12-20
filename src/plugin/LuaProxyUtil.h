#pragma once

#include "PluginContext.h"

#include <platform/platform.h>

#include <exception>
#include <future>
#include <type_traits>
#include <utility>

namespace lua_plugin {

// 所有对 sol::state / sol::table 的访问都必须经过这里。
// 主线程直接执行；后台线程投递到 ownerThread 并同步等待纯 C++ 返回值。
template <typename F>
decltype(auto) RunOnPluginThread(const std::shared_ptr<LuaPluginContext>& ctx, F&& fn) {
    using Result = decltype(fn());

    if (ctx->ownerThread == std::this_thread::get_id()) {
        return fn();
    }

    std::packaged_task<Result()> task(std::forward<F>(fn));
    auto future = task.get_future();
    {
        std::lock_guard<std::mutex> lock(ctx->callMutex);
        if (ctx->shuttingDown) {
            throw std::runtime_error("plugin is shutting down: " + ctx->id);
        }
        ctx->callQueue.emplace_back([&task]() { task(); });
    }
    ctx->callCv.notify_one();
    return future.get();
}

inline void LogError(const std::shared_ptr<LuaPluginContext>& ctx,
                     const char* operation,
                     const std::string& message) {
    const std::string line = "[LuaPlugin:" + ctx->id + "] " + operation + ": " + message + "\n";
    OutputDebugStringA(line.c_str());
}

inline void LogLuaError(const std::shared_ptr<LuaPluginContext>& ctx,
                        const char* operation,
                        const sol::protected_function_result& result) {
    sol::error error = result;
    LogError(ctx, operation, error.what());
}

template <typename T, typename... Args>
T CallValue(const std::shared_ptr<LuaPluginContext>& ctx,
            const char* exportName,
            T fallback,
            Args&&... args) {
    try {
        return RunOnPluginThread(ctx, [&]() -> T {
            sol::object object = ctx->exports[exportName];
            if (object.get_type() != sol::type::function) return fallback;

            sol::protected_function function = object;
            sol::protected_function_result result = function(std::forward<Args>(args)...);
            if (!result.valid()) {
                LogLuaError(ctx, exportName, result);
                return fallback;
            }
            if (result.return_count() == 0) return fallback;

            sol::object value = result[0];
            if (value.is<T>()) return value.as<T>();
            return fallback;
        });
    }
    catch (const std::exception& error) {
        LogError(ctx, exportName, error.what());
        return fallback;
    }
    catch (...) {
        LogError(ctx, exportName, "unknown exception");
        return fallback;
    }
}

template <typename... Args>
void CallVoid(const std::shared_ptr<LuaPluginContext>& ctx,
              const char* exportName,
              Args&&... args) {
    try {
        RunOnPluginThread(ctx, [&]() {
            sol::object object = ctx->exports[exportName];
            if (object.get_type() != sol::type::function) return;

            sol::protected_function function = object;
            sol::protected_function_result result = function(std::forward<Args>(args)...);
            if (!result.valid()) LogLuaError(ctx, exportName, result);
        });
    }
    catch (const std::exception& error) {
        LogError(ctx, exportName, error.what());
    }
    catch (...) {
        LogError(ctx, exportName, "unknown exception");
    }
}

// sol2 3.5 的 table::get_or 在少量类型上有重载歧义，统一走 optional 规避。
template <typename T>
T TableGetOr(const sol::table& table, const char* key, T fallback) {
    sol::optional<T> value = table[key];
    return value ? value.value() : fallback;
}

template <typename... Args>
bool HasExport(const std::shared_ptr<LuaPluginContext>& ctx,
               const char* exportName,
               Args&&... args) {
    (void)sizeof...(Args);
    try {
        return RunOnPluginThread(ctx, [&]() {
            return ctx->exports[exportName].get_type() == sol::type::function;
        });
    }
    catch (...) {
        return false;
    }
}

} // namespace lua_plugin
