#pragma once
#include "english.hpp"
#include <numeric>

namespace voice
{
struct Reading
{
    char32_t character;
    std::string_view pinyin;
};
inline constexpr Reading dictionary[] = {
#include "data/pinyin.inc"
};

inline Unit chinese(std::string_view pinyin)
{
    if (pinyin.size() < 2 || pinyin.back() < '1' || pinyin.back() > '5')
        throw std::logic_error("bad tone");
    int tone = pinyin.back() - '0';
    pinyin.remove_suffix(1);
    auto first  = pinyin.front();
    Onset onset = Onset::None;
    if (std::string_view("bpmfdtnlgkhjqxrzcs").find(first) !=
        std::string_view::npos)
    {
        onset = Onset::Other;
        if (std::string_view("bptdkg").find(first) != std::string_view::npos)
            onset = Onset::Stop;
        if (std::string_view("fhxrs").find(first) != std::string_view::npos)
            onset = Onset::Fricative;
        pinyin.remove_prefix(pinyin.starts_with("zh") ||
                                     pinyin.starts_with("sh") ||
                                     pinyin.starts_with("ch")
                                 ? 2
                                 : 1);
    }
    // Orthographic y/w are included in finals. v denotes ü.
    if ((first == 'j' || first == 'q' || first == 'x') &&
        (pinyin == "u" || pinyin == "un"))
        return {Kind::Chinese, 5, onset, tone};
    constexpr std::string_view finals[] = {
        " a ai an ang ao ia ian iang iao ua uai uan uang wa wai wan wang ya "
        "yan yang yao yuan ",
        " o ong ou iong iu uo wo yo yong you ",
        " e ei en eng er ie ue ve wei wen weng ye yue ",
        " i in ing ui yi yin ying ",
        " u un wu ",
        " v yu yun "};
    auto key = " " + std::string(pinyin) + " ";
    for (int i = 0; i < 6; ++i)
        if (finals[i].find(key) != std::string_view::npos)
            return {Kind::Chinese, i, onset, tone};
    throw std::logic_error("unknown final: " + key);
}

inline std::u32string decode(std::string_view bytes)
{
    if (bytes.starts_with("\xEF\xBB\xBF"))
        bytes.remove_prefix(3);
    std::u32string result;
    for (size_t i = 0; i < bytes.size();)
    {
        if (result.size() == 10000)
            throw std::length_error("input exceeds 10000 code points");
        const auto start = i;
        auto invalid     = [&]()
        {
            throw std::invalid_argument("invalid UTF-8 at byte " +
                                        std::to_string(start));
        };
        unsigned char first = bytes[i++];
        if (first < 128)
        {
            result.push_back(first);
            continue;
        }
        if (first < 0xc2 || first > 0xf4)
            invalid();
        int n       = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        char32_t cp = first & (0x3f >> n);
        for (int j = 0; j < n; ++j)
        {
            if (i == bytes.size())
                invalid();
            unsigned char b = bytes[i++];
            if ((b & 0xc0) != 0x80)
                invalid();
            cp = cp * 64 + (b & 63);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
            invalid();
        result.push_back(cp);
    }
    return result;
}

inline bool newline(char32_t c)
{
    return c == '\r' || c == '\n' || c == 0x85 || c == 0x2028 || c == 0x2029;
}
inline bool blank(char32_t c)
{
    return newline(c) || c == 32 || (c >= 9 && c <= 13) || c == 160 ||
           c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x202f ||
           c == 0x205f || c == 0x3000;
}

struct Text
{
    std::vector<Unit> units;
    std::vector<std::string> warnings;
};

inline Text analyze(std::string_view utf8)
{
    Text text;
    auto input = decode(utf8);
    if (std::all_of(input.begin(), input.end(), blank))
        return text;
    for (size_t i = 0; i < input.size();)
    {
        size_t start = i;
        char32_t c   = input[i++];
        auto add     = [&](Unit u)
        {
            u.position = start;
            text.units.push_back(u);
        };
        auto fallback = [&](unsigned k, std::string reason)
        {
            constexpr int scale[] = {0, 2, 4, 7, 9};
            add({Kind::Fallback, 60 + scale[k % 5]});
            text.warnings.push_back("code point " + std::to_string(start + 1) +
                                    ": " + reason + "; using fallback");
        };
        if (letter(c))
        {
            std::string word;
            for (--i; i < input.size(); ++i)
            {
                char32_t ch = input[i];
                if (letter(ch))
                    word += static_cast<char>(ch >= 'a' ? ch : ch + 32);
                else if ((ch == '\'' || ch == U'’') && i + 1 < input.size() &&
                         letter(input[i + 1]))
                    word += '\'';
                else
                    break;
            }
            auto syllables = english(word);
            if (syllables.empty())
                fallback(std::accumulate(word.begin(), word.end(), 0u),
                         "word without vowel");
            for (auto u : syllables)
                add(u);
        }
        else if (c >= 0x4e00 && c <= 0x9fff)
        {
            auto entry = std::lower_bound(
                std::begin(dictionary), std::end(dictionary), c,
                [](Reading r, char32_t key) { return r.character < key; });
            if (entry == std::end(dictionary) || entry->character != c)
                fallback(c, "missing Chinese reading");
            else
                add(chinese(entry->pinyin));
        }
        else if (newline(c))
        {
            if (c == '\r' && i < input.size() && input[i] == '\n')
                ++i;
            add({Kind::Rest, 500});
        }
        else if (blank(c))
            add({Kind::Rest, 150});
        else if (std::u32string_view(U",，;；:：、").find(c) !=
                 std::u32string_view::npos)
            add({Kind::Rest, 120});
        else if (std::u32string_view(U".!?。！？").find(c) !=
                 std::u32string_view::npos)
            add({Kind::Rest, 350});
        else if (std::u32string_view(U"\"'“”‘’「」『』《》()（）【】[]{}-—–")
                     .find(c) == std::u32string_view::npos)
            fallback(c, "unsupported character");
    }
    return text;
}
} // namespace voice
