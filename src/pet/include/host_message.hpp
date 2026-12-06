#pragma once

// platform 与 pet 用同一字符串注册窗口消息, 两端必须一致
inline constexpr wchar_t kShutdownMessage[] = L"LingbanShutdown";
inline constexpr wchar_t kProactiveNowMessage[] = L"LingbanProactiveNow";
