#include "include/log.hpp"
#include "include/user_paths.hpp"
#include <iostream>
#include <filesystem>
#include <chrono>
#include <format>

Log::Log()
{
    try
    {
        const auto now = std::chrono::system_clock::now();
        std::string fileName = std::format("LBPET_{:%Y%m%d}_.log", now);
        try
        {
            const auto local = std::chrono::zoned_time{std::chrono::current_zone(), now};
            fileName = std::format("LBPET_{:%Y%m%d}_.log", local);
        }
        catch (const std::exception&) {} // Missing timezone data: use UTC.
        const std::filesystem::path logDirectory = userDataRoot() / L"logs";
        std::error_code ec;
        std::filesystem::create_directories(logDirectory, ec);
        if (!ec)
            logFile.open(logDirectory / fileName, std::ios::out | std::ios::app);
    }
    catch (const std::exception&) {} // Logging must retain the stderr fallback.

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
