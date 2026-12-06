#include "include/config_ini.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <sstream>
#include <system_error>
#include <utility>

namespace
{
struct Field
{
    std::string value;
    std::filesystem::path file;
    int line = 0;
};

using Section = std::map<std::string, Field, std::less<>>;

struct Raw
{
    std::map<std::string, Section, std::less<>> sections;
    std::map<std::string, int> sectionLine;
};

std::string trim(const std::string& text)
{
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
        return {};
    const auto end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

std::string lower(std::string text)
{
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// 去掉引号外的行内注释; 引号内的 \ 视为转义, 免得 "a\"#b" 被截断。
std::string stripComment(const std::string& text)
{
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        if (quoted && c == '\\')
        {
            ++i;
            continue;
        }
        if (c == '"')
        {
            quoted = !quoted;
            continue;
        }
        if (quoted == false && (c == ';' || c == '#'))
            return trim(text.substr(0, i));
    }
    return trim(text);
}

std::string unquote(const std::string& text)
{
    if (text.size() < 2 || text.front() != '"' || text.back() != '"')
        return text;
    std::string out;
    out.reserve(text.size() - 2);
    for (std::size_t i = 1; i + 1 < text.size(); ++i)
    {
        if (text[i] == '\\' && i + 2 < text.size() &&
            (text[i + 1] == '"' || text[i + 1] == '\\'))
        {
            out += text[++i];
            continue;
        }
        out += text[i];
    }
    return out;
}

std::vector<std::string> splitCommas(const std::string& text)
{
    std::vector<std::string> items;
    std::string current;
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        if (quoted && c == '\\')
        {
            current += c;
            if (i + 1 < text.size())
                current += text[++i];
            continue;
        }
        if (c == '"')
        {
            quoted = !quoted;
            current += c;
            continue;
        }
        if (c == ',' && quoted == false)
        {
            items.push_back(trim(current));
            current.clear();
            continue;
        }
        current += c;
    }
    items.push_back(trim(current));
    return items;
}

bool parseInt(const std::string& text, long long& value)
{
    const auto begin = text.data();
    const auto end   = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc() && result.ptr == end;
}

bool parseDouble(const std::string& text, double& value)
{
    const auto begin = text.data();
    const auto end   = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc() && result.ptr == end;
}

bool looksLegacy(const std::vector<std::string>& lines)
{
    for (const auto& raw : lines)
    {
        const std::string line = trim(raw);
        if (line.empty() || line.front() == ';' || line.front() == '#')
            continue;
        if (line.front() == '[' || line.find('=') != std::string::npos)
            return false;
        if (line.front() == '@')
            return true;

        std::istringstream stream(line);
        std::string key;
        std::string value;
        stream >> key >> value;
        double number = 0;
        if (key.empty() == false && value.empty() == false && parseDouble(value, number))
            return true;
        return false;
    }
    return false;
}

void warning(std::vector<config_ini::Diagnostic>& diagnostics, const std::filesystem::path& file,
             int line, const std::string& message)
{
    diagnostics.push_back({config_ini::Level::Warning, file, line, message});
}

void error(std::vector<config_ini::Diagnostic>& diagnostics, const std::filesystem::path& file,
           int line, const std::string& message)
{
    diagnostics.push_back({config_ini::Level::Error, file, line, message});
}
} // namespace

std::vector<std::string> config_ini::parseList(const std::string& value)
{
    std::vector<std::string> result;
    for (const auto& raw : splitCommas(value))
    {
        const std::string token = unquote(raw);
        if (token.empty())
            continue;

        // 只把整段识别为整数区间; "-3" 是负数, 不是区间。
        const auto dash = token.find('-', token.front() == '-' ? 1 : 0);
        if (dash != std::string::npos && dash > 0 && dash + 1 < token.size())
        {
            long long first = 0;
            long long last  = 0;
            if (parseInt(trim(token.substr(0, dash)), first) &&
                parseInt(trim(token.substr(dash + 1)), last) &&
                (first <= last ? last - first : first - last) <= 10000)
            {
                const long long step = first <= last ? 1 : -1;
                for (long long i = first;; i += step)
                {
                    result.push_back(std::to_string(i));
                    if (i == last)
                        break;
                }
                continue;
            }
        }
        result.push_back(token);
    }
    return result;
}

