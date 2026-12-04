#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>

#include "../pet/include/log.hpp"
#include "process.hpp"
#include "settings.hpp"
#include "settings_window.hpp"
#include "tray.hpp"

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

std::wstring quoted(const std::filesystem::path &path)
{
    return L"\"" + path.wstring() + L"\"";
}

// 服务程序按 打包产物 > 仓库 .venv > py 启动器 依次尝试; pet 自己扫 8000-8010, 晚启动也能接上
// shortcut: 只认这三种位置, 换部署布局时要同步改这里
bool startService(Process &service, Job &job, Log &logger, const std::filesystem::path &dir)
{
    // 起得来但要 0.7s 内就退出, 基本是没装好或配置有问题: 记一笔, 不再试下一个位置
    const auto spawn = [&](const std::wstring &command, const std::filesystem::path &workdir,
                           const std::string &how) {
        if (service.start(command, workdir) == false)
            return false;
        // 服务也要挂进 Job: platform 崩溃时由系统连带结束, 不留下占用端口的孤儿进程
        if (job.assign(service.native()) == false)
            logger.warning("Platform",
                           "AI service started but could not join the job object (error " +
                               std::to_string(GetLastError()) + "); it may outlive platform");
        logger.info("Platform", "AI service: " + how);
        if (service.wait(700))
            logger.warning("Platform", "AI service exited right after start, check config.toml and ai_service install");
        return true;
    };

    const std::wstring port = L" --port " + std::to_wstring(freePort());
    const std::filesystem::path packaged = dir / L"ai_service" / L"ai_service.exe";
    if (std::filesystem::exists(packaged))
        return spawn(quoted(packaged) + port, dir, packaged.string());

    std::error_code ec;
    const std::filesystem::path root = std::filesystem::weakly_canonical(dir / L"..", ec);
    const std::filesystem::path pythonw = root / L".venv" / L"Scripts" / L"pythonw.exe";
    if (std::filesystem::exists(pythonw))
        return spawn(quoted(pythonw) + L" -m ai_service" + port, root, pythonw.string());

    // py 启动器场景: 仓库是 src 布局且可能没装进解释器, 让 python 从仓库 src 里 import
    SetEnvironmentVariableW(L"PYTHONPATH", (root / L"src").wstring().c_str());
    if (spawn(L"py -3.13 -m ai_service" + port, root, "py -3.13 -m ai_service"))
        return true;

    logger.error("Platform",
                 "AI service not found: put ai_service.exe next to platform.exe, or create .venv with ai_service installed");
    return false;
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
    Settings settings = load(paths);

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
        if (pet.start(quoted(dir / L"pet.exe") + L" " + quoted(target), dir))
            job.assign(pet.native());
        else
            logger.error("Platform", "Failed to start pet.exe: " + std::to_string(GetLastError()));
    };

    bool quit = false;
    SettingsWindow window(logger, paths, assets, [&](const Settings &saved) {
        settings = saved;
        // 保存后按新配置重启: 服务只在启动时读配置, 桌宠形象也是启动参数
        if (pet.running())
        {
            if (HWND handle = findWindow(pet.processId()))
                PostMessageW(handle, WM_CLOSE, 0, 0);
            if (pet.wait(5000) == false)
                pet.terminate();
        }
        service.terminate();
        startService(service, job, logger, dir);
        startPet();
    });

    Tray tray(logger, [&] { window.open(); }, [&] { quit = true; });
    if (tray.getStatus() == false)
        logger.error("Platform", "Tray unavailable");

    startService(service, job, logger, dir); // 服务先起, 桌宠扫不到会自己重扫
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
    if (pet.running())
    {
        if (HWND handle = findWindow(pet.processId()))
            PostMessageW(handle, WM_CLOSE, 0, 0);
        if (pet.wait(5000) == false)
            pet.terminate();
    }
    service.terminate();
    CoUninitialize();
    return 0;
}
