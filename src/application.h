#pragma once
#include <platform/platform.h>
#include <SettingItem.h>

#include <memory>

class PluginManager;
namespace sol { class state; }

class Application {
public:
    static Application& Get();
    ~Application();
    int  Run(int argc, char** argv);
    bool InitPlugins();
    void ShutdownPlugins();
    void RequestQuit() { m_quit = true; }
    WindowHandle  Hwnd()     const { return m_hwnd; }
    SettingWindow& Settings() { return m_settings; }

private:
    Application() = default;
    bool InitConfig();
    bool InitUI();
    int  MainLoop();
    bool PlatformInitWindow(const std::string& className);
    bool PlatformReadyToRender();

    WindowHandle  m_hwnd = nullptr;
    SettingWindow m_settings;
    int  m_counter = 0;
    bool m_quit = false;

    // 声明顺序保证销毁时先 PluginManager，后 sol::state。
    std::unique_ptr<sol::state> m_lua;
    std::unique_ptr<PluginManager> m_plugins;
};
