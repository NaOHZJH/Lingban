#pragma once
#include "voice.hpp"
#include <string>
#include <string_view>

namespace voice
{
struct Word
{
    std::string_view text, pattern;
};
inline constexpr Word exceptions[] = {
#include "data/english.inc"
};

inline Unit english_unit(int vowel, bool onset, bool coda, Stress stress)
{
    return {Kind::English, vowel, onset ? Onset::Other : Onset::None, 0,
            coda,          stress};
}

// Tokens: optional onset c, nucleus 0..2, optional coda c, optional stress *.
inline std::vector<Unit> parse_pattern(std::string_view pattern)
{
    std::vector<Unit> units;
    int stars = 0;
    while (!pattern.empty())
    {
        auto take = [&](char c)
        {
            if (!pattern.starts_with(c))
                return false;
            pattern.remove_prefix(1);
            return true;
        };
        bool head = take('c');
        if (pattern.empty() || pattern.front() < '0' || pattern.front() > '2')
            throw std::logic_error("bad vowel in exception");
        int vowel = pattern.front() - '0';
        pattern.remove_prefix(1);
        bool tail   = take('c');
        bool strong = take('*');
        stars += strong;
        units.push_back(english_unit(vowel, head, tail,
                                     strong ? Stress::Strong : Stress::Weak));
        if (!pattern.empty() && (!take(' ') || pattern.empty()))
            throw std::logic_error("bad exception syntax");
    }
    if (units.empty() || stars != (units.size() > 1))
        throw std::logic_error("bad stress in exception");
    if (units.size() == 1)
        units.front().stress = Stress::Neutral;
    return units;
}

inline bool letter(char32_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// Approximate G2P. Keep only the vowel height and the presence of clusters,
// since these are the features consumed by the oscillator.
inline std::vector<Unit> english_rules(std::string_view word)
{
    struct Rule
    {
        std::string_view spelling;
        int vowel;
    };
    constexpr Rule rules[] = {
        {"eau", 1}, {"igh", 0}, {"air", 1}, {"ear", 2}, {"oo", 2},  {"ee", 2},
        {"ea", 2},  {"ai", 1},  {"ay", 1},  {"ey", 1},  {"oa", 1},  {"ie", 2},
        {"ei", 1},  {"au", 0},  {"ou", 0},  {"ow", 0},  {"oy", 1},  {"oi", 1},
        {"ue", 2},  {"ew", 2},  {"io", 1},  {"ch", -1}, {"sh", -1}, {"th", -1},
        {"ph", -1}, {"wh", -1}, {"ck", -1}, {"ng", -1}, {"qu", -1}, {"gh", -1},
        {"a", 0},   {"e", 1},   {"i", 2},   {"o", 1},   {"u", 2},   {"y", 2}};
    std::vector<Unit> units;
    int cluster = 0;
    for (size_t i = 0; i < word.size();)
    {
        auto rest = word.substr(i);
        if (rest.front() == '\'')
        {
            ++i;
            continue;
        }
        if (rest == "e" && !units.empty() && cluster > 0 &&
            !(cluster > 1 && word.ends_with("le")))
            break;
        int vowel   = -1;
        size_t used = 1;
        if (rest == "ation")
        {
            vowel = 1; // long a /eɪ/, followed by the separate -tion syllable
        }
        else if (rest == "ot" || rest == "ots")
        {
            vowel = 0; // short o in a closed syllable
        }
        else if (rest == "tion")
        {
            // sh + schwa + n
            ++cluster;
            vowel = 1;
            used  = 3;
        }
        else if (!(i == 0 && rest.front() == 'y' && word.size() > 1))
        {
            for (auto r : rules)
            {
                if (rest.starts_with(r.spelling))
                {
                    vowel = r.vowel;
                    used  = r.spelling.size();
                    break;
                }
            }
        }
        i += used;
        if (vowel < 0)
        {
            ++cluster;
            continue;
        }
        if (cluster > 1 && !units.empty())
            units.back().coda = true;
        units.push_back(
            english_unit(vowel, cluster > 0, false, Stress::Neutral));
        cluster = 0;
    }
    if (units.empty())
        return units;
    units.back().coda = cluster != 0;
    if (units.size() > 1)
    {
        size_t index = 0;
        if (word.ends_with("tion"))
            index = units.size() - 2;
        if (word.ends_with("ity") && units.size() >= 3)
            index = units.size() - 3;
        for (auto& u : units)
            u.stress = Stress::Weak;
        units[index].stress = Stress::Strong;
    }
    return units;
}

inline std::vector<Unit> english(std::string_view word)
{
    for (auto entry : exceptions)
        if (entry.text == word)
            return parse_pattern(entry.pattern);
    return english_rules(word);
}
} // namespace voice
