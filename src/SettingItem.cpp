#include "pch.h"
#include "SettingItem.h"
#include "ManageConfig.h"
#include <string>
#include <MusicSource.h>   // ★ 需要完整定义（AddSettings 调用）

// 在线歌词开关的存取函数定义在 AppState.h（此处只前向声明，避免符号冲突）。
bool GetEnableOnlineLyrics();
void SetEnableOnlineLyrics(bool value);

// 开关：用网易云匿名 API 替换当前曲目歌词。
class SettingOnlineLyricsItem : public SettingItemBase {
public:
    void render() override {
        bool value = GetEnableOnlineLyrics();
        if (ImGui::Checkbox("用网易云匿名 API 获取歌词", &value)) {
            SetEnableOnlineLyrics(value);
            save();
        }
        ImGui::TextDisabled("  按标题/歌手匹配；拉不到则保留本地歌词");
        ImGui::Separator();
    }
    void save() override {
        ManageConfig::GetInstance().SetValue("enable_online_lyrics", GetEnableOnlineLyrics());
        ManageConfig::GetInstance().Save();
    }
    void load() override {
        SetEnableOnlineLyrics(ManageConfig::GetInstance().GetValue<bool>("enable_online_lyrics", true));
    }
};

// ── 全局（非源）设置变量保持不变 ──
static int         g_acrylic_opacity = 128;
static std::string g_amllAddress = "ws://localhost:11144/";
static std::string g_themeStyle = "System";
static bool        g_enableSnapToEdge = true;
static std::string g_playmode = "local";
static bool        g_enable_cache_limit = true;
static int         g_cache_limit_mb = 2048;
static bool        g_enable_lyric_translate_split = true;
static std::string g_activeThemeZip = "";
static bool g_enable_album_accent = false;


SettingWindow::SettingWindow()
    : cfg(ManageConfig::GetInstance())
{
    ManageConfig::GetInstance().Load();

    // 播放来源 radio 从注册表动态生成（源显示名 → 实际 id）
    std::vector<std::pair<std::string, std::string>> PlayModeOptions;
    for (const auto& d : MusicSourceRegistry::GetInstance().GetDescriptors())
        PlayModeOptions.emplace_back(d.displayName, d.id);
    if (PlayModeOptions.empty()) {
        PlayModeOptions = { {"本地播放", "local"}, {"在线（网易云）", "online"} };
    }

    // ── 通用 ──
    SettingCategory general("通用");
    auto playModeItem = std::make_unique<SettingItemRadio>(
        g_playmode, "play_mode", "播放来源", PlayModeOptions);
    m_playModeItem = playModeItem.get();
    general.items.push_back(std::move(playModeItem));
    general.items.push_back(std::make_unique<SettingItem<bool>>(
        g_enable_cache_limit, "enable_cache_limit", "开启缓存限制"));
    general.items.push_back(std::make_unique<SettingItem<int>>(
        g_cache_limit_mb, "cache_limit_mb", "缓存大小限制(MB)", 512, 8192));
    categories_.push_back(std::move(general));

    // ── 歌词 ──
    SettingCategory lyric("歌词");
    lyric.items.push_back(std::make_unique<SettingItemText>(
        g_amllAddress, "amll_address", "AMLL 音乐播放器地址"));
    lyric.items.push_back(std::make_unique<SettingItem<bool>>(
        g_enable_lyric_translate_split, "enable_lyric_translate_split",
        "允许在连接 AMLL 后自动分割翻译\n中文歌建议关闭，英文歌保持开启"));
    lyric.items.push_back(std::make_unique<SettingOnlineLyricsItem>());
    categories_.push_back(std::move(lyric));

    // ── 外观 ──
    SettingCategory appearance("外观");
    appearance.items.push_back(std::make_unique<SettingItemText>(
        g_activeThemeZip, "active_theme_zip", "主题压缩包路径", "*.zip"));
    appearance.items.push_back(std::make_unique<SettingItem<int>>(
        g_acrylic_opacity, "acrylic_opacity", "亚克力透明度", 1, 255));
    appearance.items.push_back(std::make_unique<SettingItem<bool>>(
        g_enableSnapToEdge, "enable_snap_to_edge", "启用窗口贴边停靠"));
    {
        std::vector<std::pair<std::string, std::string>> themeOptions = {
            {"深色", "Dark"}, {"浅色", "Light"}, {"跟随系统", "System"}
        };
        appearance.items.push_back(std::make_unique<SettingItemRadio>(
            g_themeStyle, "theme_style", "主题风格", themeOptions));
    }
    appearance.items.push_back(std::make_unique<SettingItem<bool>>(
        g_enable_album_accent, "enable_album_accent",
        "主题色跟随专辑图\n（使用主题包时无效）"));

    categories_.push_back(std::move(appearance));

    // ── 关于 ──
    SettingCategory about("关于");
    about.items.push_back(std::make_unique<SettingItemAbout>("about", "关于"));
    categories_.push_back(std::move(about));

    for (auto& catAll : categories_)
        for (auto& item : catAll.items) item->load();
}

void SettingWindow::RefreshMusicSources() {
    if (!m_playModeItem) return;

    std::vector<std::pair<std::string, std::string>> options;
    for (const auto& descriptor : MusicSourceRegistry::GetInstance().GetDescriptors()) {
        options.emplace_back(descriptor.displayName, descriptor.id);
    }
    if (options.empty()) {
        options = { {"本地播放", "local"}, {"在线（网易云）", "online"} };
    }
    m_playModeItem->SetOptions(options);
}

