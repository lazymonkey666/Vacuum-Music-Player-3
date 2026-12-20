local tracks = {
    { id = "a.mp3", displayName = "曲目 A" },
    { id = "b.mp3", displayName = "曲目 B" },
}

plugin.register({
    type = "music_source",
    name = "local-folder-source",
    displayName = "本地文件夹（Lua 示例）",
    permissions = { "fs.read:music_dir" },
    exports = {
        init = function()
            return true
        end,

        get_count = function()
            return #tracks
        end,

        -- C++ 传入的是从 0 开始的索引。
        get_base_track = function(index)
            return tracks[index + 1]
        end,

        prepare_playback = function(index)
            local track = tracks[index + 1]
            if not track then return nil end
            return {
                audio_url = "C:/Music/" .. track.id,
                title = track.displayName,
                artist = "Lua Source",
                album = "Examples",
                local_cache_id = track.id,
                is_online = false,
                need_tags = false,
            }
        end,

        get_last_index = function()
            return 0
        end,

        save_index = function(index)
            host.log("保存曲目索引：" .. tostring(index), "debug")
        end,
    },
})
