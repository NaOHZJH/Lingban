#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include "include/reply_voice.hpp"
#include "include/log.hpp"
#include "../robot_voice/frontend.hpp"
#include <utility>

namespace
{
    void check(MMRESULT result)
    {
        if (result != MMSYSERR_NOERROR)
            throw std::runtime_error("waveOut error " + std::to_string(result));
    }

    // render 的 PCM 只在回调内有效。两个缓冲轮流交给设备，避免整段音频驻留内存。
    struct Output
    {
        HWAVEOUT device = nullptr;
        WAVEHDR headers[2]{};
        std::vector<int16_t> buffers[2];
        unsigned next = 0;

        explicit Output(DWORD rate)
        {
            WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, rate, rate * 2, 2, 16, 0};
            check(waveOutOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL));
        }

        ~Output()
        {
            waveOutReset(device);
            for (auto &header : headers)
                if (header.lpData)
                    waveOutUnprepareHeader(device, &header, sizeof(header));
            waveOutClose(device);
        }

        struct Stopped {};

        void wait(WAVEHDR &header, std::stop_token stop)
        {
            while (!stop.stop_requested())
            {
                if (!header.lpData)
                    return;
                const auto result = waveOutUnprepareHeader(device, &header, sizeof(header));
                if (result != WAVERR_STILLPLAYING)
                {
                    check(result);
                    header = {};
                    return;
                }
                Sleep(5);
            }
            throw Stopped{};
        }

        void write(std::span<const int16_t> pcm, std::stop_token stop)
        {
            auto &header = headers[next];
            auto &buffer = buffers[next];
            wait(header, stop);
            buffer.assign(pcm.begin(), pcm.end());
            header.lpData = reinterpret_cast<char *>(buffer.data());
            header.dwBufferLength = static_cast<DWORD>(pcm.size_bytes());
            check(waveOutPrepareHeader(device, &header, sizeof(header)));
            check(waveOutWrite(device, &header, sizeof(header)));
            next ^= 1;
        }
    };
}

void ReplyVoice::play(std::string text)
try
{
    if (!worker.joinable())
        worker = std::jthread([this](std::stop_token shutdown) { run(shutdown); });
    {
        std::lock_guard lock(mutex);
        playback.request_stop();
        pending = std::move(text);
    }
    wake.notify_one();
}
catch (const std::system_error &error)
{
    logger.warning("RobotVoice", error.what());
}

void ReplyVoice::stop()
{
    std::lock_guard lock(mutex);
    pending.clear();
    playback.request_stop();
}

void ReplyVoice::run(std::stop_token shutdown)
{
    for (;;)
    {
        try
        {
            std::unique_lock lock(mutex);
            if (!wake.wait(lock, shutdown, [this] { return !pending.empty(); }))
                return;
            std::string text;
            text.swap(pending);
            playback = std::stop_source{};
            auto stop = playback.get_token();
            lock.unlock();

            voice::Options options;
            options.lowpass = true;
            const auto score = voice::schedule(voice::analyze(text).units, options);
            if (stop.stop_requested())
                continue;
            Output output(static_cast<DWORD>(score.options.rate));
            voice::render(score, [&](auto pcm) { output.write(pcm, stop); });
            for (auto &header : output.headers)
                output.wait(header, stop);
        }
        catch (const Output::Stopped &)
        {
        }
        catch (const std::exception &error)
        {
            logger.warning("RobotVoice", error.what());
        }
    }
}