// ═══════════════════════════════════════════════════════════
// ★ 首次打开设置时，为每个注册源生成"播放源：{displayName}"分类
// ═══════════════════════════════════════════════════════════
void SettingWindow::BuildSourceCategories() {
    if (m_sourcesBuilt) return;
    m_sourcesBuilt = true;

    // 获取当前配置里的激活源 ID（比如 "online"）
    std::string activeId = ManageConfig::GetInstance().GetValue<std::string>("play_mode", "local");
    int insertAt = 1;

    for (const auto& d : MusicSourceRegistry::GetInstance().GetDescriptors()) {
        auto instance = d.creator();
        if (!instance) continue;

        std::vector<std::unique_ptr<SettingItemBase>> items;
        instance->AddSettings(items);

        // ★ 核心：这里就是生成按钮的地方
        if (d.id == activeId && instance->HasWindow()) {
            std::string btnLabel = "打开 " + std::string(instance->DisplayName()) + " 面板 / 登录";
            items.push_back(std::make_unique<SettingItemButton>(
                btnLabel,
                [this]() {
                    if (m_activeSource && m_activeSource->HasWindow()) {
                        m_activeSource->ShowWindow();
                    }
                }
            ));
        }

        instance.reset();

        if (items.empty()) continue;

        SettingCategory cat("播放源：" + d.displayName);
        for (auto& item : items) {
            item->load();
            cat.items.push_back(std::move(item));
        }

        categories_.insert(categories_.begin() + insertAt, std::move(cat));
        m_sourceSlots.push_back({ d.id, d.displayName, insertAt });
        insertAt++;
    }
}

void SettingWindow::render() {
    if (!open_) return;
    if (m_sourceDirty) {
        RebuildSourceCategory();
        m_sourceDirty = false;
    }

    BuildSourceCategories();       // ★ 懒构建（幂等，只跑一次）

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(700, 230), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("设置", &open_, ImGuiWindowFlags_NoResize)) {
        ImGui::End();
        return;
    }

    // 当前生效的源（从 config 的 play_mode 判断）
    std::string activeId = ManageConfig::GetInstance()
        .GetValue<std::string>("play_mode", "local");

    ImGui::BeginChild("Categories", ImVec2(150, 0), true);
    for (int i = 0; i < (int)categories_.size(); ++i) {
        // 判断是否是激活源的分类
        bool isActive = false;
        for (const auto& slot : m_sourceSlots) {
            if (slot.categoryIndex == i && slot.id == activeId) {
                isActive = true;
                break;
            }
        }

        std::string label = categories_[i].name;
        if (isActive) label = " > " + label;

        if (ImGui::Selectable(label.c_str(), selectedCategory_ == i))
            selectedCategory_ = i;
    }
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("Settings",
        ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 10), true);
    if (selectedCategory_ >= 0 && selectedCategory_ < (int)categories_.size()) {
        auto& cat = categories_[selectedCategory_];
        ImGui::Text("【%s】", cat.name.c_str());
        ImGui::Separator();
        for (auto& item : cat.items) { item->render(); ImGui::Spacing(); }
        ImGui::Spacing();
    }
    ImGui::EndChild();

    // 保存按钮（不变）
    float bw = 100.0f, bh = ImGui::GetFrameHeight();
    float sp = ImGui::GetStyle().ItemSpacing.x;
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    ImGui::SetCursorScreenPos(ImVec2(
        wp.x + ws.x - bw - sp - 10, wp.y + ws.y - bh - 10));
    if (ImGui::Button("保存设置", ImVec2(bw, bh))) {
        for (auto& catAll : categories_)
            for (auto& item : catAll.items) item->save();
        ManageConfig::GetInstance().Save();
        SaveAndRestart();
    }
    ImGui::End();
}


// 动态重建左侧列表分类
void SettingWindow::RebuildSourceCategory() {
    // 记住当前选中的分类名
    std::string curName;
    if (selectedCategory_ >= 0 && selectedCategory_ < (int)categories_.size())
        curName = categories_[selectedCategory_].name;

    // 移除旧的源分类
    if (m_sourceCategoryIndex >= 0 && m_sourceCategoryIndex < (int)categories_.size()) {
        categories_.erase(categories_.begin() + m_sourceCategoryIndex);
        m_sourceCategoryIndex = -1;
    }

    // 构建新的源分类
    if (m_source) {
        SettingCategory sc("当前播放源");

        // 1. 收集音源自己的纯配置项
        m_source->AddSettings(sc.items);

        // 2. 动态追加安全按钮
        if (m_source->HasWindow()) {
            sc.items.push_back(std::make_unique<SettingItemButton>(
                "打开 " + std::string(m_source->DisplayName()) + " 面板 / 登录",
                [this]() {
                    if (m_source && m_source->HasWindow()) {
                        m_source->ShowWindow();
                    }
                }
            ));
        }

        if (!sc.items.empty()) {
            categories_.insert(categories_.begin() + 1, std::move(sc));
            m_sourceCategoryIndex = 1;
        }
    }

    // 恢复选中状态
    for (int i = 0; i < (int)categories_.size(); ++i) {
        if (categories_[i].name == curName) { selectedCategory_ = i; break; }
    }
}