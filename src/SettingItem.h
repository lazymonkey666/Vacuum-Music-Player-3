#pragma once
#include <platform/platform.h>
#include <vector>
#include <string>
#include <functional>
#include <imgui/imgui.h>
#include <memory>
#include <sstream>
#include <type_traits>
#include "ManageConfig.h"
#include <cstdio>
#include <typeinfo>

// ★ 前向声明，避免与 MusicSource.h 循环
class IMusicSource;

// forward declare PickFolderDialog (avoid including .cpp). Do not repeat default parameter here.
#include <typeinfo>


// 基础设置项
struct SettingItemBase {
    virtual ~SettingItemBase() = default;
    virtual void render() = 0;
    virtual void save() = 0;
    virtual void load() = 0;
};


// (移除全局 char 缓冲区，使用 std::string 在实现文件中管理)

inline bool InputTextWithBrowse(const char* label, char* buf, size_t bufSize, const char* buttonLabel = "浏览") {
    bool changed = false;
   
    ImGui::PushID(label);
    ImGui::InputText("##path", buf, bufSize);
    ImGui::SameLine();
    if (ImGui::Button(buttonLabel)) {
        std::string folder = PickFolderDialog(NULL);  // 使用 NULL 或者传入合适的 HWND
        if (!folder.empty()) {
            std::snprintf(buf, bufSize, "%s", folder.c_str());
            changed = true;        }
    }
    ImGui::PopID();
    // 可选：显示label（如果不想重复显示，可以把label作为之前的文本）
    
    return changed;
}

// 具体设置项模板
template<typename T>
struct SettingItem : SettingItemBase {
    T& value;
    const char* name; // 保存用的键
    const char* label;
    std::function<void()> onRender = nullptr; // 自定义绘制

    SettingItem(T& val, const char* key, const char* lbl) : value(val), name(key), label(lbl) {}

    // trait to detect if T is streamable to ostream
    template<typename U, typename = void>
    struct is_streamable : std::false_type {};

    template<typename U>
    struct is_streamable<U, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<U>())>> : std::true_type {};

    void render() override {
        if (onRender) {
            onRender();
            return;
        }

        std::string out;

        if constexpr (std::is_arithmetic_v<T>) {
            out = std::to_string(value);
        } else if constexpr (std::is_same_v<T, std::string>) {
            out = value;
        } else if constexpr (is_streamable<T>::value) {
            std::ostringstream ss;
            ss << value;
            out = ss.str();
        } else {
            // Fallback: use type name and address
            std::ostringstream ss;
            ss << "<" << typeid(T).name() << ">";
            out = ss.str();
        }

        ImGui::Text("%s: %s", label, out.c_str());
    }
    void save() override { ManageConfig::GetInstance().SetValue(name, value); ManageConfig::GetInstance().Save(); }
    void load() override { /* 后续实现 */ }
};

// 特化 bool
template<>
struct SettingItem<bool> : SettingItemBase {
    bool& value;
    const char* name;
    const char* label;
    SettingItem(bool& val, const char* key, const char* lbl) : value(val), name(key), label(lbl) {}
    void render() override {  ImGui::Checkbox(label, &value); ImGui::Separator();}
    void save() override { ManageConfig::GetInstance().SetValue(name, value); ManageConfig::GetInstance().Save(); }
    void load() override { value = ManageConfig::GetInstance().GetValue<bool>(name, value); }
};

// 特化 int
template<>
struct SettingItem<int> : SettingItemBase {
    int& value;
    const char* name;
    const char* label;
    int minValue, maxValue;
    SettingItem(int& val, const char* key, const char* lbl, int mn = 0, int mx = 100) : value(val), name(key), label(lbl), minValue(mn), maxValue(mx) {}
    void render() override { ImGui::Text(label); std::string tmp = label;  ImGui::SliderInt(("##" + tmp).c_str(), &value, minValue, maxValue); ImGui::Separator(); }
    void save() override { ManageConfig::GetInstance().SetValue(name, value); ManageConfig::GetInstance().Save(); 
    }
    void load() override { value = ManageConfig::GetInstance().GetValue<int>(name, value); }
};
//文件选择框
template<>
struct SettingItem<std::string> : SettingItemBase {
    std::string& value;
    const char* name;
    const char* label;
    SettingItem(std::string& val, const char* key, const char* lbl) : value(val), name(key), label(lbl) {}
    void render() override {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "%s", value.c_str());
        ImGui::Text(label);
        if (InputTextWithBrowse(label, buf, sizeof(buf))) {
            value = buf;
        }
        ImGui::Separator();
    }
    void save() override { ManageConfig::GetInstance().SetValue(name, value); ManageConfig::GetInstance().Save(); }
    void load() override { value = ManageConfig::GetInstance().GetValue<std::string>(name, value); }
};

