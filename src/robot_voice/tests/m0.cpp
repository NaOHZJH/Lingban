// Manual annotations deliberately bypass the text frontend.
#include "../voice.hpp"
#include <iostream>
using namespace voice;

Unit zh(int vowel, int tone, Onset onset = Onset::Other)
{
    return {Kind::Chinese, vowel, onset, tone};
}
Unit en(int vowel, Stress stress = Stress::Neutral, bool head = true,
        bool tail = false)
{
    return {Kind::English, vowel, head ? Onset::Other : Onset::None, 0,
            tail,          stress};
}

int main(int argc, char** argv)
try
{
    if (argc != 2)
        throw std::invalid_argument("m0 <sample-directory>");
    const auto strong = Stress::Strong, weak = Stress::Weak;
    const auto stop = Onset::Stop, fric = Onset::Fricative;
    const auto ma = zh(0, 1), ma2 = zh(0, 2), ma3 = zh(0, 3), ma4 = zh(0, 4);
    const auto ni = zh(3, 3), hao = zh(0, 3, fric), shi = zh(3, 4, fric),
               jie = zh(2, 4);
    const Unit space{Kind::Rest, 150}, comma{Kind::Rest, 120},
        dot{Kind::Rest, 350};
    const auto closed = [&](int v, Stress s) { return en(v, s, true, true); };
    for (auto profile : {Profile::A, Profile::B, Profile::C})
    {
        auto dir =
            std::filesystem::path(argv[1]) / (profile == Profile::A   ? "A"
                                              : profile == Profile::B ? "B"
                                                                      : "C");
        std::filesystem::create_directories(dir);
        auto save = [&](const char* name, std::initializer_list<Unit> input)
        {
            write_wav(dir / (std::string(name) + ".wav"),
                      schedule(input, {44100, 1, profile}));
        };
        save("tone1", {ma});
        save("tone2", {ma2});
        save("tone3", {ma3});
        save("tone4", {ma4});
        save("tones", {ma, ma2, ma3, ma4});
        save("repeat", {ma, ma, ma, ma});
        save("light", {ma, zh(0, 5)});
        save("heads", {ma, zh(0, 1, stop), zh(0, 1, stop), zh(0, 1, fric)});
        save("lowhigh", {en(0, strong), en(2, weak)});
        save("highlow", {en(2, weak), en(0, strong)});
        save("hello", {en(1, weak), en(1, strong)});
        save("robot", {en(1, strong), closed(0, weak)});
        save("information", {en(2, weak, false, true), closed(1, weak),
                             en(1, strong), closed(1, weak)});
        save("beautiful", {en(2, strong), en(2, weak), closed(1, weak)});
        save("computer", {closed(1, weak), en(2, strong), closed(1, weak)});
        save("today", {en(1, weak), en(1, strong)});
        save("language", {closed(0, strong), closed(2, weak)});
        save("together", {en(1, weak), en(1, strong), closed(1, weak)});
        save("about", {en(1, weak, false), closed(0, strong)});
        save("people", {en(2, strong), closed(1, weak)});
        save("zh1", {ni, hao, shi, jie});
        save("zh2", {zh(3, 1, Onset::None), zh(2, 4, Onset::None),
                     zh(3, 4, fric), zh(0, 1, stop)}); // 一二四八
        save("zh3", {zh(3, 1), zh(0, 1, stop), zh(0, 4, fric),
                     zh(5, 3, Onset::None)}); // 今天下雨
        save("zh4", {ni, hao, zh(0, 5)});
        save("zh5", {zh(0, 4, stop), zh(0, 1), hao});
        save("en1", {en(1, weak), en(1, strong), space,
                     en(1, Stress::Neutral, true, true), dot});
        save("en2",
             {en(2), space, en(0, Stress::Neutral, true, true), space, en(2)});
        save("en3",
             {en(0, Stress::Neutral, true, true), space, en(2), space, en(2)});
        save("en4", {en(2), space, en(0, Stress::Neutral, true, true), space,
                     en(1, strong), closed(0, weak)});
        save("en5", {en(1, strong), closed(0, weak), space, closed(0, strong),
                     closed(2, weak)});
        save("mixed",
             {ni, hao, comma, closed(2, strong), closed(0, weak), dot});
    }
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
