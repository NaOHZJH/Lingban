#pragma once

#include "../pet/include/log.hpp"
#include <functional>

// 任务栏托盘图标: 右键菜单 设置/退出, 消息由 platform 的消息循环派发
class Tray
{
  public:
    Tray(Log &logger, std::function<void()> onSettings, std::function<void()> onExit);
    ~Tray();
    bool getStatus() const { return ready; }

  private:
    bool ready = false;
};
