#include <pch.h>
#include "application.h"
#include <AppState.h>
#include <initialize.h>
#include <MainUI.h>
#include <PlaybackStateMachine.h>
#include <PlaybackView.h>
#include <AsyncEventManager.h>
#include <PlaybackService.h>
#include <plugin/PluginManager.h>
#include <sol/sol.hpp>
#include <NeteaseAPIManager.h>
#include <ThemePack.h>
#include <IconManager.h>
#include <SonosService.h>
#include <WindowAnimator.h>
#include <utils.h>
#include <imgui/imgui.h>
#include <utils.h>

#include <thread>
#include <chrono>

// ── main.cpp 提供的业务函数 ──
extern void PlayMusicFile(int index);
extern void UpdateCurrentPlaying(int new_index);
extern void AutoPlayNextSong();
extern void RegisterAsyncHooks();

// ═══════════════════════════════════════════════════════════
// 颜色插值（HSL 色相最短弧，视觉效果优于 RGB 线性）
// ═══════════════════════════════════════════════════════════
namespace {

    uint32_t LerpColorRGB(uint32_t a, uint32_t b, float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        auto mix = [t](uint8_t x, uint8_t y) -> uint32_t {
            return (uint32_t)((float)x + ((float)y - (float)x) * t + 0.5f);
            };
        uint32_t ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
        uint32_t br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
        return (mix(ar, br) << 16) | (mix(ag, bg) << 8) | mix(ab, bb);
    }

} // namespace

Application& Application::Get() {
    static Application inst;
    return inst;
}

Application::~Application() {
    ShutdownPlugins();
}

static void ApplyAlbumAccentColor(uint32_t rgb) {
    if (ThemePackManager::GetInstance().GetActive()) return;

    const std::string mode = g_dark_mode.Get();
    bool isDark;
    if (mode == "Dark")  isDark = true;
    else if (mode == "Light") isDark = false;
    else                      isDark = IsDarkModeByRegistry();

    uint32_t adapted = AdaptColorForTheme(rgb, isDark);

    g_accent = ImVec4(
        ((adapted >> 16) & 0xFF) / 255.0f,
        ((adapted >> 8) & 0xFF) / 255.0f,
        (adapted & 0xFF) / 255.0f,
        1.0f);

    MainUI::UpdateImGuiStyle();
}



// ═══════════════════════════════════════════════════════════
// 平台差异（仅 3 处）
// ═══════════════════════════════════════════════════════════

bool Application::PlatformInitWindow(const std::string& className) {
#if PLATFORM_WINDOWS
    if (!AppInit::InitWindowPlatform(className)) return false;
    try { winrt::init_apartment(); }
    catch (...) { OutputDebugStringA("winrt init failed\n"); }
    return true;
#else
    if (!InitWindowPlat(className)) return false;

    // ★ Linux 需要手动做 Windows 版 AppInit::InitWindowPlatform 里的事
    WindowAnimator::Get().Init(g_hWnd);
    WindowAnimator::Get().Reset();
    MainUI::g_NeedScrollToCurrent = true;

    // 恢复上次窗口位置
    int lastX = cfg.GetValue<int>("window_x", -1);
    int lastY = cfg.GetValue<int>("window_y", -1);
    if (lastX != -1 && lastY != -1) {
        RECT workArea = GetWorkAreaPlat();
        RECT winRect = GetWindowRectPlat(g_hWnd);
        int winWidth = winRect.right - winRect.left;
        int winHeight = winRect.bottom - winRect.top;
        lastX = (std::max)((int)workArea.left, (std::min)(lastX, (int)(workArea.right - winWidth)));
        lastY = (std::max)((int)workArea.top, (std::min)(lastY, (int)(workArea.bottom - winHeight)));
        MoveWindowPlat(g_hWnd, lastX, lastY);
    }

    WindowAnimator::Get().UpdateSide();
    MainUI::ApplyTheme(g_dark_mode.Get(), g_opacity);
    SetWindowAlpha(g_hWnd, 255);

    return true;
#endif
}

bool Application::PlatformReadyToRender() {
#if PLATFORM_WINDOWS
    if (!g_pd3dDevice || !g_pSwapChain || !g_mainRenderTargetView || !g_pd3dDeviceContext)
        return false;
    if (g_pd3dDevice->GetDeviceRemovedReason() != S_OK) {
        RecreateD3DDevice(g_hWnd);   // ★ 立刻恢复
        return false;
    }
    return true;
#else
    return true;
#endif
}


