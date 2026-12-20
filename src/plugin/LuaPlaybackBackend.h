#pragma once

#include "PluginContext.h"
#include "LuaProxyUtil.h"
#include "PlaybackBackend.h"

#include <utility>

class LuaPlaybackBackend final : public IPlaybackBackend {
public:
    explicit LuaPlaybackBackend(std::shared_ptr<LuaPluginContext> ctx)
        : ctx_(std::move(ctx)) {}

    const char* Id() const override { return ctx_->id.c_str(); }
    const char* DisplayName() const override { return ctx_->displayName.c_str(); }

    bool Init() override {
        const bool ok = lua_plugin::CallValue(ctx_, "init", true);
        shutdown_ = !ok;
        return ok;
    }

    void Shutdown() override {
        if (shutdown_) return;
        shutdown_ = true;
        lua_plugin::CallVoid(ctx_, "shutdown");
    }

    uint64_t RequestLoad(const PathType& path, uint64_t userTag = 0) override {
        const std::string utf8 = PathToUtf8(path);
        return lua_plugin::CallValue(ctx_, "load", uint64_t{ 0 }, utf8, userTag);
    }

    uint64_t RequestUnload(uint64_t userTag = 0) override {
        return lua_plugin::CallValue(ctx_, "unload", uint64_t{ 0 }, userTag);
    }

    uint64_t RequestPlay(uint64_t userTag = 0) override {
        return lua_plugin::CallValue(ctx_, "play", uint64_t{ 0 }, userTag);
    }

    uint64_t RequestPause(uint64_t userTag = 0) override {
        return lua_plugin::CallValue(ctx_, "pause", uint64_t{ 0 }, userTag);
    }

    uint64_t RequestStop(uint64_t userTag = 0) override {
        return lua_plugin::CallValue(ctx_, "stop", uint64_t{ 0 }, userTag);
    }

    uint64_t RequestSeek(uint64_t positionMs, uint64_t userTag = 0) override {
        return lua_plugin::CallValue(ctx_, "seek", uint64_t{ 0 }, positionMs, userTag);
    }

    bool IsLoaded() const override {
        return lua_plugin::CallValue(ctx_, "is_loaded", false);
    }

    bool IsPlaying() const override {
        return lua_plugin::CallValue(ctx_, "is_playing", false);
    }

    bool IsAtEnd() const override {
        return lua_plugin::CallValue(ctx_, "is_at_end", false);
    }

    uint64_t GetPositionMs() const override {
        return lua_plugin::CallValue(ctx_, "get_position_ms", uint64_t{ 0 });
    }

    uint64_t GetDurationMs() const override {
        return lua_plugin::CallValue(ctx_, "get_duration_ms", uint64_t{ 0 });
    }

    bool SupportsDeviceManagement() const override {
        if (lua_plugin::CallValue(ctx_, "supports_device_management", false)) return true;
        return lua_plugin::HasExport(ctx_, "start_device_search")
            || lua_plugin::HasExport(ctx_, "connect_to_device");
    }

    void StartDeviceSearch() override {
        lua_plugin::CallVoid(ctx_, "start_device_search");
    }

    bool IsSearchingDevices() const override {
        return lua_plugin::CallValue(ctx_, "is_searching_devices", false);
    }

    std::vector<PlaybackDeviceInfo> PollFoundDevices() override {
        try {
            return lua_plugin::RunOnPluginThread(ctx_, [&]() {
                std::vector<PlaybackDeviceInfo> devices;
                sol::object object = ctx_->exports["poll_found_devices"];
                if (object.get_type() != sol::type::function) return devices;

                sol::protected_function function = object;
                sol::protected_function_result result = function();
                if (!result.valid()) {
                    lua_plugin::LogLuaError(ctx_, "poll_found_devices", result);
                    return devices;
                }
                if (result.return_count() == 0) return devices;

                sol::object value = result[0];
                if (value.get_type() != sol::type::table) return devices;
                sol::table table = value;
                const size_t count = table.size();
                devices.reserve(count);
                for (size_t i = 1; i <= count; ++i) {
                    sol::object entry = table[i];
                    if (entry.get_type() != sol::type::table) continue;
                    sol::table deviceTable = entry;
                    PlaybackDeviceInfo device;
                    device.id = lua_plugin::TableGetOr<std::string>(deviceTable, "id", "");
                    device.displayName = lua_plugin::TableGetOr<std::string>(deviceTable, "display_name", "");
                    device.location = lua_plugin::TableGetOr<std::string>(deviceTable, "location", "");
                    if (!device.id.empty()) devices.push_back(std::move(device));
                }
                return devices;
            });
        }
        catch (const std::exception& error) {
            lua_plugin::LogError(ctx_, "poll_found_devices", error.what());
            return {};
        }
        catch (...) {
            lua_plugin::LogError(ctx_, "poll_found_devices", "unknown exception");
            return {};
        }
    }

    bool ConnectToDevice(const std::string& location) override {
        return lua_plugin::CallValue(ctx_, "connect_to_device", false, location);
    }

    bool IsDeviceConnected() const override {
        return lua_plugin::CallValue(ctx_, "is_device_connected", true);
    }

private:
    std::shared_ptr<LuaPluginContext> ctx_;
    bool shutdown_ = false;
};
