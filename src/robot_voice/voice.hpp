#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace voice
{
enum class Kind
{
    Chinese,
    English,
    Rest,
    Fallback
};
enum class Onset
{
    None,
    Stop,
    Fricative,
    Other
};
enum class Stress
{
    Neutral,
    Strong,
    Weak
};
enum class Profile
{
    A,
    B,
    C
};

struct Unit
{
    Kind kind;
    int value; // vowel index, pause ms or fallback MIDI
    Onset onset     = Onset::None;
    int tone        = 0;
    bool coda       = false;
    Stress stress   = Stress::Neutral;
    size_t position = 0; // zero-based input code point
};

struct Options
{
    int rate        = 44100;
    double speed    = 1;
    Profile profile = Profile::B;
    bool lowpass    = false;
    size_t block    = 4096;

    void validate() const
    {
        if (rate < 16000 || rate > 96000)
            throw std::invalid_argument("--rate must be 16000..96000");
        if (!(speed >= 0.5 && speed <= 2))
            throw std::invalid_argument("--speed must be 0.5..2");
        if (block == 0 || block > 1048576)
            throw std::invalid_argument("invalid PCM block size");
    }
};

struct Segment
{
    int ms;
    int midi = 0; // zero for silence
    int head = 0, tail = 0;
    int tone   = 0;
    bool glide = false;
};

inline Segment prosody(Unit u, Profile p)
{
    switch (u.kind)
    {
    case Kind::Rest:
        if (u.value <= 0)
            throw std::invalid_argument("invalid pause");
        return {u.value};
    case Kind::Fallback:
        if (u.value < 48 || u.value > 84)
            throw std::invalid_argument("invalid MIDI");
        return {160, u.value};
    case Kind::Chinese:
    {
        constexpr int wide[] = {60, 62, 64, 67, 69, 72};
        if (u.value < 0 || u.value > 5 || u.tone < 1 || u.tone > 5)
            throw std::invalid_argument("invalid Chinese syllable");
        int head = u.onset == Onset::None ? 0 : 50;
        if (p == Profile::C && u.onset == Onset::Stop)
            head = 40;
        if (p == Profile::C && u.onset == Onset::Fricative)
            head = 60;
        return {u.tone == 5 ? 108 : 180,
                p == Profile::A ? wide[u.value] : 62 + u.value, head, 0,
                u.tone};
    }
    case Kind::English:
    {
        constexpr int wide[] = {62, 65, 69};
        if (u.value < 0 || u.value > 2)
            throw std::invalid_argument("invalid English vowel");
        int pitch = p == Profile::A ? wide[u.value] : 64 + u.value;
        int ms    = 160;
        if (u.stress == Stress::Strong)
        {
            pitch += 3;
            ms = 208;
        }
        if (u.stress == Stress::Weak)
        {
            pitch -= p == Profile::A ? 1 : 2;
            ms = 112;
        }
        return {ms, pitch, u.onset == Onset::None ? 0 : 30, u.coda ? 30 : 0,
                0,  true};
    }
    }
    throw std::invalid_argument("invalid unit");
}

inline double offset(int tone, double t)
{
    switch (tone)
    {
    case 1:
        return 4;
    case 2:
        return 4 * t;
    case 3:
        return t < .4 ? -2 - 5 * t : -4 + 10 * (t - .4);
    case 4:
        return 4 - 8 * t;
    case 5:
        return -4;
    default:
        return 0;
    }
}

struct Score
{
    struct Frame
    {
        Segment segment;
        uint32_t length, begin, end; // local vowel boundaries
    };
    Options options;
    std::vector<Frame> frames;
    uint32_t samples = 0;
};

inline uint32_t checked_samples(uint64_t samples)
{
    if (samples > (std::numeric_limits<uint32_t>::max() - 36) / 2)
        throw std::length_error("RIFF size exceeded");
    return static_cast<uint32_t>(samples);
}

// Rounding absolute boundaries avoids accumulating fractional samples.
// An empty score represents the fixed 100 ms silent response.
inline Score schedule(std::span<const Unit> units, Options options = {})
{
    options.validate();
    Score score{options, {}};
    if (units.empty())
    {
        score.samples = std::lround(options.rate * 0.1);
        score.frames.push_back({{100}, score.samples, 0, 0});
        return score;
    }
    uint64_t elapsed = 0;
    auto at          = [&](uint64_t ms)
    {
        return checked_samples(
            std::llround(ms * double(options.rate) / (1000 * options.speed)));
    };
    for (auto u : units)
    {
        auto s     = prosody(u, options.profile);
        auto start = score.samples;
        auto head  = at(elapsed + s.head);
        elapsed += s.ms;
        score.samples = at(elapsed);
        score.frames.push_back({s, score.samples - start, head - start,
                                at(elapsed - s.tail) - start});
    }
    return score;
}

// The sink consumes each span synchronously. Block boundaries have no DSP
// state.
template <class Sink> void render(const Score& score, Sink sink)
{
    auto o = score.options;
    o.validate(); // Score is public and may have been edited after scheduling.
    std::vector<int16_t> pcm(o.block);
    size_t used = 0;
    auto emit   = [&](int16_t sample)
    {
        pcm[used++] = sample;
        if (used == pcm.size())
        {
            sink(std::span<const int16_t>(pcm));
            used = 0;
        }
    };
    const double per_ms = o.rate / (1000 * o.speed);
    // Two cascaded 2.5 kHz one-poles soften square edges without ringing.
    const double alpha  = 1 - std::exp(-6.283185307179586 * 2500 / o.rate);
    for (const auto& frame : score.frames)
    {
        const auto& [s, n, begin, end] = frame;
        if (!s.midi)
        {
            for (uint32_t i = 0; i < n; ++i)
                emit(0);
            continue;
        }
        const double fade  = std::min(per_ms, (n - 1) / 23.0);
        const double glide = std::min(30 * per_ms, (end - begin) / 2.0);
        double phase = 0, first = 0, second = 0;
        for (uint32_t i = 0; i < n; ++i)
        {
            double hz   = 130;
            double gain = .5;
            if (i >= begin && i < end)
            {
                double t     = double(i - begin) / (end - begin - 1);
                double delta = s.glide ? std::min(0.0, (i - begin) / glide - 1)
                                       : offset(s.tone, t);
                hz = 440 *
                     std::exp2((std::clamp(s.midi + delta, 48., 84.) - 69) /
                               12.);
                // Crossfade the gain for 3 ms on each consonant boundary.
                gain = 1;
                if (begin)
                    gain = std::min(gain, .5 + .5 * (i - begin) / (3 * per_ms));
                if (end < n)
                    gain =
                        std::min(gain, .5 + .5 * (end - 1 - i) / (3 * per_ms));
            }
            double wave = phase < .5 ? gain : -gain;
            phase += hz / o.rate;
            if (phase >= 1)
                phase -= 1;
            if (o.lowpass)
            {
                first += alpha * (wave - first);
                second += alpha * (first - second);
                wave = second;
            }
            double env =
                std::min({1., i / (8 * fade), (n - 1 - i) / (15 * fade)});
            emit(static_cast<int16_t>(
                std::lround(wave * env * (s.tone == 5 ? .6 : 1.) * 8192)));
        }
    }
    if (used)
        sink(std::span<const int16_t>(pcm.data(), used));
}

inline void write_wav(const std::filesystem::path& path, const Score& score)
{
    const auto bytes = checked_samples(score.samples) * 2;
    std::ofstream out(path, std::ios::binary);
    if (!out)
        throw std::runtime_error("cannot open output file");
    auto le = [&](uint32_t x, int count)
    {
        for (int i = 0; i < count; i++)
            out.put(static_cast<char>(x >> (8 * i)));
    };
    out.write("RIFF", 4);
    le(bytes + 36, 4);
    out.write("WAVEfmt ", 8);
    le(16, 4);
    le(1, 2);
    le(1, 2);
    le(score.options.rate, 4);
    le(2 * score.options.rate, 4);
    le(2, 2);
    le(16, 2);
    out.write("data", 4);
    le(bytes, 4);
    std::vector<char> buf(score.options.block * 2);
    render(score,
           [&](std::span<const int16_t> block)
           {
               size_t pos = 0;
               for (uint16_t x : block)
               {
                   buf[pos++] = static_cast<char>(x);
                   buf[pos++] = static_cast<char>(x >> 8);
               }
               if (!out.write(buf.data(), pos))
                   throw std::runtime_error("WAV write failed");
           });
    out.close();
    if (!out)
        throw std::runtime_error("WAV close failed");
}
} // namespace voice