// ═══════════════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════════════

int Application::Run(int argc, char** argv) {
    (void)argc; (void)argv;

#if PLATFORM_WINDOWS
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        DWORD err = GetLastError();
        if (err != ERROR_ACCESS_DENIED) {
            // 不是 manifest 拦的 → 旧系统 → 降级
            HMODULE shcore = LoadLibraryW(L"shcore.dll");
            if (shcore) {
                typedef HRESULT(WINAPI* PFN_SetProcessDpiAwareness)(int);
                auto fn = (PFN_SetProcessDpiAwareness)GetProcAddress(shcore, "SetProcessDpiAwareness");
                if (fn) fn(2);   // 2 = PROCESS_PER_MONITOR_DPI_AWARE
                FreeLibrary(shcore);
            }
            // 极端老系统（Win7）再降一级
            // SetProcessDPIAware();  // 注释着，需要时打开
        }
    }

    g_hMutex = CreateMutexA(NULL, FALSE, "LazyMonkey666_VacuumMusicPlayer_Mutex");
    if (g_hMutex == NULL) { ShowMessageBox("错误", "程序创建失败"); return 1; }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        ShowMessageBox("提示", "程序已经在运行中");
        CloseHandle(g_hMutex);
        return 0;
    }
    SetCurrentProcessExplicitAppUserModelID(L"LazyMonkey666.VacuumMusicPlayer");
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        ShowMessageBox("错误", "WSAStartup 失败");
        return 1;
    }
#else
    if (!AcquireSingleInstanceLock()) { ShowMessageBox("提示", "程序已经在运行中"); return 0; }
    if (!InitNetwork()) { ShowMessageBox("错误", "网络初始化失败"); return 1; }
#endif

    RegisterAsyncHooks();

    if (!AppInit::InitCore()) return 1;
    if (!InitUI()) return 1;

    // 状态机三段回调
    g_sm.onTrackEnded = []() { AutoPlayNextSong(); };

    g_sm.onPlayFailed = []() {
        static int      consecutiveFails = 0;
        static uint64_t lastFailTime = 0;
        uint64_t now = GetTickCount64();
        if (now - lastFailTime > 5000) consecutiveFails = 0;
        lastFailTime = now;

        if (consecutiveFails < 10) {
            consecutiveFails++;
            std::thread([]() {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (g_hWnd) PostMessage(g_hWnd, WM_APP_SMTC_NEXT, 0, 0);
                }).detach();
        }
        else {
            consecutiveFails = 0;
            OutputDebugStringA("[onPlayFailed] 连续 10 首失败，停止\n");
        }
        };

    g_sm.onStateChanged = []() {
        const auto& s = g_sm.Snap();

        static std::vector<unsigned char> lastArt;
        if (s.albumArt != lastArt) {
            lastArt = s.albumArt;
            MainUI::ScheduleAlbumArtUpdate();
        }

        // ★ 专辑色：只记录目标，实际过渡在主循环推进
        if (g_enable_album_accent
            && !ThemePackManager::GetInstance().GetActive()
            && s.dominantColor != 0)
        {
            g_albumAccentTarget = s.dominantColor;
            g_albumAccentTargetValid = true;
        }
        };




    if (g_source) CurrentIndex = g_source->GetLastIndex();
    UpdateCurrentPlaying(CurrentIndex);

    int r = MainLoop();

    // Lua 插件必须早于 sol::state 和网络库销毁。
    ShutdownPlugins();

    CleanupNetwork();
#if PLATFORM_LINUX
    ReleaseSingleInstanceLock();
#endif
    return r;
}

// ═══════════════════════════════════════════════════════════
// 分步初始化
// ═══════════════════════════════════════════════════════════

void Application::ShutdownPlugins() {
    // g_source 是对 IMusicSource 的 shared_ptr，可能仍被后台 detached 线程持有。
    // 先置空并让插件管理器断开 Lua 引用，再销毁 sol::state。
    g_source.reset();
    if (m_plugins) m_plugins->ShutdownAll();
    m_plugins.reset();
    m_lua.reset();
    MainUI::g_renderFrameOverlay = nullptr;
}

