#pragma once

#include "../pet/include/log.hpp"
#include "settings.hpp"

#include <filesystem>
#include <functional>
#include <vector>
#include <windows.h>

// 原生 Win32 控件的设置窗口; 保存成功并落盘后才回调 onSaved(由调用方重启子进程)
class SettingsWindow
{
  public:
    SettingsWindow(Log &logger, SettingsPaths paths, std::filesystem::path assetsDirectory,
                   std::function<void(const Settings &)> onSaved);
    ~SettingsWindow();
    SettingsWindow(const SettingsWindow &) = delete;
    SettingsWindow &operator=(const SettingsWindow &) = delete;

    void open(); // 没有窗口就创建, 已有则前置

  private:
    bool create();
    void buildControls();
    void load();
    void selectProvider(int index, bool keepModel);
    void browsePet();
    void browseCharacter();
    void refreshCharacters(const std::filesystem::path &select);
    void updateCharacterControls();
    std::filesystem::path selectedCharacter() const;
    void save();

    HWND control(int id) const { return GetDlgItem(window, id); }
    void setText(int id, const std::wstring &text) const;
    std::wstring text(int id) const;
    int scale(int value) const;

    static LRESULT CALLBACK forward(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handle(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

    Log &logger;
    SettingsPaths paths;
    std::filesystem::path assets;
    std::function<void(const Settings &)> onSaved;

    HWND window = nullptr;
    HFONT font = nullptr;
    int dpi = 96;
    Settings settings;
    std::vector<std::filesystem::path> pets; // 下拉框顺序, 与选中索引对应
    std::vector<std::filesystem::path> characters;   // 索引 0 为空路径（不使用角色卡）
    std::vector<std::wstring> characterLabels;
    bool characterSelectionChanged = false;
};
