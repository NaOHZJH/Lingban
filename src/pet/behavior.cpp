#include "include/behavior.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>
#include <utility>

namespace
{
struct Field
{
    std::string value;
    int line = 0;
};

using Section = std::map<std::string, Field, std::less<>>;

struct Document
{
    std::map<std::string, Section, std::less<>> sections;
    std::map<std::string, int> sectionLines;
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

bool parseInt(const std::string& text, long long& value)
{
    const auto begin  = text.data();
    const auto end    = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc() && result.ptr == end;
}

bool parseBool(const std::string& text, bool& value)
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

void warning(std::vector<config_ini::Diagnostic>& diagnostics,
             const std::filesystem::path& file, int line,
             const std::string& message)
{
    diagnostics.push_back({config_ini::Level::Warning, file, line, message});
}

void error(std::vector<config_ini::Diagnostic>& diagnostics,
           const std::filesystem::path& file, int line,
           const std::string& message)
{
    diagnostics.push_back({config_ini::Level::Error, file, line, message});
}

std::string utf8(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

int lineOf(const Document& document, const std::string& section)
{
    const auto header = document.sectionLines.find(section);
    if (header != document.sectionLines.end())
        return header->second;
    const auto fields = document.sections.find(section);
    if (fields != document.sections.end() && fields->second.empty() == false)
        return fields->second.begin()->second.line;
    return 0;
}

bool readDocument(const std::filesystem::path& file, Document& document,
                  std::vector<config_ini::Diagnostic>& diagnostics)
{
    std::ifstream input(file, std::ios::binary);
    if (!input)
    {
        error(diagnostics, file, 0, "cannot read behavior.conf");
        return false;
    }

    std::string section;
    std::string line;
    int lineNo = 0;
    bool first = true;
    while (std::getline(input, line))
    {
        ++lineNo;
        if (first)
        {
            first = false;
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF)
                line.erase(0, 3);
        }
        if (line.empty() == false && line.back() == '\r')
            line.pop_back();

        const std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#')
            continue;

        if (trimmed.front() == '[')
        {
            const auto close = trimmed.find(']');
            if (close == std::string::npos)
            {
                error(diagnostics, file, lineNo, "unterminated section header");
                section.clear();
                continue;
            }
            const std::string rest = trim(trimmed.substr(close + 1));
            if (rest.empty() == false && rest.front() != ';' &&
                rest.front() != '#')
                warning(diagnostics, file, lineNo,
                        "text after section header ignored");
            section = lower(trim(trimmed.substr(1, close - 1)));
            if (section.empty())
            {
                warning(diagnostics, file, lineNo, "empty section name");
                section.clear();
                continue;
            }
            document.sectionLines.try_emplace(section, lineNo);
            continue;
        }

        if (section.empty())
        {
            warning(diagnostics, file, lineNo, "key outside a section");
            continue;
        }

        const auto equal = trimmed.find('=');
        if (equal == std::string::npos)
        {
            warning(diagnostics, file, lineNo, "expected key = value");
            continue;
        }

        const std::string key = lower(trim(trimmed.substr(0, equal)));
        const std::string value =
            unquote(stripComment(trimmed.substr(equal + 1)));
        if (key.empty())
        {
            warning(diagnostics, file, lineNo, "empty key");
            continue;
        }
        auto& fields = document.sections[section];
        if (fields.find(key) != fields.end())
            warning(diagnostics, file, lineNo,
                    "duplicate key; last value wins");
        fields.insert_or_assign(key, Field{value, lineNo});
    }
    return true;
}
} // namespace

Behavior::Behavior(Log& logger, const std::filesystem::path& characterDir,
                   const std::vector<std::string>& animations)
    : logger_(logger), file_(characterDir / L"behavior.conf"),
      animations_(animations.begin(), animations.end())
{
    load();
    stamp_ = snapshot();
}

Behavior::Stamp Behavior::snapshot() const
{
    Stamp stamp;
    stamp.path = file_;
    std::error_code ec;
    stamp.exists = std::filesystem::exists(file_, ec);
    if (stamp.exists)
    {
        stamp.time = std::filesystem::last_write_time(file_, ec);
        stamp.size = std::filesystem::file_size(file_, ec);
    }
    return stamp;
}

bool Behavior::poll()
{
    auto current = snapshot();
    if (current == stamp_)
        return false;
    stamp_ = std::move(current);
    load();
    stamp_ = snapshot();
    return true;
}
bool Behavior::load()
{
    std::error_code ec;
    const bool exists = std::filesystem::exists(file_, ec);
    if (!exists)
    {
        if (ec)
        {
            std::vector<config_ini::Diagnostic> diagnostics;
            error(diagnostics, file_, 0, "cannot access behavior.conf");
            diagnostics_ = std::move(diagnostics);
            lastError_   = true;
            logDiagnostics();
            logger_.error(
                "Behavior",
                "behavior.conf inaccessible; keeping previous/legacy");
            return false;
        }
        const bool wasActive = active_;
        active_              = false;
        rules_.clear();
        diagnostics_.clear();
        lastError_ = false;
        version_   = 1;
        if (wasActive)
            logger_.info("Behavior",
                         "behavior.conf removed; using legacy behavior");
        return true;
    }

    Document document;
    std::vector<config_ini::Diagnostic> diagnostics;
    if (!readDocument(file_, document, diagnostics))
    {
        diagnostics_ = std::move(diagnostics);
        lastError_   = true;
        logDiagnostics();
        logger_.error("Behavior",
                      "behavior.conf unreadable; keeping previous/legacy");
        return false;
    }

    int version = 1;
    if (const auto meta = document.sections.find("meta");
        meta != document.sections.end())
    {
        for (const auto& [key, field] : meta->second)
            if (key != "version")
                warning(diagnostics, file_, field.line,
                        "unknown meta key " + key);
        if (const auto field = meta->second.find("version");
            field != meta->second.end())
        {
            long long parsed = 0;
            if (parseInt(field->second.value, parsed) == false || parsed < 1)
                warning(diagnostics, file_, field->second.line,
                        "invalid version, using 1");
            else if (parsed > 1)
                error(diagnostics, file_, field->second.line,
                      "unsupported behavior version " + std::to_string(parsed));
            else
                version = static_cast<int>(parsed);
        }
    }

    std::vector<Rule> rules;
    std::set<int> priorities;
    for (const auto& [section, fields] : document.sections)
    {
        if (section == "meta")
            continue;
        if (section.rfind("rule.", 0) != 0)
        {
            error(diagnostics, file_, lineOf(document, section),
                  "unknown section [" + section + "]");
            continue;
        }

        const std::string name = section.substr(5);
        if (name.empty())
        {
            error(diagnostics, file_, lineOf(document, section),
                  "empty rule name");
            continue;
        }

        Rule rule;
        rule.name         = name;
        bool hasAnimation = false;
        bool hasWander    = false;
        for (const auto& [key, field] : fields)
        {
            const std::string& value = field.value;
            if (key == "priority")
            {
                long long parsed = 0;
                if (parseInt(value, parsed) == false || parsed < 0 ||
                    parsed > 1000000000ll)
                    error(diagnostics, file_, field.line, "invalid priority");
                else
                    rule.priority = static_cast<int>(parsed);
            }
            else if (key == "animation")
            {
                if (value.empty())
                    error(diagnostics, file_, field.line,
                          "animation cannot be empty");
                else
                {
                    rule.animation = value;
                    hasAnimation   = true;
                }
            }
            else if (key == "wander")
            {
                bool parsed = false;
                if (parseBool(value, parsed))
                {
                    rule.wander = parsed;
                    hasWander   = true;
                }
                else
                    error(diagnostics, file_, field.line,
                          "invalid wander bool");
            }
            else if (key == "idle_ms")
            {
                long long parsed = 0;
                if (parseInt(value, parsed) == false || parsed < 0 ||
                    parsed > 86400000ll)
                    error(diagnostics, file_, field.line, "invalid idle_ms");
                else
                    rule.idleMs = static_cast<int>(parsed);
            }
            else if (key == "has_animation")
            {
                if (value.empty())
                    error(diagnostics, file_, field.line,
                          "has_animation cannot be empty");
                else
                    rule.hasAnimationCondition = value;
            }
            else if (key == "dragging" || key == "dialog_visible" ||
                     key == "dialog_hovered" || key == "chat_waiting" ||
                     key == "chat_speaking" || key == "walking")
            {
                bool parsed = false;
                if (parseBool(value, parsed) == false)
                {
                    error(diagnostics, file_, field.line,
                          "invalid bool for " + key);
                    continue;
                }
                if (key == "dragging")
                    rule.dragging = parsed;
                else if (key == "dialog_visible")
                    rule.dialogVisible = parsed;
                else if (key == "dialog_hovered")
                    rule.dialogHovered = parsed;
                else if (key == "chat_waiting")
                    rule.chatWaiting = parsed;
                else if (key == "chat_speaking")
                    rule.chatSpeaking = parsed;
                else
                    rule.walking = parsed;
            }
            else
            {
                error(diagnostics, file_, field.line, "unknown key " + key);
            }
        }

        if (hasAnimation == false && hasWander == false)
            error(diagnostics, file_, lineOf(document, section),
                  "rule has no action");
        if (rule.animation.empty() == false &&
            animations_.count(rule.animation) == 0)
        {
            warning(diagnostics, file_, lineOf(document, section),
                    "unknown animation " + rule.animation + "; using idle");
            rule.animation = animations_.count("idle") != 0 ? "idle" : "";
        }
        if (rule.hasAnimationCondition &&
            animations_.count(*rule.hasAnimationCondition) == 0)
            warning(diagnostics, file_, lineOf(document, section),
                    "has_animation " + *rule.hasAnimationCondition +
                        " will never match");
        if (priorities.insert(rule.priority).second == false)
            warning(diagnostics, file_, lineOf(document, section),
                    "duplicate priority " + std::to_string(rule.priority));
        rules.push_back(std::move(rule));
    }

    if (rules.empty())
        error(diagnostics, file_, 0, "behavior.conf has no rules");

    std::sort(rules.begin(), rules.end(),
              [](const Rule& a, const Rule& b)
              {
                  if (a.priority != b.priority)
                      return a.priority < b.priority;
                  return a.name < b.name;
              });

    diagnostics_ = std::move(diagnostics);
    lastError_   = std::any_of(diagnostics_.begin(), diagnostics_.end(),
                               [](const config_ini::Diagnostic& d)
                               { return d.level == config_ini::Level::Error; });
    logDiagnostics();
    if (lastError_)
    {
        logger_.error("Behavior",
                      "behavior.conf invalid; keeping previous/legacy");
        return false;
    }

    rules_   = std::move(rules);
    version_ = version;
    active_  = true;
    logger_.info("Behavior", utf8(file_) +
                                 " version=" + std::to_string(version_) +
                                 " rules=" + std::to_string(rules_.size()));
    return true;
}

bool Behavior::matches(const Rule& rule, const BehaviorContext& context) const
{
    const auto check = [](const std::optional<bool>& expected, bool actual)
    { return expected.has_value() == false || *expected == actual; };
    if (check(rule.dragging, context.dragging) == false)
        return false;
    if (check(rule.dialogVisible, context.dialogVisible) == false)
        return false;
    if (check(rule.dialogHovered, context.dialogHovered) == false)
        return false;
    if (check(rule.chatWaiting, context.chatState == Chat::State::kWaiting) ==
        false)
        return false;
    if (check(rule.chatSpeaking, context.chatState == Chat::State::kSpeaking) ==
        false)
        return false;
    if (check(rule.walking, context.walking) == false)
        return false;
    if (rule.idleMs && context.idle.count() < *rule.idleMs)
        return false;
    if (rule.hasAnimationCondition &&
        animations_.count(*rule.hasAnimationCondition) == 0)
        return false;
    return true;
}

BehaviorDecision Behavior::tick(const BehaviorContext& context) const
{
    if (active_ == false)
        return {};
    for (const auto& rule : rules_)
        if (matches(rule, context))
            return {rule.animation, rule.wander};
    return {"idle", false};
}

void Behavior::logDiagnostics() const
{
    for (const auto& diagnostic : diagnostics_)
    {
        const std::string where =
            diagnostic.line > 0
                ? utf8(diagnostic.file) + ":" + std::to_string(diagnostic.line)
                : utf8(diagnostic.file);
        if (diagnostic.level == config_ini::Level::Error)
            logger_.error("Behavior", where + " " + diagnostic.message);
        else
            logger_.warning("Behavior", where + " " + diagnostic.message);
    }
}
