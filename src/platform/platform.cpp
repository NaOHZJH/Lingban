#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <winhttp.h>

#include "../pet/include/host_message.hpp"
#include "../pet/include/log.hpp"
#include "card.hpp"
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

struct WinHttpHandle
{
    explicit WinHttpHandle(HINTERNET handle) : value(handle) {}
    ~WinHttpHandle()
    {
        if (value != nullptr)
            WinHttpCloseHandle(value);
    }
    WinHttpHandle(const WinHttpHandle &) = delete;
    WinHttpHandle &operator=(const WinHttpHandle &) = delete;

    HINTERNET value;
};

// 按已确认的关闭协议请求后端优雅退出: POST http://127.0.0.1:<port>/shutdown
bool requestShutdown(int port, Log &logger)
{
    if (port <= 0)
        return false;

    WinHttpHandle session(WinHttpOpen(L"LingbanPlatform/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (session.value == nullptr)
    {
        logger.warning("Platform", "WinHttpOpen failed: " + std::to_string(GetLastError()));
        return false;
    }
    WinHttpSetTimeouts(session.value, 1000, 1000, 1000, 1000);

    WinHttpHandle connection(WinHttpConnect(session.value, L"127.0.0.1", (INTERNET_PORT)port, 0));
    if (connection.value == nullptr)
    {
        logger.warning("Platform", "WinHttpConnect failed: " + std::to_string(GetLastError()));
        return false;
    }

    WinHttpHandle request(WinHttpOpenRequest(connection.value, L"POST", L"/shutdown", nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (request.value == nullptr)
    {
        logger.warning("Platform", "WinHttpOpenRequest failed: " + std::to_string(GetLastError()));
        return false;
    }

    if (WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) == FALSE ||
        WinHttpReceiveResponse(request.value, nullptr) == FALSE)
    {
        logger.warning("Platform", "AI service shutdown request failed: " + std::to_string(GetLastError()));
        return false;
    }

    DWORD status = 0;
    DWORD size = sizeof(status);
    if (WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        logger.warning("Platform", "WinHttpQueryHeaders failed: " + std::to_string(GetLastError()));
        return false;
    }
    if (status != 200)
    {
        logger.warning("Platform", "AI service shutdown returned HTTP " + std::to_string(status));
        return false;
    }
    return true;
}

// 先请求 /shutdown, 最多等 5 秒, 仍未退出才强制结束
void stopService(Process &service, int servicePort, Log &logger)
{
    if (service.running() == false)
    {
        service.terminate(); // 已退出: 只关闭句柄
        return;
    }

    const ULONGLONG deadline = GetTickCount64() + 5000;
    if (requestShutdown(servicePort, logger))
        logger.info("Platform", "AI service shutdown requested");
    else
        logger.warning("Platform", "AI service shutdown request failed; waiting for exit");

    const ULONGLONG now = GetTickCount64();
    const DWORD remaining = now < deadline ? (DWORD)(deadline - now) : 0;
    if (service.wait(remaining) == false)
    {
        logger.warning("Platform", "AI service did not exit within 5s; terminating");
        service.terminate();
    }
}

// 先让 pet 自己收尾(注册消息), 5 秒没退出才强杀; 设置保存与退出都走这里
void stopPet(Process &pet, Log &logger)
{
    if (pet.running() == false)
    {
        pet.terminate(); // 已退出: 只关闭句柄
        return;
    }
    // 投给全部顶层窗口: 对话框开着时先命中的可能是输入窗, 只认一个窗口会漏掉桌宠
    postToWindows(pet.processId(), RegisterWindowMessageW(kShutdownMessage));
    if (pet.wait(5000) == false)
    {
        logger.warning("Platform", "Pet did not exit within 5s; terminating");
        pet.terminate();
    }
}

// 服务程序按 打包产物 > 仓库 .venv > py 启动器 依次尝试; pet 自己扫 8000-8010, 晚启动也能接上
// shortcut: 只认这三种位置, 换部署布局时要同步改这里
bool startService(Process &service, Job &job, Log &logger, const std::filesystem::path &dir,
                  const std::filesystem::path &configPath, int &servicePort)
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

    servicePort = freePort();
    const std::wstring args =
        L" --port " + std::to_wstring(servicePort) + L" --config " + quoted(configPath);
    const std::filesystem::path packaged = dir / L"ai_service" / L"ai_service.exe";
    if (std::filesystem::exists(packaged))
        return spawn(quoted(packaged) + args, dir, packaged.string());

    std::error_code ec;
    const std::filesystem::path root = std::filesystem::weakly_canonical(dir / L"..", ec);
    const std::filesystem::path pythonw = root / L".venv" / L"Scripts" / L"pythonw.exe";
    if (std::filesystem::exists(pythonw))
        return spawn(quoted(pythonw) + L" -m ai_service" + args, root, pythonw.string());

    // py 启动器场景: 仓库是 src 布局且可能没装进解释器, 让 python 从仓库 src 里 import
    SetEnvironmentVariableW(L"PYTHONPATH", (root / L"src").wstring().c_str());
    if (spawn(L"py -3.13 -m ai_service" + args, root, "py -3.13 -m ai_service"))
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
    int servicePort = 0;
    Settings settings = load(paths);

    const std::wstring session = L"platform_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
    const auto startPet = [&] {
        std::filesystem::path target = settings.pet;
        std::wstring cardArgs;
        if (settings.characterCard.empty() == false)
        {
            CharacterCard card;
            std::string error;
            if (loadCharacterCard(settings.characterCard, card, error))
            {
                target = card.appearance;
                cardArgs = L" --card " + quoted(settings.characterCard);
            }
            else
            {
                logger.warning("Platform", "Character card invalid; using pet assets: " + error);
            }
        }
        if (isPetDirectory(target) == false)
        {
            const auto candidates = petDirectories(assets, settings); // 首次运行/目录被删: 退回内置素材
            target = candidates.empty() ? std::filesystem::path() : candidates.front();
            cardArgs.clear();
        }
        if (target.empty())
        {
            logger.error("Platform", "No pet assets under " + assets.string());
            return;
        }
        if (pet.start(quoted(dir / L"pet.exe") + L" " + quoted(target) + L" " + session + cardArgs,
                      dir))
            job.assign(pet.native());
        else
            logger.error("Platform", "Failed to start pet.exe: " + std::to_string(GetLastError()));
    };

    bool quit = false;
    SettingsWindow window(logger, paths, assets, [&](const Settings &saved) {
        const bool restartService = serviceSettingsChanged(settings, saved);
        const bool hadCard = settings.characterCard.empty() == false;
        const bool hasCard = saved.characterCard.empty() == false;
        const bool restartPet =
            (hadCard || hasCard)
                ? (settings.characterCard != saved.characterCard ||
                   settings.bundleSignature != saved.bundleSignature)
                : (settings.pet.lexically_normal() != saved.pet.lexically_normal());
        settings = saved;
        // 只重启受影响的部分: 换形象不打断 AI 会话
        if (restartPet)
            stopPet(pet, logger);
        if (restartService)
        {
            stopService(service, servicePort, logger);
            startService(service, job, logger, dir, paths.config, servicePort);
        }
        if (restartPet)
            startPet();
    });

    Tray tray(logger, [&] { window.open(); }, [&] { quit = true; });
    if (tray.getStatus() == false)
        logger.error("Platform", "Tray unavailable");

    startService(service, job, logger, dir, paths.config, servicePort); // 服务先起, 桌宠扫不到会自己重扫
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
    stopPet(pet, logger);
    stopService(service, servicePort, logger);
    CoUninitialize();
    return 0;
}
