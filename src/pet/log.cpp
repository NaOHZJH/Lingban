#include "include/log.hpp"
#include <iostream>
#include <filesystem>
#include <chrono>

Log::Log()
{
    const auto zoneTime = std::chrono::zoned_time{std::chrono::current_zone(), std::chrono::system_clock::now()};
    std::string fileName = std::format("{}_{:%Y%m%d}_{}", "LBPET", zoneTime, ".log");
    const std::filesystem::path logDirectory = "logs/";
    if (!std::filesystem::exists(logDirectory))
        std::filesystem::create_directory(logDirectory);
    logFile.open(logDirectory / fileName, std::ios::out | std::ios::app);
    return;
}

Log::~Log()
{
    logFile.close();
}

std::ostream &Log::out()
{
    return logFile.is_open() ? logFile : std::cerr;
}

void Log::error(const std::string &module, const std::string &message)
{
    std::lock_guard<std::mutex> lock(mutex);
    out() << "[" << module << ", Error] " << message << std::endl;
}

void Log::warning(const std::string &module, const std::string &message)
{
    std::lock_guard<std::mutex> lock(mutex);
    out() << "[" << module << ", Warning] " << message << std::endl;
}

void Log::info(const std::string &module, const std::string &message)
{
    std::lock_guard<std::mutex> lock(mutex);
    out() << "[" << module << ", Info] " << message << std::endl;
}
