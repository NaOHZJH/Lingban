#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>

#include "include/process.hpp"
#include "include/service.hpp"
#include "include/settings.hpp"
#include "include/settings_window.hpp"
#include "include/tray.hpp"
#include "log.hpp"

#include <filesystem>
#include <future>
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
    // 单实例：第二个 platform 会再拉一套 pet/service，且第二个 pet 可能连到
    // 第一个服务，切人格时清空第一个实例的会话。
    SetLastError(0);
    HANDLE instanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\LingbanPlatformInstance");
    if (instanceMutex == nullptr)
    {
        MessageBoxW(nullptr, L"无法创建单实例锁，程序退出。", L"灵伴", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        MessageBoxW(nullptr, L"灵伴已在运行。", L"灵伴", MB_OK | MB_ICONINFORMATION);
        CloseHandle(instanceMutex);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // 文件夹选择框要求单元线程

    Log logger;
    const std::filesystem::path dir = executableDir();
    const std::filesystem::path assets = dir / L"assets";
    const SettingsPaths paths = resolvePaths();

    Job petJob;     // platform 崩溃时由系统连带结束 pet
    Job serviceJob; // 服务单独一 Job，重启时可先整树回收 onefile 父/子进程
    Process service;
    Process pet;
    int servicePort = 0;
    Settings settings = load(paths);
    if (migrateLegacyDeepSeek(settings))
    {
        std::wstring error;
        if (save(paths, settings, error))
            logger.info("Platform", "DeepSeek settings migrated to current defaults");
        else
            logger.warning("Platform", "DeepSeek settings migration failed; keeping current config");
    }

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
            petJob.assign(pet.native());
        else
            logger.error("Platform", "Failed to start pet.exe: " + std::to_string(GetLastError()));
    };

    bool quit = false;
    int serviceRestarts = 0; // 用户确认：服务崩溃后最多自动重启 3 次
    std::future<void> restart;
    bool reopenSettings = false;
    const auto finishRestart = [&] {
        try { restart.get(); }
        catch (const std::exception &error) { logger.error("Platform", error.what()); }
    };
    SettingsWindow window(logger, paths, assets, [&](const Settings &saved) {
        const bool restartService = serviceSettingsChanged(settings, saved);
        const bool restartPet = settings.pet.lexically_normal() != saved.pet.lexically_normal();
        settings = saved;
        if (!restartService && !restartPet)
            return;
        // 重启期间工作线程独占子进程句柄，托盘线程继续处理消息。
        const auto apply = [&, restartPet, restartService] {
            if (restartPet)
                platform::stopPet(pet, logger);
            if (restartService)
            {
                platform::stopService(service, servicePort, logger);
                platform::startService(service, serviceJob, logger, dir, servicePort);
                serviceRestarts = 0;
            }
            if (restartPet)
                startPet();
        };
        try { restart = std::async(std::launch::async, apply); }
        catch (const std::system_error &error)
        {
            logger.warning("Platform", error.what());
            apply();
        }
    });

    // 没有可用密钥时服务必然起不来, 先提示再进设置, 免得用户以为程序坏了
    if (hasUsableApiKey(settings) == false)
    {
        logger.warning("Platform", "No usable API key; prompting for settings");
        if (MessageBoxW(nullptr, L"尚未设置可用的 API Key，AI 服务将无法启动。是否现在打开设置？", L"灵伴",
                        MB_OKCANCEL | MB_ICONINFORMATION) == IDOK)
            window.open();
    }

    Tray tray(logger, [&] {
        if (restart.valid())
            reopenSettings = true;
        else
            window.open();
    }, [&] { quit = true; });
    if (tray.getStatus() == false)
        logger.error("Platform", "Tray unavailable");

    startPet(); // 先起桌宠: 窗口和动画立刻可见, 服务在后台拉起, pet 扫不到会自己重扫
    platform::startService(service, serviceJob, logger, dir, servicePort);

    MSG message{};
    while (quit == false)
    {
        if (restart.valid() && restart.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready)
        {
            finishRestart();
            if (reopenSettings)
            {
                reopenSettings = false;
                window.open();
            }
        }
        const HANDLE petHandle = restart.valid() ? nullptr : pet.native();
        const HANDLE serviceHandle = restart.valid() ? nullptr : service.native();
        HANDLE waitHandles[2] = {};
        DWORD count = 0;
        if (petHandle != nullptr)
            waitHandles[count++] = petHandle;
        if (serviceHandle != nullptr)
            waitHandles[count++] = serviceHandle;
        const DWORD waited = MsgWaitForMultipleObjects(count, count != 0 ? waitHandles : nullptr, FALSE,
                                                       restart.valid() ? 50 : INFINITE,
                                                       QS_ALLINPUT);
        if (waited < count)
        {
            if (waitHandles[waited] == petHandle)
            {
                quit = true; // 桌宠自己退出了(比如按 Esc): platform 一起收摊
                break;
            }
            // 服务进程退出：句柄已经 signaled，terminate() 只回收句柄；pet 会自己重扫。
            service.terminate();
            if (serviceRestarts < 3)
            {
                ++serviceRestarts;
                logger.warning("Platform", "AI service exited; restarting (" + std::to_string(serviceRestarts) + "/3)");
                platform::startService(service, serviceJob, logger, dir, servicePort);
            }
            else
            {
                logger.error("Platform", "AI service exited; restart limit reached (3)");
            }
            continue;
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
    if (restart.valid())
        finishRestart();
    platform::stopPet(pet, logger);
    platform::stopService(service, servicePort, logger);
    CoUninitialize();
    CloseHandle(instanceMutex);
    return 0;
}
