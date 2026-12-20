#include "../frontend.hpp"
#include <iostream>
#include <set>
using namespace voice;

#define CHECK(x)                                                               \
    do                                                                         \
    {                                                                          \
        if (!(x))                                                              \
            throw std::runtime_error("failed: " #x);                           \
    } while (false)

std::vector<int16_t> pcm(const Score& score)
{
    std::vector<int16_t> samples;
    render(score, [&](auto block)
           { samples.insert(samples.end(), block.begin(), block.end()); });
    CHECK(samples.size() == score.samples);
    return samples;
}

void word(std::string_view input, size_t n, size_t accent, bool rules = false)
{
    auto syllables = rules ? english_rules(input) : english(input);
    CHECK(syllables.size() == n);
    for (size_t i = 0; i < n; ++i)
    {
        auto expected = n == 1            ? Stress::Neutral
                        : i + 1 == accent ? Stress::Strong
                                          : Stress::Weak;
        CHECK(syllables[i].stress == expected);
    }
}

int main()
try
{
    CHECK(std::size(dictionary) == 3755);
    char32_t last = 0;
    for (auto entry : dictionary)
    {
        CHECK(entry.character > last);
        last   = entry.character;
        auto u = chinese(entry.pinyin);
        CHECK(prosody(u, Profile::B).ms > 0);
    }
    CHECK(chinese("ju1").value == 5);
    CHECK(chinese("lv4").value == 5);
    CHECK(chinese("yuan2").value == 0);
    CHECK(std::size(exceptions) == 100);
    std::set<std::string_view> keys;
    for (auto entry : exceptions)
    {
        CHECK(keys.insert(entry.text).second);
        CHECK(!parse_pattern(entry.pattern).empty());
        CHECK(analyze(entry.text).warnings.empty());
    }
    word("hello", 2, 2);
    word("robot", 2, 1);
    word("beautiful", 3, 1);
    word("queue", 1, 0);
    word("rhythm", 2, 1);
    word("don't", 1, 0);
    word("information", 4, 3, true);
    CHECK(english_rules("information").at(2).value == 1);
    CHECK(english_rules("robots").back().value == 0);
    word("mile", 1, 0, true);
    word("ability", 4, 2, true);
    word("make", 1, 0, true);
    word("happy", 2, 1, true);
    word("rain", 1, 0, true);
    CHECK(analyze("DON’T").units.size() == 1);
    CHECK(analyze("hello-world").units.size() == 3);
    auto mixed = analyze("A你B");
    CHECK(mixed.units.size() == 3 && mixed.warnings.size() == 1);
    CHECK(mixed.units[1].tone == 3 && mixed.units[2].position == 2);
    CHECK(analyze("brrr").units.size() == 1);
    CHECK(analyze("龘7😀").warnings.size() == 3);
    CHECK(analyze("你好，Lingban！").warnings.empty());
    CHECK(analyze("A\r\nB").units.at(1).value == 500);
    CHECK(analyze("a， b").units.size() == 4);
    CHECK(std::abs(offset(3, 0) + 2) < 1e-10);
    CHECK(std::abs(offset(3, .4) + 4) < 1e-10);
    CHECK(std::abs(offset(3, 1) - 2) < 1e-10);
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b)
        {
            auto strong = prosody(english_unit(a, true, true, Stress::Strong),
                                  Profile::B);
            auto weak   = prosody(english_unit(b, false, false, Stress::Weak),
                                  Profile::B);
            CHECK(strong.midi > weak.midi && strong.ms > weak.ms);
        }
    CHECK(prosody(chinese("ba1"), Profile::C).head == 40);
    CHECK(prosody(chinese("fa1"), Profile::C).head == 60);
    auto units = analyze("妈麻马骂吗。Hello world!").units;
    auto invalid = schedule(units);
    invalid.options.block = 0;
    try
    {
        pcm(invalid);
        CHECK(false);
    }
    catch (const std::invalid_argument&) {}
    for (bool filter : {false, true})
    {
        Options opt{22051, 1.73, Profile::B, filter};
        auto score = schedule(units, opt);
        auto audio = pcm(score);
        opt.block  = 13;
        CHECK(audio == pcm(schedule(units, opt)));
        size_t pos = 0;
        for (auto f : score.frames)
        {
            CHECK(audio[pos] == 0 && audio[pos + f.length - 1] == 0);
            for (size_t i = pos; i < pos + f.length; i++)
            {
                CHECK(std::abs(audio[i]) <=
                      (f.segment.tone == 5 ? 4916 : 8192));
                if (!f.segment.midi)
                    CHECK(audio[i] == 0);
            }
            pos += f.length;
        }
    }
    // Pet playback keeps the same timing and most of the signal energy,
    // while reducing the largest sample step of the raw square wave.
    auto raw = pcm(schedule(units));
    Options soft;
    soft.lowpass = true;
    auto smooth = pcm(schedule(units, soft));
    CHECK(raw.size() == smooth.size());
    auto stats = [](const auto& samples)
    {
        int step = 0, previous = 0;
        double energy = 0;
        for (int sample : samples)
        {
            step = std::max(step, std::abs(sample - previous));
            energy += sample * sample;
            previous = sample;
        }
        return std::pair{step, energy};
    };
    auto [rawStep, rawEnergy] = stats(raw);
    auto [softStep, softEnergy] = stats(smooth);
    CHECK(softStep < rawStep / 4);
    CHECK(softEnergy > .75 * rawEnergy && softEnergy < rawEnergy);
    std::vector<Unit> many(10000, chinese("ma1"));
    CHECK(schedule(many, {22051, 1.73}).samples ==
          std::llround(1800. * 22051 / 1.73));
    bool overflow = false;
    try
    {
        checked_samples(2147483630ull);
    }
    catch (const std::length_error&)
    {
        overflow = true;
    }
    CHECK(overflow);
    CHECK(checked_samples(2147483629ull) == 2147483629ull);
    std::cout << "Core OK: " << std::size(dictionary) << " readings, "
              << keys.size() << " exceptions\n";
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
