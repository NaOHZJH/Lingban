#pragma once

#include "process.hpp"
#include <filesystem>

class Log;

// 子进程生命周期: AI 服务启动/优雅关闭, pet 关闭请求
namespace platform
{
bool startService(Process &service, Job &job, Log &logger, const std::filesystem::path &dir,
                  int &servicePort);
void stopService(Process &service, int servicePort, Log &logger);
void stopPet(Process &pet, Log &logger);
} // namespace platform
