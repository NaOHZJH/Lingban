#include "card.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
constexpr std::size_t kMaxCardBytes = 256 * 1024;
constexpr std::size_t kMaxPromptBytes = 256 * 1024;
constexpr std::size_t kMaxIdLength = 64;
constexpr std::size_t kMaxVersionLength = 64;
constexpr std::size_t kMaxNameLength = 64;

const std::set<std::string> kEmotions = {"neutral", "happy", "sad", "curious"};
const std::map<std::string, std::string> kDefaultEmotions = {
    {"neutral", "idle"}, {"happy", "happy"}, {"sad", "sad"}, {"curious", "curious"}};

std::string pathUtf8(const std::filesystem::path &path)
{
    return toUtf8(path.wstring());
}

std::string trimAscii(const std::string &text)
{
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
        return {};
    const auto end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

bool hasAsciiControl(const std::string &text)
{
    for (const unsigned char value : text)
        if (value < 0x20 || value == 0x7F)
            return true;
    return false;
}

std::size_t utf8Length(const std::string &text)
{
    std::size_t count = 0;
    for (const unsigned char value : text)
        if ((value & 0xC0) != 0x80)
            ++count;
    return count;
}

bool prefixEqualNoCase(const std::wstring &text, const std::wstring &prefix)
{
    if (text.size() < prefix.size())
        return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (std::towlower(text[i]) != std::towlower(prefix[i]))
            return false;
    return true;
}

bool validUtf8(const std::string &text)
{
    return text.empty() || toWide(text).empty() == false;
}

bool validId(const std::string &id)
{
    if (id.empty() || id.size() > kMaxIdLength)
        return false;
    const auto alnum = [](const unsigned char value) {
        return (value >= '0' && value <= '9') || (value >= 'A' && value <= 'Z') ||
               (value >= 'a' && value <= 'z');
    };
    if (alnum(static_cast<unsigned char>(id.front())) == false)
        return false;
    for (const unsigned char value : id)
        if (alnum(value) == false && value != '.' && value != '_' && value != '-')
            return false;

    std::string upper = id;
    for (char &value : upper)
        if (value >= 'a' && value <= 'z')
            value = static_cast<char>(value - 'a' + 'A');
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
        return false;
    if (upper.size() == 4 && (upper.rfind("COM", 0) == 0 || upper.rfind("LPT", 0) == 0) &&
        upper[3] >= '1' && upper[3] <= '9')
        return false;
    return true;
}

bool validAction(const std::string &action)
{
    if (action.empty() || action.size() > 64 || action == "." || action == "..")
        return false;
    for (const unsigned char value : action)
    {
        const bool letter = (value >= '0' && value <= '9') || (value >= 'A' && value <= 'Z') ||
                            (value >= 'a' && value <= 'z');
        if (letter == false && value != '.' && value != '_' && value != '-')
            return false;
    }
    return true;
}

std::string lowerExtension(const std::filesystem::path &path)
{
    std::wstring extension = path.extension().wstring();
    for (wchar_t &value : extension)
        if (value >= L'A' && value <= L'Z')
            value = static_cast<wchar_t>(value - L'A' + L'a');
    return toUtf8(extension);
}

bool readLimited(const std::filesystem::path &path, std::size_t limit, std::string &out,
                 std::string &error)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec)
    {
        error = "无法读取：" + pathUtf8(path);
        return false;
    }
    if (size > limit)
    {
        error = "文件超过 " + std::to_string(limit) + " 字节上限：" + pathUtf8(path);
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (input.is_open() == false)
    {
        error = "无法读取：" + pathUtf8(path);
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    if (out.size() > limit)
    {
        error = "文件超过 " + std::to_string(limit) + " 字节上限：" + pathUtf8(path);
        return false;
    }
    return true;
}

void stripBom(std::string &text)
{
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.erase(0, 3);
}

bool resolveInside(const std::filesystem::path &base, const std::string &value,
                   const char *field, std::filesystem::path &out, std::string &error)
{
    if (value.empty())
    {
        error = std::string(field) + " 必须为非空相对路径";
        return false;
    }
    const std::wstring wide = toWide(value);
    if (wide.empty())
    {
        error = std::string(field) + " 不是有效的 UTF-8";
        return false;
    }
    const std::filesystem::path relative(wide);
    if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
    {
        error = std::string(field) + " 必须为相对路径";
        return false;
    }

    std::error_code ec;
    std::filesystem::path baseAbs = std::filesystem::weakly_canonical(base, ec);
    if (ec)
        baseAbs = std::filesystem::absolute(base, ec);
    const std::filesystem::path candidate = (baseAbs / relative).lexically_normal();
    std::filesystem::path resolved = std::filesystem::weakly_canonical(candidate, ec);
    if (ec)
        resolved = candidate.lexically_normal();

    // Windows 路径大小写不敏感；用规范化后的前缀判断归属，避免 relative() 的
    // 大小写差异把合法路径误判为越界。weakly_canonical 已解析掉符号链接。
    const std::wstring baseText = baseAbs.wstring();
    const std::wstring resolvedText = resolved.wstring();
    const bool same = resolvedText.size() == baseText.size() && prefixEqualNoCase(resolvedText, baseText);
    const bool child = resolvedText.size() > baseText.size() &&
                       prefixEqualNoCase(resolvedText, baseText) &&
                       (resolvedText[baseText.size()] == L'\\' || resolvedText[baseText.size()] == L'/');
    if (same == false && child == false)
    {
        error = std::string(field) + " 不能指向角色卡目录之外";
        return false;
    }
    out = resolved;
    return true;
}

struct DuplicateGuard
{
    std::vector<std::set<std::string>> objects;
    bool duplicate = false;

    bool operator()(int, nlohmann::json::parse_event_t event, nlohmann::json &parsed)
    {
        using Event = nlohmann::json::parse_event_t;
        if (event == Event::object_start)
        {
            objects.emplace_back();
        }
        else if (event == Event::object_end)
        {
            if (objects.empty() == false)
                objects.pop_back();
        }
        else if (event == Event::key && objects.empty() == false && parsed.is_string())
        {
            if (objects.back().insert(parsed.get<std::string>()).second == false)
            {
                duplicate = true;
                return false;
            }
        }
        return true;
    }
};

std::uint64_t fnv1a(const std::string &data, std::uint64_t hash = 14695981039346656037ull)
{
    for (const unsigned char value : data)
    {
        hash ^= value;
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string hex64(std::uint64_t value)
{
    char buffer[17] = {};
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
    return buffer;
}
} // namespace

std::string toUtf8(const std::wstring &text)
{
    if (text.empty())
        return {};
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0)
        return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring toWide(const std::string &text)
{
    if (text.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0)
        return {};
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

bool isPetAppearanceDirectory(const std::filesystem::path &directory)
{
    try
    {
        for (const auto &action : std::filesystem::directory_iterator(directory))
        {
            if (action.is_directory() == false)
                continue;
            for (const auto &file : std::filesystem::directory_iterator(action.path()))
                if (file.is_regular_file() && lowerExtension(file.path()) == ".png")
                    return true;
        }
    }
    catch (const std::filesystem::filesystem_error &)
    {
        return false;
    }
    return false;
}

bool loadCharacterCard(const std::filesystem::path &cardPath, CharacterCard &card, std::string &error)
{
    error.clear();
    std::error_code ec;
    const std::filesystem::path resolved = std::filesystem::weakly_canonical(cardPath, ec);
    const std::filesystem::path file = ec ? cardPath : resolved;
    const auto fail = [&](const std::string &message) {
        error = "角色卡 " + pathUtf8(file) + "：" + message;
        return false;
    };

    if (std::filesystem::is_regular_file(file, ec) == false)
        return fail("文件不存在");

    std::string text;
    std::string readError;
    if (readLimited(file, kMaxCardBytes, text, readError) == false)
        return fail(readError);
    stripBom(text);
    if (validUtf8(text) == false)
        return fail("不是有效的 UTF-8");

    DuplicateGuard guard;
    nlohmann::json data;
    try
    {
        data = nlohmann::json::parse(text, guard);
    }
    catch (const std::exception &)
    {
        return fail(guard.duplicate ? "存在重复字段" : "不是有效的 JSON");
    }
    if (data.is_object() == false)
        return fail("顶层必须为对象");

    const std::set<std::string> allowed = {"schema_version", "id", "version", "name",
                                           "system_prompt", "prompt_file", "appearance",
                                           "emotion_actions"};
    for (const auto &[key, value] : data.items())
        if (allowed.count(key) == 0)
            return fail("存在未知字段：" + key);

    const auto schema = data.find("schema_version");
    if (schema == data.end() || schema->is_number_integer() == false)
        return fail("schema_version 必须为整数 1");
    const bool schemaOne = schema->is_number_unsigned()
                               ? schema->get<unsigned long long>() == 1
                               : schema->get<long long>() == 1;
    if (schemaOne == false)
        return fail("schema_version 必须为整数 1");

    const auto idNode = data.find("id");
    if (idNode == data.end() || idNode->is_string() == false ||
        validId(idNode->get<std::string>()) == false)
        return fail("id 必须匹配 [A-Za-z0-9][A-Za-z0-9._-]{0,63} 且非 Windows 保留名");
    const std::string id = idNode->get<std::string>();

    const auto textField = [&](const char *key, std::size_t limit, std::string &out) {
        const auto node = data.find(key);
        if (node == data.end() || node->is_string() == false)
            return fail(std::string(key) + " 必须为非空字符串");
        const std::string value = node->get<std::string>();
        if (value.empty() || hasAsciiControl(value))
            return fail(std::string(key) + " 必须为非空字符串且不含控制字符");
        if (validUtf8(value) == false)
            return fail(std::string(key) + " 不是有效的 UTF-8");
        if (utf8Length(value) > limit)
            return fail(std::string(key) + " 超过 " + std::to_string(limit) + " 个字符");
        out = trimAscii(value);
        if (out.empty())
            return fail(std::string(key) + " 必须为非空字符串");
        return true;
    };

    std::string version;
    std::string name;
    if (textField("version", kMaxVersionLength, version) == false)
        return false;
    if (textField("name", kMaxNameLength, name) == false)
        return false;

    const bool hasInline = data.contains("system_prompt");
    const bool hasFile = data.contains("prompt_file");
    if (hasInline == hasFile)
        return fail("system_prompt 与 prompt_file 必须且只能提供一个");

    std::string prompt;
    if (hasInline)
    {
        const auto &node = data["system_prompt"];
        if (node.is_string() == false)
            return fail("system_prompt 必须为字符串");
        prompt = trimAscii(node.get<std::string>());
        if (validUtf8(prompt) == false)
            return fail("system_prompt 不是有效的 UTF-8");
        if (prompt.empty())
            return fail("system_prompt 不能为空");
        if (prompt.find('\0') != std::string::npos)
            return fail("system_prompt 不能包含 NUL");
    }
    else
    {
        const auto &node = data["prompt_file"];
        if (node.is_string() == false)
            return fail("prompt_file 必须为非空相对路径");
        const std::string value = node.get<std::string>();
        std::filesystem::path promptPath;
        if (resolveInside(file.parent_path(), value, "prompt_file", promptPath, error) == false)
            return fail(error);
        if (std::filesystem::is_regular_file(promptPath, ec) == false)
            return fail("prompt_file 不存在：" + value);
        std::string promptError;
        if (readLimited(promptPath, kMaxPromptBytes, prompt, promptError) == false)
            return fail(promptError);
        stripBom(prompt);
        if (validUtf8(prompt) == false)
            return fail("提示词不是有效的 UTF-8");
        prompt = trimAscii(prompt);
        if (prompt.empty())
            return fail("提示词不能为空");
        if (prompt.find('\0') != std::string::npos)
            return fail("提示词不能包含 NUL");
    }

    const auto appearanceNode = data.find("appearance");
    if (appearanceNode == data.end() || appearanceNode->is_string() == false)
        return fail("appearance 必须为非空相对路径");
    std::filesystem::path appearance;
    if (resolveInside(file.parent_path(), appearanceNode->get<std::string>(), "appearance",
                      appearance, error) == false)
        return fail(error);
    if (std::filesystem::is_directory(appearance, ec) == false)
        return fail("appearance 目录不存在");
    if (isPetAppearanceDirectory(appearance) == false)
        return fail("appearance 目录中没有动作子目录或 PNG 帧");

    std::map<std::string, std::string> emotions = kDefaultEmotions;
    const auto emotionsNode = data.find("emotion_actions");
    if (emotionsNode != data.end())
    {
        if (emotionsNode->is_object() == false)
            return fail("emotion_actions 必须为对象");
        for (const auto &[emotion, action] : emotionsNode->items())
        {
            if (kEmotions.count(emotion) == 0)
                return fail("emotion_actions 存在未知情绪：" + emotion);
            if (action.is_string() == false || validAction(action.get<std::string>()) == false)
                return fail("emotion_actions." + emotion + " 必须为单段动作名");
            emotions[emotion] = action.get<std::string>();
        }
    }

    card.schemaVersion = 1;
    card.id = id;
    card.version = version;
    card.nameUtf8 = name;
    card.systemPromptUtf8 = prompt;
    card.cardPath = file;
    card.appearance = appearance;
    card.emotionActions = std::move(emotions);
    return true;
}

std::vector<std::filesystem::path> scanCharacterCards(const std::filesystem::path &root)
{
    std::vector<std::filesystem::path> result;
    std::error_code ec;
    if (std::filesystem::is_directory(root, ec) == false)
        return result;
    for (const auto &entry : std::filesystem::directory_iterator(root, ec))
    {
        if (ec || entry.is_directory() == false)
            continue;
        const auto name = entry.path().filename().wstring();
        if (name.empty() == false && name.front() == L'.')
            continue; // 导入暂存/备份目录不当作角色卡
        const auto cardPath = entry.path() / "card.json";
        CharacterCard card;
        std::string error;
        if (loadCharacterCard(cardPath, card, error))
            result.push_back(card.cardPath);
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::string emotionActionFor(const CharacterCard &card, const std::string &emotion)
{
    const auto found = card.emotionActions.find(emotion);
    if (found == card.emotionActions.end() || found->second.empty())
        return "idle";
    return found->second;
}

std::string characterPersonaSignature(const std::filesystem::path &cardPath)
{
    CharacterCard card;
    std::string error;
    if (loadCharacterCard(cardPath, card, error) == false)
        return "invalid";
    const std::string material = "v1\n" + card.id + "\n" + card.version + "\n" + card.nameUtf8 +
                                 "\n" + card.systemPromptUtf8;
    return hex64(fnv1a(material));
}

std::string characterBundleSignature(const std::filesystem::path &cardPath)
{
    CharacterCard card;
    std::string error;
    if (loadCharacterCard(cardPath, card, error) == false)
        return "invalid";

    std::string material = characterPersonaSignature(cardPath) + "\n" + pathUtf8(card.appearance);
    for (const auto &[emotion, action] : card.emotionActions)
        material += "\n" + emotion + "=" + action;

    std::vector<std::string> entries;
    try
    {
        for (const auto &entry : std::filesystem::recursive_directory_iterator(card.appearance))
        {
            if (entry.is_regular_file() == false)
                continue;
            const auto relative = std::filesystem::relative(entry.path(), card.appearance);
            const auto size = entry.file_size();
            const auto stamp = entry.last_write_time().time_since_epoch().count();
            entries.push_back(pathUtf8(relative) + "|" +
                              std::to_string(static_cast<unsigned long long>(size)) + "|" +
                              std::to_string(static_cast<long long>(stamp)));
        }
    }
    catch (const std::filesystem::filesystem_error &)
    {
    }
    std::sort(entries.begin(), entries.end());
    for (const auto &entry : entries)
        material += "\n" + entry;
    return hex64(fnv1a(material));
}