namespace
{
bool readLines(const std::filesystem::path& path, std::vector<std::string>& lines,
               std::vector<config_ini::Diagnostic>& diagnostics)
{
    std::ifstream file(path, std::ios::binary);
    if (file.is_open() == false)
    {
        std::error_code ec;
        if (std::filesystem::exists(path, ec))
            warning(diagnostics, path, 0, "cannot read file");
        return false;
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        text.erase(0, 3); // UTF-8 BOM

    std::size_t start = 0;
    while (true)
    {
        const auto end = text.find('\n', start);
        std::string line = end == std::string::npos ? text.substr(start) : text.substr(start, end - start);
        if (line.empty() == false && line.back() == '\r')
            line.pop_back();
        lines.push_back(std::move(line));
        if (end == std::string::npos)
            break;
        start = end + 1;
    }
    return true;
}


void parseLegacy(const std::filesystem::path& file, const std::vector<std::string>& lines, Raw& raw,
                 std::vector<config_ini::Diagnostic>& diagnostics)
{
    warning(diagnostics, file, 1, "legacy line format; rewrite as INI");
    int lineNo = 0;
    for (const auto& rawLine : lines)
    {
        ++lineNo;
        std::string line = rawLine;
        const auto hash = line.find('#');
        if (hash != std::string::npos)
            line.erase(hash);
        line = trim(line);
        if (line.empty())
            continue;

        std::istringstream stream(line);
        std::string key;
        std::string value;
        stream >> key >> value;
        double number = 0;
        if (key.empty() || value.empty() || parseDouble(value, number) == false)
        {
            warning(diagnostics, file, lineNo, "invalid legacy line");
            continue;
        }

        if (key == "@steps")
            raw.sections["render"]["steps"] = Field{value, file, lineNo};
        else if (key == "@bake")
            raw.sections["render"]["bake"] =
                Field{(number >= 0.5 || number <= -0.5) ? "true" : "false", file, lineNo};
        else if (key.front() != '@')
            raw.sections["animations." + lower(key)]["frame_ms"] = Field{value, file, lineNo};
        else
            warning(diagnostics, file, lineNo, "unknown legacy key " + key);
    }
}

void parseIni(const std::filesystem::path& file, const std::vector<std::string>& lines, Raw& raw,
              std::vector<config_ini::Diagnostic>& diagnostics)
{
    std::string section;
    int lineNo = 0;
    for (const auto& rawLine : lines)
    {
        ++lineNo;
        const std::string line = trim(rawLine);
        if (line.empty() || line.front() == ';' || line.front() == '#')
            continue;

        if (line.front() == '[')
        {
            const auto close = line.find(']');
            if (close == std::string::npos)
            {
                section.clear();
                warning(diagnostics, file, lineNo, "unterminated section header");
                continue;
            }
            const std::string rest = trim(line.substr(close + 1));
            if (rest.empty() == false && rest.front() != ';' && rest.front() != '#')
                warning(diagnostics, file, lineNo, "text after section header ignored");
            section = lower(trim(line.substr(1, close - 1)));
            if (section.empty())
            {
                section.clear();
                warning(diagnostics, file, lineNo, "empty section name");
                continue;
            }
            raw.sectionLine.try_emplace(section, lineNo);
            continue;
        }

        if (section.empty())
        {
            warning(diagnostics, file, lineNo, "key outside a section");
            continue;
        }

        const auto equal = line.find('=');
        if (equal == std::string::npos)
        {
            warning(diagnostics, file, lineNo, "expected key = value");
            continue;
        }

        const std::string key = lower(trim(line.substr(0, equal)));
        const std::string value = unquote(stripComment(line.substr(equal + 1)));
        if (key.empty())
        {
            warning(diagnostics, file, lineNo, "empty key");
            continue;
        }
        auto& fields = raw.sections[section];
        if (fields.find(key) != fields.end())
            warning(diagnostics, file, lineNo, "duplicate key; last value wins");
        fields.insert_or_assign(key, Field{value, file, lineNo});
    }
}

void parseFile(const std::filesystem::path& file, Raw& raw,
               std::vector<config_ini::Diagnostic>& diagnostics)
{
    std::vector<std::string> lines;
    if (readLines(file, lines, diagnostics) == false)
        return;

    Raw parsed;
    if (looksLegacy(lines))
        parseLegacy(file, lines, parsed, diagnostics);
    else
        parseIni(file, lines, parsed, diagnostics);

    // 跨文件同名键是覆盖, 不算重复; 重复只在本文件内警告。
    for (auto& [section, fields] : parsed.sections)
    {
        auto& target = raw.sections[section];
        for (auto& [key, field] : fields)
            target.insert_or_assign(key, std::move(field));
    }
    for (const auto& [section, line] : parsed.sectionLine)
        raw.sectionLine.try_emplace(section, line);
}
} // namespace


namespace
{
using Diagnostics = std::vector<config_ini::Diagnostic>;

int lineOf(const Raw& raw, const std::string& section)
{
    const auto header = raw.sectionLine.find(section);
    if (header != raw.sectionLine.end())
        return header->second;
    const auto fields = raw.sections.find(section);
    if (fields != raw.sections.end() && fields->second.empty() == false)
        return fields->second.begin()->second.line;
    return 0;
}

std::filesystem::path fileOf(const Raw& raw, const std::string& section)
{
    const auto fields = raw.sections.find(section);
    if (fields != raw.sections.end() && fields->second.empty() == false)
        return fields->second.begin()->second.file;
    return {};
}

bool knownKey(const std::string& key, std::initializer_list<const char*> names)
{
    for (const char* name : names)
        if (key == name)
            return true;
    return false;
}

void warnUnknownKeys(const Section& fields, std::initializer_list<const char*> known,
                     Diagnostics& diagnostics)
{
    for (const auto& [key, field] : fields)
        if (knownKey(key, known) == false)
            warning(diagnostics, field.file, field.line, "unknown key " + key);
}

bool parseBoolValue(const std::string& text, bool& value)
{
    const std::string lowered = lower(trim(text));
    if (lowered == "true")
    {
        value = true;
        return true;
    }
    if (lowered == "false")
    {
        value = false;
        return true;
    }
    return false;
}

int intInRange(const Field& field, int minimum, int maximum, int fallback,
               Diagnostics& diagnostics)
{
    long long value = 0;
    if (parseInt(trim(field.value), value) == false ||
        value < minimum || value > maximum)
    {
        warning(diagnostics, field.file, field.line, "invalid value, using default");
        return fallback;
    }
    return static_cast<int>(value);
}

void applyMeta(const Raw& raw, config_ini::Values& values, Diagnostics& diagnostics)
{
    const auto section = raw.sections.find("meta");
    if (section == raw.sections.end())
        return;
    warnUnknownKeys(section->second, {"version"}, diagnostics);
    const auto field = section->second.find("version");
    if (field == section->second.end())
        return;

    long long version = 0;
    if (parseInt(trim(field->second.value), version) == false || version < 1)
    {
        warning(diagnostics, field->second.file, field->second.line, "invalid version, using 1");
        values.version = config_ini::kVersion;
        return;
    }
    if (version > config_ini::kVersion)
    {
        error(diagnostics, field->second.file, field->second.line,
              "unsupported config version " + std::to_string(version));
        return;
    }
    values.version = static_cast<int>(version);
}

void applyWindow(const Raw& raw, config_ini::Values& values, Diagnostics& diagnostics)
{
    const auto section = raw.sections.find("window");
    if (section == raw.sections.end())
        return;
    warnUnknownKeys(section->second, {"width", "height", "scale"}, diagnostics);

    const auto get = [&section](const char* key) {
        return section->second.find(key);
    };

    if (const auto field = get("width"); field != section->second.end())
        values.width = intInRange(field->second, 0, 100000, 0, diagnostics);
    if (const auto field = get("height"); field != section->second.end())
        values.height = intInRange(field->second, 0, 100000, 0, diagnostics);
    if ((values.width == 0) != (values.height == 0))
    {
        warning(diagnostics, fileOf(raw, "window"), lineOf(raw, "window"),
                "width/height must both be set or both 0; using auto");
        values.width  = 0;
        values.height = 0;
    }
    if (const auto field = get("scale"); field != section->second.end())
    {
        double scale = 0;
        if (parseDouble(trim(field->second.value), scale) && std::isfinite(scale) &&
            scale > 0.0 && scale <= 10.0)
            values.scale = scale;
        else
            warning(diagnostics, field->second.file, field->second.line, "invalid scale, using 1");
    }
}

void applyRender(const Raw& raw, config_ini::Values& values, Diagnostics& diagnostics)
{
    const auto section = raw.sections.find("render");
    if (section == raw.sections.end())
        return;
    warnUnknownKeys(section->second, {"steps", "bake", "cache_frames"}, diagnostics);

    if (const auto field = section->second.find("steps"); field != section->second.end())
        values.steps = intInRange(field->second, 0, config_ini::kMaxSteps, 0, diagnostics);
    if (const auto field = section->second.find("cache_frames"); field != section->second.end())
        values.cacheFrames = intInRange(field->second, config_ini::kMinCacheFrames,
                                        config_ini::kMaxCacheFrames, config_ini::kDefaultCacheFrames,
                                        diagnostics);
    if (const auto field = section->second.find("bake"); field != section->second.end())
    {
        bool bake = false;
        if (parseBoolValue(field->second.value, bake))
            values.bake = bake;
        else
            warning(diagnostics, field->second.file, field->second.line, "invalid bool, using false");
    }
}
} // namespace

namespace
{
const config_ini::Action* findAction(const std::vector<config_ini::Action>& actions,
                                     const std::string& name)
{
    const std::string lowered = lower(name);
    for (const auto& action : actions)
        if (lower(action.name) == lowered)
            return &action;
    return nullptr;
}

void applyUnknownSections(const Raw& raw, Diagnostics& diagnostics)
{
    for (const auto& [section, fields] : raw.sections)
    {
        if (section == "meta" || section == "window" || section == "render" ||
            section == "animations" || section == "emotions" ||
            section.rfind("animations.", 0) == 0)
            continue;
        warning(diagnostics, fileOf(raw, section), lineOf(raw, section),
                "unknown section [" + section + "]");
    }
}

void applyAnimations(const Raw& raw, const std::vector<config_ini::Action>& actions,
                     config_ini::Values& values, Diagnostics& diagnostics)
{
    if (const auto section = raw.sections.find("animations"); section != raw.sections.end())
    {
        warnUnknownKeys(section->second, {"fps"}, diagnostics);
        if (const auto field = section->second.find("fps"); field != section->second.end())
        {
            double fps = 0;
            if (parseDouble(trim(field->second.value), fps) && std::isfinite(fps) &&
                fps >= 1.0 && fps <= 240.0)
            {
                values.fps = fps; // 主循环轮询间隔也用它
                for (const auto& action : actions)
                    values.frameMs[action.name] = 1000.0 / fps;
            }
            else
                warning(diagnostics, field->second.file, field->second.line,
                        "invalid fps, using default");
        }
    }

    for (const auto& [section, fields] : raw.sections)
    {
        if (section.rfind("animations.", 0) != 0)
            continue;
        const std::string name = section.substr(11);
        const config_ini::Action* action = findAction(actions, name);
        if (action == nullptr)
        {
            warning(diagnostics, fileOf(raw, section), lineOf(raw, section),
                    "unknown animation [" + section + "]");
            continue;
        }
        warnUnknownKeys(fields, {"frame_ms", "fps"}, diagnostics);
        const auto frame = fields.find("frame_ms");
        const auto fps = fields.find("fps");

        if (frame != fields.end())
        {
            double ms = 0;
            if (parseDouble(trim(frame->second.value), ms) && std::isfinite(ms) &&
                ms >= 10.0 && ms <= 2000.0)
                values.frameMs[action->name] = ms;
            else
                warning(diagnostics, frame->second.file, frame->second.line,
                        "invalid frame_ms, using default");
        }
        if (fps != fields.end())
        {
            if (frame != fields.end())
            {
                warning(diagnostics, fps->second.file, fps->second.line,
                        "frame_ms wins over fps");
                continue;
            }
            double value = 0;
            if (parseDouble(trim(fps->second.value), value) && std::isfinite(value) &&
                value >= 1.0 && value <= 240.0)
                values.frameMs[action->name] = 1000.0 / value;
            else
                warning(diagnostics, fps->second.file, fps->second.line,
                        "invalid fps, using default");
        }
    }
}

void applyEmotions(const Raw& raw, const std::vector<config_ini::Action>& actions,
                   config_ini::Values& values, Diagnostics& diagnostics)
{
    const auto section = raw.sections.find("emotions");
    if (section == raw.sections.end())
        return;
    // neutral 不覆盖普通动作, 只接受三种非中性情绪
    warnUnknownKeys(section->second, {"happy", "sad", "curious"}, diagnostics);
    for (const char* emotion : {"happy", "sad", "curious"})
    {
        const auto field = section->second.find(emotion);
        if (field == section->second.end())
            continue;
        if (field->second.value.empty())
        {
            warning(diagnostics, field->second.file, field->second.line,
                    "empty animation, using fallback");
            continue;
        }
        // 一行可以写多个候选动作（逗号分隔），运行时随机挑一个。
        // 单个名字的老写法照旧可用。
        std::vector<std::string> candidates;
        const std::string& text = field->second.value;
        std::size_t begin = 0;
        while (begin <= text.size())
        {
            const std::size_t comma = text.find(',', begin);
            const std::string token =
                trim(comma == std::string::npos ? text.substr(begin)
                                                : text.substr(begin, comma - begin));
            if (token.empty() == false)
            {
                const config_ini::Action* action = findAction(actions, token);
                if (action == nullptr)
                    warning(diagnostics, field->second.file, field->second.line,
                            "unknown animation " + token + "; ignored");
                else
                    candidates.push_back(action->name);
            }
            if (comma == std::string::npos)
                break;
            begin = comma + 1;
        }
        if (candidates.empty())
        {
            warning(diagnostics, field->second.file, field->second.line,
                    std::string("no usable animation for ") + emotion + "; using fallback");
            continue;
        }
        values.emotionAnimation[emotion] = candidates;
    }
}
} // namespace

config_ini::Values config_ini::makeDefaults(const std::vector<Action>& actions)
{
    Values values;
    for (const auto& action : actions)
        values.frameMs[action.name] =
            lower(action.name) == "idle" && action.keys > 0 ? 3000.0 / static_cast<double>(action.keys)
                                                            : 100.0;
    return values;
}

bool config_ini::Result::hasError() const
{
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.level == Level::Error)
            return true;
    return false;
}

config_ini::Result config_ini::load(const std::vector<std::filesystem::path>& files,
                                    const std::vector<Action>& actions)
{
    Result result;
    result.values = makeDefaults(actions);
    Raw raw;
    for (const auto& file : files)
        if (file.empty() == false)
            parseFile(file, raw, result.diagnostics);

    applyMeta(raw, result.values, result.diagnostics);
    applyWindow(raw, result.values, result.diagnostics);
    applyRender(raw, result.values, result.diagnostics);
    applyAnimations(raw, actions, result.values, result.diagnostics);
    applyEmotions(raw, actions, result.values, result.diagnostics);
    applyUnknownSections(raw, result.diagnostics);
    return result;
}