bool Application::InitPlugins() {
    if (m_plugins) return true;
    try {
        m_lua = std::make_unique<sol::state>();
        m_plugins = std::make_unique<PluginManager>(*m_lua);

        std::vector<std::filesystem::path> candidates;
        const PathType executable = GetExecutablePath();
        if (!executable.empty()) {
            candidates.push_back(std::filesystem::path(executable).parent_path()
                / Utf8ToPath("plugins"));
        }
        candidates.push_back(std::filesystem::current_path() / "plugins");

        for (const auto& dir : candidates) {
            if (!std::filesystem::is_directory(dir)) continue;
            m_plugins->LoadAll(dir);
            break;
        }

        // 权限弹窗必须在帧内绘制，注册到 RenderFrame 的帧内钩子。
        MainUI::g_renderFrameOverlay = [this]() {
            if (m_plugins) m_plugins->RenderPermissionUI();
        };

        // SettingWindow 在 Application 构造时已生成来源单选，加载后刷新一次。
        Settings().RefreshMusicSources();
        return true;
    }
    catch (const std::exception& error) {
        OutputDebugStringA(("[Application] plugin init failed: "
            + std::string(error.what()) + "\n").c_str());
        m_plugins.reset();
        m_lua.reset();
        return false;
    }
}

bool Application::InitUI() {
    if (!PlatformInitWindow("VacuumMusicPlayer")) return false;
    m_hwnd = g_hWnd;

    InitHotkey(m_hwnd);
    InitSMTC(m_hwnd);
    PrepareImGui();
    AppInit::LoadTheme();

    if (ThemePackManager::GetInstance().GetActive()) {
        g_iconCache.clear();
        MainUI::UpdateImGuiStyle();
    }
    IconManager::GetInstance().Initialize();
    IconManager::GetInstance().SetThemeColor(g_iconColor);
    InitTaskbarProgress(m_hwnd);

    // 窗口尺寸记录（水平/垂直贴边动画要用）
    RECT rc = GetWindowRectPlat(m_hwnd);
    g_normalWidth = rc.right - rc.left;
    g_normalHeight = rc.bottom - rc.top;
    return true;
}

// ═══════════════════════════════════════════════════════════
// 主循环
// ═══════════════════════════════════════════════════════════