struct SettingItemText : SettingItemBase {
    std::string& value;
    const char* name;
    const char* label;
    std::string fileFilter; // 新增：如果是文件浏览，填入过滤后缀（如 "*.zip"），为空则只是普通文本框

    SettingItemText(std::string& val, const char* key, const char* lbl, const char* filter = "")
        : value(val), name(key), label(lbl), fileFilter(filter) {}

    void render() override {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "%s", value.c_str());
        ImGui::Text(label);
        
        if (!fileFilter.empty()) {
            // 带有“浏览”按钮的输入框
            ImGui::PushID(name);
            if (ImGui::InputText("##path", buf, sizeof(buf))) {
                value = buf;
            }
            ImGui::SameLine();
            if (ImGui::Button("浏览...")) {
                std::string title = "选择 " + std::string(label);
                std::string path = PickFileDialog(NULL, fileFilter, title);
                if (!path.empty()) {
                    value = path;
                }
            }
            ImGui::PopID();
        }
        else {
            // 普通的文本输入框
            std::string tmp = label;
            if (ImGui::InputText(("##" + tmp).c_str(), buf, sizeof(buf))) {
                value = buf;
            }
        }
        ImGui::Separator();
    }

    void save() override {
        ManageConfig::GetInstance().SetValue(name, value);
        ManageConfig::GetInstance().Save();
    }

    void load() override {
        value = ManageConfig::GetInstance().GetValue<std::string>(name, value);
    }
};

// 字符串下拉选择（Combo 框）—— 支持显示名与实际值分离
// 字符串下拉选择（Combo 框）—— 支持显示名与实际值分离
struct SettingItemStringChoice : SettingItemBase {
    std::string& value;                // 实际保存的值（如 "Dark"）
    const char* name;                  // 配置文件中的键名
    const char* label;                 // 设置项显示标题（中文）

    std::vector<std::string> displayOptions;   // 显示给用户的文本（如 "深色"）
    std::vector<std::string> valueOptions;     // 对应的实际值（如 "Dark"）

    // 构造函数：传入 options 映射表，每个 pair 为 {显示文本, 实际值}
    SettingItemStringChoice(std::string& val, const char* key, const char* lbl,
        const std::vector<std::pair<std::string, std::string>>& opts)
        : value(val), name(key), label(lbl) {
        for (const auto& p : opts) {
            displayOptions.push_back(p.first);
            valueOptions.push_back(p.second);
        }
        load(); // 加载配置文件中的值
    }

    void render() override {
        ImGui::Text("%s", label);
        // 根据当前的 value 找到对应的显示索引
        int currentIndex = 0;
        for (size_t i = 0; i < valueOptions.size(); ++i) {
            if (value == valueOptions[i]) {
                currentIndex = static_cast<int>(i);
                break;
            }
        }

        // 每次渲染时动态构建指针数组，确保指针有效
        std::vector<const char*> displayPtrs;
        displayPtrs.reserve(displayOptions.size());
        for (const auto& opt : displayOptions) {
            displayPtrs.push_back(opt.c_str());
        }

        std::string comboId = "##" + std::string(label);
        if (ImGui::Combo(comboId.c_str(), &currentIndex, displayPtrs.data(), static_cast<int>(displayPtrs.size()))) {
            if (currentIndex >= 0 && currentIndex < static_cast<int>(valueOptions.size())) {
                value = valueOptions[currentIndex];
            }
        }
        ImGui::Separator();
    }

    void save() override {
        ManageConfig::GetInstance().SetValue(name, value);
        ManageConfig::GetInstance().Save();
    }

    void load() override {
        std::string loaded = ManageConfig::GetInstance().GetValue<std::string>(name, value);
        // 验证加载的值是否在 valueOptions 中，否则回退到第一个
        bool found = false;
        for (const auto& v : valueOptions) {
            if (loaded == v) {
                found = true;
                break;
            }
        }
        value = found ? loaded : (valueOptions.empty() ? "" : valueOptions[0]);
    }
};

// 单选按钮组（适合选项少的情况）—— 支持显示名与实际值分离
struct SettingItemRadio : SettingItemBase {
    std::string& value;
    const char* name;
    const char* label;
    std::vector<std::string> displayOptions;
    std::vector<std::string> valueOptions;

    SettingItemRadio(std::string& val, const char* key, const char* lbl,
        const std::vector<std::pair<std::string, std::string>>& opts)
        : value(val), name(key), label(lbl) {
        SetOptions(opts);
    }

    void SetOptions(const std::vector<std::pair<std::string, std::string>>& opts) {
        displayOptions.clear();
        valueOptions.clear();
        for (const auto& p : opts) {
            displayOptions.push_back(p.first);
            valueOptions.push_back(p.second);
        }
        load();
    }

