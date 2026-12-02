#pragma once
#include <fstream>
#include <mutex>
#include <string>

class Log
{
private:
    std::ofstream logFile;
    std::mutex mutex;
    std::ostream &out();

public:
    Log();
    ~Log();
    void error(const std::string &module, const std::string &message);
    void warning(const std::string &module, const std::string &message);
    void info(const std::string &module, const std::string &message);
};