int Application::MainLoop() {
    MSG msg{};
    while (true) {

#if PLATFORM_LINUX
        LnxProcessTimers();
#endif

        if (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
#if PLATFORM_LINUX
            extern bool LnxProc(HWND, UINT, WPARAM, LPARAM);
            LnxProc(g_hWnd, msg.message, msg.wParam, msg.lParam);
#else
            TranslateMessage(&msg);
            DispatchMessage(&msg);
#endif
            continue;
        }
        // ═══════════════════════════════════════════════════════════
// 专辑色渐变推进（每帧）
// ═══════════════════════════════════════════════════════════
        {
            static uint32_t s_fromColor = 0;
            static uint32_t s_toColor = 0;
            static float    s_lerpT = 1.0f;
            static bool     s_animating = false;
            static auto     s_lastTick = std::chrono::steady_clock::now();
            static auto     s_lastAcrylic = std::chrono::steady_clock::now();

            constexpr float kTransitionSec = 0.45f;   // 过渡时长
            constexpr int   kAcrylicThrottleMs = 150;     // acrylic 节流

            // ① 检测新目标 → 启动过渡
            if (g_albumAccentTargetValid.Get()
                && g_enable_album_accent
                && !ThemePackManager::GetInstance().GetActive())
            {
                uint32_t target = g_albumAccentTarget.Get();
                if (target != 0 && target != s_toColor) {
                    s_fromColor = g_albumAccentRaw.Get();           // 从当前显示色起
                    if (s_fromColor == 0) s_fromColor = target;     // 首次：无渐变
                    s_toColor = target;
                    s_lerpT = 0.0f;
                    s_animating = true;
                }
            }

            // ② 推进插值
            if (s_animating) {
                auto now = std::chrono::steady_clock::now();
                float dt = std::chrono::duration<float>(now - s_lastTick).count();
                s_lastTick = now;
                if (dt <= 0.0f || dt > 0.2f) dt = 1.0f / 60.0f;     // 防大跳

                s_lerpT += dt / kTransitionSec;
                if (s_lerpT >= 1.0f) {
                    s_lerpT = 1.0f;
                    s_animating = false;
                }

                // ★ 关键：把插值后的颜色写回 g_albumAccentRaw
                g_albumAccentRaw = LerpColorRGB(s_fromColor, s_toColor, s_lerpT);
                g_accentFromAlbum = true;
                MainUI::UpdateImGuiStyle();

                // ③ acrylic 背景：节流更新（走 DWM，贵）
                if (!s_animating
                    || std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastAcrylic).count() >= kAcrylicThrottleMs)
                {
                    s_lastAcrylic = now;
                    MainUI::ApplyTheme(g_dark_mode.Get(), g_opacity);
                }
            }
        }

        if (g_needRestyleAccent) {
            g_needRestyleAccent = false;
            MainUI::UpdateImGuiStyle();

            static auto lastAcrylic = std::chrono::steady_clock::now();
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastAcrylic).count() > 300) {
                lastAcrylic = now;
                MainUI::ApplyTheme(g_dark_mode.Get(), g_opacity);
            }
        }

        if (g_needUpdateStyle) {
            g_needUpdateStyle = false;

            // ① 先清图标缓存（这里只丢指针，IconManager 负责 Release）
            g_iconCache.clear();
            IconManager::GetInstance().SetThemeColor(g_iconColor);

            // ② 让 DWM 先稳一下，再改 acrylic
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            MainUI::ApplyTheme(g_dark_mode.Get(), g_opacity);
            MainUI::UpdateImGuiStyle();

            if (ThemePackManager::GetInstance().GetActive() || !g_enable_album_accent) {
                g_accent = ImVec4(0.29f, 0.56f, 0.85f, 1.0f);   // 默认蓝
                MainUI::UpdateImGuiStyle();
            }

            // ③ 改完 acrylic 再等 DWM 完成重排，期间不渲染
            std::this_thread::sleep_for(std::chrono::milliseconds(150));

            // ④ 若 DWM 重排把 device 弄丢了，这里主动恢复
#if PLATFORM_WINDOWS
            if (g_pd3dDevice && g_pd3dDevice->GetDeviceRemovedReason() != S_OK) {
                RecreateD3DDevice(g_hWnd);
            }
#endif

            continue;   // ★ 本帧不渲染，直接进入下一轮
        }



        AsyncEventManager::GetInstance().DrainMainThread();
        if (m_plugins) m_plugins->DrainMainThread();

        // 播放进度
        if (g_sm.IsPlaying() && ActiveBackend() && ActiveBackend()->IsLoaded())
            g_sm.UpdatePosition(ActiveBackend()->GetPositionMs());

        // 歌词滚动
        if (ActiveBackend() && ActiveBackend()->IsLoaded()) {
            int idx = PsCurrentLyricIndex();
            if (idx != g_currentLyricIndex) {
                g_currentLyricIndex = idx;
                g_needScrollToLyric = true;
            }
        }

        // 服务 Tick（每秒）
        if (++m_counter >= 60) m_counter = 0;
        if (m_counter == 0)
            PlaybackServiceRegistry::GetInstance().Tick(PsPositionMs(), PsIsPlaying());

        // 隐藏窗口降帧
        if (WindowAnimator::Get().IsHidden() && !WindowAnimator::Get().IsAnimating()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        if (!PlatformReadyToRender()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

#if PLATFORM_LINUX
        LnxPollEvents();
        LnxPollMouse();
        LnxPollX11Events();
        LnxBeginFrame();
#else
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
#endif

        MainUI::RenderFrame(m_counter, m_settings);

#if PLATFORM_WINDOWS
        const float clear[4] = { 0, 0, 0, 0 };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, NULL);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        HRESULT hr = g_pSwapChain->Present(1, 0);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            OutputDebugStringA("[D3D] Device removed on Present, recreating\n");
            RecreateD3DDevice(g_hWnd);
        }
#else
        LnxEndFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
#endif


        if (m_quit) break;
    }

#if PLATFORM_WINDOWS
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    if (g_mainRenderTargetView) g_mainRenderTargetView->Release();
    if (g_pSwapChain)           g_pSwapChain->Release();
    if (g_pd3dDeviceContext)    g_pd3dDeviceContext->Release();
    if (g_pd3dDevice)           g_pd3dDevice->Release();

    CleanupWindowPlat();
#endif
    return 0;
}
