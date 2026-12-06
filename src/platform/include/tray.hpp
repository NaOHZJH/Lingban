#pragma once

#include "log.hpp"
#include <functional>

// 任务栏托盘图标: 右键菜单 设置/主动搭话/现在说一句/退出, 消息由 platform 的消息循环派发。
// 主动搭话相关回调为空时, 菜单里不出现对应项。
class Tray
{
  public:
    Tray(Log &logger, std::function<void()> onSettings, std::function<void()> onExit,
         std::function<bool()> proactiveEnabled = {}, std::function<void(bool)> onProactiveToggle = {},
         std::function<void()> onSpeakNow = {});
    ~Tray();
    bool getStatus() const { return ready; }

  private:
    bool ready = false;
};
