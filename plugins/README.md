# Lua 插件

每个插件是一个目录，包含 `plugin.json` 和 `init.lua`。程序启动时从可执行文件旁的 `plugins/` 加载；开发构建也会回退到当前工作目录的 `plugins/`。

## 最小结构

```text
plugins/
  my-plugin/
    plugin.json
    init.lua
```

```json
{
  "name": "my-plugin",
  "version": "1.0.0",
  "permissions": ["network.http"]
}
```

```lua
plugin.register({
    type = "service",
    name = "my-plugin",
    displayName = "我的插件",
    permissions = { "network.http" },
    exports = {
        init = function() return true end,
        poll = function(currentMs, isPlaying) end,
        shutdown = function() end,
    },
})
```

`type` 支持 `service`、`music_source`、`playback_backend`。`plugin.register` 的 `name` 必须与 `plugin.json` 的 `name` 完全一致。Lua 中重复申请未在 manifest 声明的权限会被拒绝。

## 权限

首次请求权限时宿主会显示模态框。允许结果保存在 `config/plugin_permissions.json`；拒绝只在本次运行生效。新增权限会重新询问，已有授权不会因为插件重复加载而自动扩大。

- `network.http`：允许 `host.http.get(url)`，支持 HTTP/HTTPS。
- `fs.read:music_dir`：允许 `host.fs.read(relativePath)`，只能读取配置的音乐文件夹内文件，拒绝绝对路径、`..`、符号链接逃逸和大于 8 MiB 的文件。
- `audio.output`：声明插件可作为播放后端输出音频。

Lua 环境只提供白名单 base 函数和 `string`、`math`、`table`，不提供 `io`、`os`、`debug`、`package`、`require`、`load`、`loadfile`、`dofile`。插件是受信任的本地扩展，不是恶意代码的完整安全边界；死循环和过量内存仍可能影响宿主。

## Host API

- `host.log(message, level?)`：写入宿主日志。
- `host.has_permission(name)`：查询当前授权。
- `host.defer(callback)`：下一帧主循环执行回调。
- `host.fs.read(relativePath)`：读取音乐文件夹内文件，返回字符串；失败抛出 Lua 错误，可用 `pcall` 捕获。
- `host.http.get(url)`：同步 GET，返回字符串；连接/读取超时约 5/15 秒，响应上限 8 MiB。此调用会阻塞当前 Lua 调用，耗时请求应拆到 `poll` 中逐步执行。

## MusicSource

索引统一从 0 开始。可实现：

- `init()`、`get_count()`、`get_base_track(index)`、`prepare_playback(index)`
- `get_last_index()`、`save_index(index)`
- `request_track_details(startIndex, endIndex)`（endIndex 不包含）
- `sync_playlist()` 或 `sync_playlist_async()`
- `find_track_index(id)`、`add_track(id)`
- `show_window()`、`render_window()`

`get_base_track` 返回 `{ id = "...", display_name = "..." }`。`prepare_playback` 返回：

```lua
{
    is_valid = true,
    audio_url = "C:/Music/a.mp3",
    title = "曲目 A",
    artist = "艺术家",
    album = "专辑",
    album_art_url = "",
    local_cache_id = "a",
    lyrics = "",
    is_online = false,
    need_tags = false,
}
```

## PlaybackBackend

`load(pathUtf8, userTag)`、`unload(userTag)`、`play(userTag)`、`pause(userTag)`、`stop(userTag)`、`seek(positionMs, userTag)` 返回 Lua 整数 taskId。查询方法为 `is_loaded`、`is_playing`、`is_at_end`、`get_position_ms`、`get_duration_ms`。

Proxy 直接同步转发，不使用 `AsyncBackendBase`。后端自己决定同步或异步。完成事件必须在 `Request*` 返回之后通知状态机；同步后端也应使用 `host.defer`：

```lua
load = function(path, tag)
    local task = 1
    host.defer(function()
        host.backend.loaded(task, true, 180000, "")
    end)
    return task
end
```

可用事件：`host.backend.loaded(taskId, ok, durationMs, error)`、`played(taskId, durationMs, trackIndex)`、`paused(taskId, ok)`、`seeked(taskId, positionMs)`、`ended(taskId)`。

设备管理后端还可实现 `supports_device_management`、`start_device_search`、`is_searching_devices`、`poll_found_devices`、`connect_to_device(location)`、`is_device_connected`。`poll_found_devices` 返回数组，每项为 `{ id, display_name, location }`。

## Service

可实现 `init()`、`poll(currentMs, isPlaying)`、`shutdown()`、`show_window()`、`render_window()`。现有主循环会自动驱动启用服务的 `poll` 和窗口渲染。
