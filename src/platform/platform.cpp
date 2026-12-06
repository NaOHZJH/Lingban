#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>

#include "host_message.hpp"
#include "include/process.hpp"
#include "include/service.hpp"
#include "include/settings.hpp"
#include "include/settings_window.hpp"
#include "include/tray.hpp"
#include "log.hpp"

#include <filesystem>
#include <string>

namespace
{
std::filesystem::path executableDir()
{
    wchar_t buffer[MAX_PATH] = L"";
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return std::filesystem::path(std::wstring(buffer, length)).parent_path();
}
} // namespace

int main()
{
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // 文件夹选择框要求单元线程

    Log logger;
    const std::filesystem::path dir = executableDir();
    const std::filesystem::path assets = dir / L"assets";
    const SettingsPaths paths = resolvePaths();

    Job job; // platform 崩溃时由系统连带结束子进程
    Process service;
    Process pet;
    int servicePort = 0;
    Settings settings = load(paths);

    const std::wstring session = L"platform_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
    const auto startPet = [&] {
        std::filesystem::path target = settings.pet;
        if (isPetDirectory(target) == false)
        {
            const auto candidates = petDirectories(assets, settings); // 首次运行/目录被删: 退回内置素材
            target = candidates.empty() ? std::filesystem::path() : candidates.front();
        }
        if (target.empty())
        {
            logger.error("Platform", "No pet assets under " + assets.string());
            return;
        }
        if (pet.start(quotePath(dir / L"pet.exe") + L" " + quotePath(target) + L" " + session, dir))
            job.assign(pet.native());
        else
            logger.error("Platform", "Failed to start pet.exe: " + std::to_string(GetLastError()));
    };

    bool quit = false;
    SettingsWindow window(logger, paths, assets, [&](const Settings &saved) {
        const bool restartService = serviceSettingsChanged(settings, saved);
        const bool restartPet = settings.pet.lexically_normal() != saved.pet.lexically_normal();
        settings = saved;
        // 只重启受影响的部分: 换形象不打断 AI 会话
        if (restartPet)
            platform::stopPet(pet, logger);
        if (restartService)
        {
            platform::stopService(service, servicePort, logger);
            platform::startService(service, job, logger, dir, servicePort);
        }
        if (restartPet)
            startPet();
    });

    // 托盘切换主动搭话: 只改客户端偏好, pet 约 1s 内轮询到, 不需要重启
    const auto setProactive = [&](bool enabled) {
        if (settings.proactiveEnabled == enabled)
            return;
        Settings next = settings;
        next.proactiveEnabled = enabled;
        std::wstring error;
        if (saveState(paths, next, error))
        {
            settings = next;
            logger.info("Platform", enabled ? "Proactive chat enabled" : "Proactive chat disabled");
        }
        else
        {
            logger.warning("Platform", "Failed to save proactive setting");
        }
    };

    Tray tray(logger, [&] { window.open(); }, [&] { quit = true; },
              [&] { return settings.proactiveEnabled; }, setProactive,
              [&] { postToWindows(pet.processId(), RegisterWindowMessageW(kProactiveNowMessage)); });
    if (tray.getStatus() == false)
        logger.error("Platform", "Tray unavailable");

    platform::startService(service, job, logger, dir, servicePort); // 服务先起, 桌宠扫不到会自己重扫
    startPet();

    MSG message{};
    while (quit == false)
    {
        HANDLE waitHandle = pet.native();
        const DWORD count = waitHandle != nullptr ? 1 : 0;
        const DWORD waited =
            MsgWaitForMultipleObjects(count, count != 0 ? &waitHandle : nullptr, FALSE, INFINITE, QS_ALLINPUT);
        if (count != 0 && waited == WAIT_OBJECT_0)
        {
            quit = true; // 桌宠自己退出了(比如按 Esc): platform 一起收摊
            break;
        }
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                quit = true;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    // 先给桌宠机会自己收尾, 再结束服务, Job 句柄兜底
    platform::stopPet(pet, logger);
    platform::stopService(service, servicePort, logger);
    CoUninitialize();
    return 0;
}
