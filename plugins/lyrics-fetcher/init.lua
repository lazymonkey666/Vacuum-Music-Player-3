plugin.register({
    type = "service",
    name = "lyrics-fetcher",
    displayName = "歌词抓取服务（示例）",
    permissions = { "network.http", "fs.read:music_dir" },
    exports = {
        init = function()
            host.log("歌词抓取服务已加载", "info")
            return true
        end,

        poll = function(currentMs, isPlaying)
            -- 主循环每秒调用一次。实际插件可在这里做定时任务。
            -- host.http.get(url) 需要 network.http；host.fs.read(rel) 需要 fs.read:music_dir。
            if isPlaying then
                host.log("正在播放：" .. tostring(currentMs) .. " ms", "debug")
            end
        end,

        shutdown = function()
            host.log("歌词抓取服务已关闭", "info")
        end,
    },
})
