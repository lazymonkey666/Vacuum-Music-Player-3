local nextTask = 0
local loaded = false
local playing = false
local positionMs = 0
local durationMs = 180000

local function newTask()
    nextTask = nextTask + 1
    return nextTask
end

plugin.register({
    type = "playback_backend",
    name = "my-backend",
    displayName = "Lua 静音后端（示例）",
    permissions = { "audio.output" },
    exports = {
        init = function()
            return true
        end,

        shutdown = function()
            loaded = false
            playing = false
        end,

        load = function(path, tag)
            loaded = true
            positionMs = 0
            host.log("加载：" .. path, "debug")
            local task = newTask()
            -- 必须等 RequestLoad 返回、状态机记录 taskId 后再通知。
            host.defer(function()
                host.backend.loaded(task, true, durationMs, "")
            end)
            return task
        end,

        unload = function(tag)
            loaded = false
            playing = false
            return newTask()
        end,

        play = function(tag)
            playing = true
            local task = newTask()
            host.defer(function()
                host.backend.played(task, durationMs, -1)
            end)
            return task
        end,

        pause = function(tag)
            playing = false
            local task = newTask()
            host.defer(function()
                host.backend.paused(task, true)
            end)
            return task
        end,

        stop = function(tag)
            playing = false
            positionMs = 0
            return newTask()
        end,

        seek = function(ms, tag)
            positionMs = ms
            local task = newTask()
            host.defer(function()
                host.backend.seeked(task, ms)
            end)
            return task
        end,

        is_loaded = function() return loaded end,
        is_playing = function() return playing end,
        is_at_end = function() return loaded and positionMs >= durationMs end,
        get_position_ms = function() return positionMs end,
        get_duration_ms = function() return durationMs end,
    },
})
