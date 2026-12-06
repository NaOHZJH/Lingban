#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include "include/service.hpp"
#include "host_message.hpp"
#include "log.hpp"

#include <filesystem>
#include <string>

namespace
{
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

    WinHttpHandle request(WinHttpOpenRequest(connection.value, L"POST", L"/shutdown", nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (request.value == nullptr)
    {
        logger.warning("Platform", "WinHttpOpenRequest failed: " + std::to_string(GetLastError()));
        return false;
    }

    if (WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA,
                           0, 0, 0) == FALSE ||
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
} // namespace

namespace platform
{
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

// 服务程序按 单文件产物 > 仓库 .venv > py 启动器 依次尝试; pet 自己扫 8000-8010, 晚启动也能接上
// shortcut: 只认这三种位置, 换部署布局时要同步改这里
bool startService(Process &service, Job &job, Log &logger, const std::filesystem::path &dir,
                  int &servicePort)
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

    // 回收上一次服务留下的进程树（onefile 会留下 bootloader 子进程）。
    if (job.terminate() == false)
        logger.warning("Platform", "Failed to terminate the previous service job");
    servicePort = freePort();
    const std::wstring port = L" --port " + std::to_wstring(servicePort);
    // settings.conf 与 platform.exe 同目录, 服务与设置界面读同一份
    const std::wstring config = L" --config " + quotePath(dir / L"settings.conf");
    // Release 构建把 ai_service.exe 与 pet.exe/platform.exe 放同一目录, 与 pet 一样直接拉起
    const std::filesystem::path packaged = dir / L"ai_service.exe";
    if (std::filesystem::exists(packaged))
        return spawn(quotePath(packaged) + port + config, dir, packaged.string());

    std::error_code ec;
    const std::filesystem::path root = std::filesystem::weakly_canonical(dir / L"..", ec);
    const std::filesystem::path pythonw = root / L".venv" / L"Scripts" / L"pythonw.exe";
    if (std::filesystem::exists(pythonw))
        return spawn(quotePath(pythonw) + L" -m ai_service" + port + config, root, pythonw.string());

    // py 启动器场景: 仓库是 src 布局且可能没装进解释器, 让 python 从仓库 src 里 import
    SetEnvironmentVariableW(L"PYTHONPATH", (root / L"src").wstring().c_str());
    if (spawn(L"py -3.13 -m ai_service" + port + config, root, "py -3.13 -m ai_service"))
        return true;

    logger.error("Platform",
                 "AI service not found: put ai_service.exe next to platform.exe, or create .venv with ai_service installed");
    return false;
}
} // namespace platform

