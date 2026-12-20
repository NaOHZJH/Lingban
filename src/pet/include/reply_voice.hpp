#pragma once

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

class Log;

class ReplyVoice
{
  public:
    explicit ReplyVoice(Log &logger) : logger(logger) {}
    ~ReplyVoice() { stop(); }
    void play(std::string text);
    void stop();

  private:
    Log &logger;
    void run(std::stop_token shutdown);
    std::mutex mutex;
    std::condition_variable_any wake;
    std::string pending;
    std::stop_source playback;
    // 最后声明，确保析构时先唤醒并回收线程。
    std::jthread worker;
};