    void render() override {
        ImGui::Text("%s", label);
        for (size_t i = 0; i < displayOptions.size(); ++i) {
            bool selected = (value == valueOptions[i]);
            if (ImGui::RadioButton(displayOptions[i].c_str(), selected)) {
                value = valueOptions[i];
            }
            if (i != displayOptions.size() - 1) ImGui::SameLine();
        }
        ImGui::Separator();
    }

    void save() override {
        ManageConfig::GetInstance().SetValue(name, value);
        ManageConfig::GetInstance().Save();
    }

    void load() override {
        std::string loaded = ManageConfig::GetInstance().GetValue<std::string>(name, value);
        bool valid = false;
        for (const auto& v : valueOptions) {
            if (loaded == v) { valid = true; break; }
        }
        value = valid ? loaded : (valueOptions.empty() ? "" : valueOptions[0]);
    }
};

// 关于信息设置项（只读，不保存任何配置）
struct SettingItemAbout : SettingItemBase {
    const char* name;   // 配置键名（实际不使用，但为兼容可传空）
    const char* label;  // 显示标题（如 "关于"）

    SettingItemAbout(const char* key, const char* lbl) : name(key), label(lbl) {}

    void render() override {
        static TextureHandle iconSRV = nullptr;      // ← ID3D11ShaderResourceView* → TextureHandle
        static int iconWidth = 0, iconHeight = 0;

        if (!iconSRV) {
            // 直接接收返回值
            iconSRV = LoadAppIcon(&iconWidth, &iconHeight);
            if (!iconSRV) {
                ImGui::Text("(图标加载失败)");
            }
        }

        if (iconSRV) {
            float displaySize = 64.0f;
            if (iconWidth > 0 && iconHeight > 0) {
                float ratio = (float)iconWidth / iconHeight;
                ImGui::Image((ImTextureID)iconSRV, ImVec2(displaySize * ratio, displaySize));
            }
            else {
                ImGui::Image((ImTextureID)iconSRV, ImVec2(64, 64));
            }
        }
        std::string version = GetFileVersionString();
        std::string realVersionDisplay = "版本:" + version;
        ImGui::Text("Vacuum Music Player 3");
        ImGui::Text(realVersionDisplay.c_str());          // 你可以从资源或宏读取版本号
        ImGui::Text("作者: lazymonkey666");
        if (ImGui::Button("本产品遵循GPL-3.0 or later许可证")) {
            OpenUrlInBrowser("https://www.gnu.org/licenses/gpl-3.0.html");
        }
        ImGui::Separator();

        // GitHub 仓库链接（可点击）
        if (ImGui::Button("仓库链接")) {
            OpenUrlInBrowser("https://github.com/lazymonkey666/Vacuum-Music-Player-3/");
        }
        if (ImGui::Button("作者链接")) {
            OpenUrlInBrowser("https://github.com/lazymonkey666");
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        ImGui::Separator();
    }

    void save() override {
        // 关于页面不需要保存任何配置，空实现
    }

    void load() override {
        // 无需加载配置
    }
};

// 设置分类
struct SettingCategory {
    std::string name;
    std::vector<std::unique_ptr<SettingItemBase>> items;

    explicit SettingCategory(std::string n) : name(std::move(n)) {}
};

class SettingWindow {
public:
    SettingWindow();
    void render();
    void setOpen(bool open) { open_ = open; }
    bool isOpen() const { return open_; }
    void RefreshMusicSources();

    // 保留接口兼容，用于将来（暂只作为激活源标记，主要靠 config 判断）
    void setSource(IMusicSource* src) { m_activeSource = src; }

private:
    void BuildSourceCategories();      // ★ 首次打开时懒构建
    void RebuildSourceCategory();

    ManageConfig& cfg;
    std::vector<SettingCategory> categories_;
    SettingItemRadio* m_playModeItem = nullptr;
    bool open_ = false;
    int  selectedCategory_ = 0;

    // ★ 每个已注册源对应一个槽位（仅存元数据，实例是临时的）
    struct SourceSlot {
        std::string id;
        std::string displayName;
        int categoryIndex = -1;        // 在 categories_ 中的位置
    };
    std::vector<SourceSlot> m_sourceSlots;
    bool m_sourcesBuilt = false;       // 只构建一次

    IMusicSource* m_activeSource = nullptr;

    IMusicSource* m_source = nullptr;
    bool          m_sourceDirty = false;
    int           m_sourceCategoryIndex = -1;
};

// 按钮设置项（点击触发回调）
struct SettingItemButton : SettingItemBase {
    std::string label;
    std::function<void()> onClick;

    SettingItemButton(std::string lbl, std::function<void()> cb)
        : label(std::move(lbl)), onClick(std::move(cb)) {}

    void render() override {
        if (ImGui::Button(label.c_str())) {
            if (onClick) onClick();
        }
        ImGui::Separator();
    }
    void save() override {}
    void load() override {}
};