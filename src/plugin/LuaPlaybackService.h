#pragma once

#include "PluginContext.h"
#include "LuaProxyUtil.h"
#include "PlaybackService.h"

#include <utility>

class LuaPlaybackService final : public IPlaybackService {
public:
    explicit LuaPlaybackService(std::shared_ptr<LuaPluginContext> ctx)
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

    void Poll(uint64_t currentMs, bool isPlaying) override {
        if (shutdown_) return;
        lua_plugin::CallVoid(ctx_, "poll", currentMs, isPlaying);
    }

    bool HasWindow() const override {
        return !shutdown_ && lua_plugin::HasExport(ctx_, "render_window");
    }

    void ShowWindow() override {
        if (!shutdown_) lua_plugin::CallVoid(ctx_, "show_window");
    }

    void RenderWindow() override {
        if (!shutdown_) lua_plugin::CallVoid(ctx_, "render_window");
    }

private:
    std::shared_ptr<LuaPluginContext> ctx_;
    bool shutdown_ = false;
};
