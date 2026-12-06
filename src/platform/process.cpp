#include <winsock2.h>
#include <ws2tcpip.h>

#include "include/process.hpp"

Process::~Process()
{
    close();
}

bool Process::start(const std::wstring &command, const std::filesystem::path &workingDirectory)
{
    close();
    std::wstring line = command; // CreateProcessW 可能原地改这个缓冲区
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    // CREATE_NO_WINDOW: py.exe 这类控制台程序不弹黑框, 日志本来就写文件
    if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       workingDirectory.empty() ? nullptr : workingDirectory.c_str(), &startup, &info) == FALSE)
        return false;
    process = info.hProcess;
    thread = info.hThread;
    id = info.dwProcessId;
    return true;
}

bool Process::running() const
{
    return process != nullptr && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
}

bool Process::wait(unsigned milliseconds)
{
    return process != nullptr && WaitForSingleObject(process, milliseconds) == WAIT_OBJECT_0;
}

void Process::terminate()
{
    if (process != nullptr && WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
    {
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 3000); // 等内核回收, 免得退出时还占着端口/文件
    }
    close();
}

void Process::close()
{
    if (thread != nullptr)
        CloseHandle(thread);
    if (process != nullptr)
        CloseHandle(process);
    thread = nullptr;
    process = nullptr;
    id = 0;
}

Job::Job()
{
    job = CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr)
        return;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
}

Job::~Job()
{
    if (job != nullptr) // 关句柄 = 结束还挂在里面的子进程
        CloseHandle(job);
}

bool Job::assign(HANDLE process)
{
    return job != nullptr && process != nullptr && AssignProcessToJobObject(job, process) != FALSE;
}

bool Job::terminate()
{
    return job != nullptr && TerminateJobObject(job, 1) != FALSE;
}

void postToWindows(unsigned long processId, UINT message)
{
    struct Search
    {
        unsigned long id;
        UINT message;
    } search{processId, message};

    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto *search = reinterpret_cast<Search *>(data);
            unsigned long id = 0;
            GetWindowThreadProcessId(window, &id);
            if (id == search->id)
                PostMessageW(window, search->message, 0, 0); // 对话框窗口不认识该消息, 会自己忽略
            return TRUE; // 不猜哪个是主窗口, 全部投一遍
        },
        (LPARAM)&search);
}

int freePort()
{
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        return 8000;
    int result = 8000;
    for (int port = 8000; port <= 8010; ++port)
    {
        const SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socketHandle == INVALID_SOCKET)
            continue;
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons((u_short)port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const bool bound = bind(socketHandle, (const sockaddr *)&address, sizeof(address)) == 0;
        closesocket(socketHandle);
        if (bound)
        {
            result = port;
            break;
        }
    }
    WSACleanup();
    return result;
}

std::wstring quotePath(const std::filesystem::path &path)
{
    return L"\"" + path.wstring() + L"\"";
}
