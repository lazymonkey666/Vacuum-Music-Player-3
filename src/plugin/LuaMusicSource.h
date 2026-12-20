#pragma once

#include "PluginContext.h"
#include "LuaProxyUtil.h"
#include "MusicSource.h"

#include <utility>

class LuaMusicSource final : public IMusicSource {
public:
    explicit LuaMusicSource(std::shared_ptr<LuaPluginContext> ctx)
        : ctx_(std::move(ctx)) {}

    bool Init() override {
        return lua_plugin::CallValue(ctx_, "init", true);
    }

    size_t GetCount() const override {
        return lua_plugin::CallValue(ctx_, "get_count", size_t{ 0 });
    }

    const BaseTrackInfo* GetBaseTrack(size_t index) const override {
        try {
            return lua_plugin::RunOnPluginThread(ctx_, [&]() -> const BaseTrackInfo* {
                currentTrack_.reset();
                sol::object object = ctx_->exports["get_base_track"];
                if (object.get_type() != sol::type::function) return nullptr;

                sol::protected_function function = object;
                sol::protected_function_result result = function(index);
                if (!result.valid()) {
                    lua_plugin::LogLuaError(ctx_, "get_base_track", result);
                    return nullptr;
                }
                if (result.return_count() == 0) return nullptr;

                sol::object value = result[0];
                if (value.get_type() != sol::type::table) return nullptr;
                sol::table table = value;
                auto track = std::make_unique<BaseTrackInfo>();
                track->id = lua_plugin::TableGetOr<std::string>(table, "id", "");
                track->displayName = lua_plugin::TableGetOr<std::string>(table, "display_name", "");
                if (track->id.empty()) return nullptr;

                currentTrack_ = std::move(track);
                return currentTrack_.get();
            });
        }
        catch (const std::exception& error) {
            lua_plugin::LogError(ctx_, "get_base_track", error.what());
            return nullptr;
        }
        catch (...) {
            lua_plugin::LogError(ctx_, "get_base_track", "unknown exception");
            return nullptr;
        }
    }

    PlaybackInfo PreparePlayback(size_t index) override {
        try {
            return lua_plugin::RunOnPluginThread(ctx_, [&]() {
                PlaybackInfo info;
                sol::object object = ctx_->exports["prepare_playback"];
                if (object.get_type() != sol::type::function) return info;

                sol::protected_function function = object;
                sol::protected_function_result result = function(index);
                if (!result.valid()) {
                    lua_plugin::LogLuaError(ctx_, "prepare_playback", result);
                    return info;
                }
                if (result.return_count() == 0) return info;

                sol::object value = result[0];
                if (value.get_type() != sol::type::table) return info;
                sol::table table = value;
                info.isValid = lua_plugin::TableGetOr<bool>(table, "is_valid", true);
                info.audioUrl = lua_plugin::TableGetOr<std::string>(table, "audio_url", "");
                info.title = lua_plugin::TableGetOr<std::string>(table, "title", "");
                info.artist = lua_plugin::TableGetOr<std::string>(table, "artist", "");
                info.album = lua_plugin::TableGetOr<std::string>(table, "album", "");
                info.albumArtUrl = lua_plugin::TableGetOr<std::string>(table, "album_art_url", "");
                info.localCacheId = lua_plugin::TableGetOr<std::string>(table, "local_cache_id", "");
                info.lyrics = lua_plugin::TableGetOr<std::string>(table, "lyrics", "");
                info.isOnline = lua_plugin::TableGetOr<bool>(table, "is_online", false);
                info.needTags = lua_plugin::TableGetOr<bool>(table, "need_tags", false);
                return info;
            });
        }
        catch (const std::exception& error) {
            lua_plugin::LogError(ctx_, "prepare_playback", error.what());
            return {};
        }
        catch (...) {
            lua_plugin::LogError(ctx_, "prepare_playback", "unknown exception");
            return {};
        }
    }

    int GetLastIndex() const override {
        return lua_plugin::CallValue(ctx_, "get_last_index", -1);
    }

    void SaveIndex(int index) override {
        lua_plugin::CallVoid(ctx_, "save_index", index);
    }

    void RequestTrackDetails(size_t startIndex, size_t endIndex) override {
        lua_plugin::CallVoid(ctx_, "request_track_details", startIndex, endIndex);
    }

    void SyncPlaylistAsync() override {
        if (lua_plugin::HasExport(ctx_, "sync_playlist")) {
            lua_plugin::CallVoid(ctx_, "sync_playlist");
        }
        else {
            lua_plugin::CallVoid(ctx_, "sync_playlist_async");
        }
    }

    int FindTrackIndex(const std::string& id) const override {
        return lua_plugin::CallValue(ctx_, "find_track_index", -1, id);
    }

    int AddTrack(const std::string& id) override {
        return lua_plugin::CallValue(ctx_, "add_track", -1, id);
    }

    bool HasWindow() const override {
        return lua_plugin::HasExport(ctx_, "render_window");
    }

    void ShowWindow() override {
        lua_plugin::CallVoid(ctx_, "show_window");
    }

    void RenderWindow() override {
        lua_plugin::CallVoid(ctx_, "render_window");
    }

    const char* DisplayName() const override { return ctx_->displayName.c_str(); }

private:
    std::shared_ptr<LuaPluginContext> ctx_;
    mutable std::unique_ptr<BaseTrackInfo> currentTrack_;
};
