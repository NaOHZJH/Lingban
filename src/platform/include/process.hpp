#pragma once

#include <filesystem>
#include <string>
#include <windows.h>

// 子进程: 等退出、兜底结束
class Process
{
  public:
    Process() = default;
    ~Process();
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;

    // command 是完整命令行(调用方自行加引号); 交给系统按 PATH 找第一个词
    bool start(const std::wstring &command, const std::filesystem::path &workingDirectory);
    bool running() const;
    bool wait(unsigned milliseconds);
    void terminate();
    HANDLE native() const { return process; }
    unsigned long processId() const { return id; }

  private:
    void close();

    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    unsigned long id = 0;
};

// 子进程都挂在这个 Job 上: platform 崩溃时由系统连带结束, 不留孤儿进程
class Job
{
  public:
    Job();
    ~Job();
    Job(const Job &) = delete;
    Job &operator=(const Job &) = delete;
    bool assign(HANDLE process);
    // 结束 Job 内全部进程（PyInstaller onefile 的父/子进程一起回收）。
    bool terminate();

  private:
    HANDLE job = nullptr;
};

// 给子进程的每个顶层窗口投自定义消息; 由子进程自己判断该不该退出
void postToWindows(unsigned long processId, UINT message);

// 8000-8010 里第一个能绑定的端口, pet 扫同一区间
// shortcut: 绑定后立刻释放, 与恰好抢占端口的程序存在竞态
int freePort();

// 给路径加双引号, 供 CreateProcessW 的命令行使用
std::wstring quotePath(const std::filesystem::path &path);
