#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include "include/persona_card.hpp"
#include "persona_default.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

namespace
{
constexpr std::size_t kMaxPromptBytes   = 256 * 1024;
constexpr std::size_t kMaxBodyBytes     = 512 * 1024;
constexpr std::size_t kMaxResponseBytes = 4 * 1024;
constexpr int kHttpTimeoutMs            = 1000;
constexpr char kDefaultPersonaId[]      = "lingban";
constexpr char kDefaultPersonaVersion[] = "1";

std::string utf8Path(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

// shortcut: FNV-1a 64 用于 id/version；碰撞概率可忽略，需要防篡改或强唯一时改用
// SHA-256。
std::uint64_t fnv1a(std::string_view data)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (char ch : data)
    {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string hex16(std::uint64_t value)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i)
    {
        out[static_cast<std::size_t>(i)] = digits[value & 0xF];
        value >>= 4;
    }
    return out;
}

// 桌宠显示名: 取首个 "# xxx 角色卡" 标题里的 xxx; 没有标题或非 UTF-8 时用内置名
std::wstring displayName(const std::string& prompt)
{
    const auto begin = prompt.find_first_not_of(" \t");
    if (begin == std::string::npos || prompt.compare(begin, 2, "# ") != 0)
        return L"灵伴";
    const auto lineEnd = prompt.find_first_of("\r\n", begin);
    std::string title =
        prompt.substr(begin + 2, lineEnd == std::string::npos ? std::string::npos : lineEnd - (begin + 2));
    const std::string suffix = "角色卡";
    if (title.size() >= suffix.size() &&
        title.compare(title.size() - suffix.size(), suffix.size(), suffix) == 0)
        title.erase(title.size() - suffix.size());
    const auto first = title.find_first_not_of(" \t");
    const auto last = title.find_last_not_of(" \t");
    if (first == std::string::npos)
        return L"灵伴";
    title = title.substr(first, last - first + 1);
    const int size = MultiByteToWideChar(CP_UTF8, 0, title.data(), (int)title.size(), nullptr, 0);
    if (size <= 0)
        return L"灵伴";
    std::wstring out((std::size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, title.data(), (int)title.size(), out.data(), size);
    return out;
}

std::string cardId(const std::filesystem::path& dir)
{
    std::error_code ec;
    auto absolute = std::filesystem::absolute(dir, ec);
    if (ec)
        absolute = dir;
    auto canonical = std::filesystem::weakly_canonical(absolute, ec);
    if (ec)
        canonical = absolute.lexically_normal();
    return "pet-" + hex16(fnv1a(utf8Path(canonical)));
}

bool readPrompt(const std::filesystem::path& file, std::string& prompt,
                std::string& error)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec))
    {
        error = "persona.md 不是普通文件";
        return false;
    }
    const auto size = std::filesystem::file_size(file, ec);
    if (ec)
    {
        error = "无法读取 persona.md";
        return false;
    }
    if (size > kMaxPromptBytes)
    {
        error = "persona.md 超过 256 KiB";
        return false;
    }
    std::ifstream input(file, std::ios::binary);
    if (!input)
    {
        error = "无法打开 persona.md";
        return false;
    }
    prompt.assign(std::istreambuf_iterator<char>(input), {});
    if (prompt.size() > kMaxPromptBytes)
    {
        error = "persona.md 超过 256 KiB";
        return false;
    }
    if (prompt.size() >= 3 && static_cast<unsigned char>(prompt[0]) == 0xEF &&
        static_cast<unsigned char>(prompt[1]) == 0xBB &&
        static_cast<unsigned char>(prompt[2]) == 0xBF)
        prompt.erase(0, 3);
    if (prompt.find('\0') != std::string::npos)
    {
        error = "persona.md 包含 NUL 字符";
        return false;
    }
    if (prompt.find_first_not_of(" \t\r\n") == std::string::npos)
    {
        error = "persona.md 内容为空";
        return false;
    }
    return true;
}

bool buildPayload(const std::string& id, const std::string& version,
                  const std::string& prompt, std::string& body,
                  std::string& error)
{
    try
    {
        const nlohmann::json payload = {
            {"id", id},
            {"version", version},
            {"system_prompt", prompt},
        };
        body = payload.dump();
    }
    catch (const nlohmann::json::exception&)
    {
        error = "persona.md 不是有效 UTF-8";
        return false;
    }
    if (body.size() > kMaxBodyBytes)
    {
        error = "角色卡 JSON 请求体超过 512 KiB";
        return false;
    }
    return true;
}

PersonaCard defaultPersonaCard()
{
    PersonaCard card;
    card.fromDefault = true;
    card.id          = kDefaultPersonaId;
    card.version     = kDefaultPersonaVersion;
    card.prompt      = kDefaultPersonaPrompt;
    card.name        = L"灵伴";

    std::string body;
    if (card.prompt.empty() || card.prompt.find('\0') != std::string::npos ||
        !buildPayload(card.id, card.version, card.prompt, body, card.error))
    {
        card.state = PersonaCard::State::kInvalid;
        if (card.error.empty())
            card.error = "内置 default.md 不可用";
        card.id.clear();
        card.version.clear();
        card.prompt.clear();
        return card;
    }
    card.state = PersonaCard::State::kReady;
    return card;
}
} // namespace

PersonaCard loadPersonaCard(const std::filesystem::path& characterDir)
{
    const auto file = characterDir / L"persona.md";
    std::error_code ec;
    if (!std::filesystem::exists(file, ec))
    {
        if (ec)
        {
            PersonaCard card;
            card.state = PersonaCard::State::kInvalid;
            card.error = "无法访问 persona.md";
            return card;
        }
        return defaultPersonaCard();
    }
    if (!std::filesystem::is_regular_file(file, ec))
    {
        PersonaCard card;
        card.state = PersonaCard::State::kInvalid;
        card.error = "persona.md 不是普通文件";
        return card;
    }

    PersonaCard card;
    if (!readPrompt(file, card.prompt, card.error))
    {
        card.state = PersonaCard::State::kInvalid;
        card.prompt.clear();
        return card;
    }
    card.id      = cardId(characterDir);
    card.version = hex16(fnv1a(card.prompt));

    std::string body;
    if (!buildPayload(card.id, card.version, card.prompt, body, card.error))
    {
        card.state = PersonaCard::State::kInvalid;
        card.id.clear();
        card.version.clear();
        card.prompt.clear();
        return card;
    }
    card.state = PersonaCard::State::kReady;
    card.name  = displayName(card.prompt);
    return card;
}

namespace
{
struct WinHttpHandle
{
    explicit WinHttpHandle(HINTERNET handle) : value(handle) {}
    ~WinHttpHandle()
    {
        if (value != nullptr)
            WinHttpCloseHandle(value);
    }
    WinHttpHandle(const WinHttpHandle&)            = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;

    HINTERNET value;
};

struct HttpResponse
{
    int status = 0;
    std::string body;
};

bool httpRequest(int port, const wchar_t* method, const wchar_t* path,
                 const std::string* body, HttpResponse& response)
{
    WinHttpHandle session(
        WinHttpOpen(L"LingbanPet/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (session.value == nullptr)
        return false;
    WinHttpSetTimeouts(session.value, kHttpTimeoutMs, kHttpTimeoutMs,
                       kHttpTimeoutMs, kHttpTimeoutMs);

    WinHttpHandle connection(WinHttpConnect(
        session.value, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0));
    if (connection.value == nullptr)
        return false;

    WinHttpHandle request(WinHttpOpenRequest(connection.value, method, path,
                                             nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (request.value == nullptr)
        return false;

    const wchar_t* headers    = body != nullptr
                                    ? L"Content-Type: application/json\r\n"
                                    : WINHTTP_NO_ADDITIONAL_HEADERS;
    const DWORD headersLength = body != nullptr ? static_cast<DWORD>(-1) : 0;
    LPVOID bodyData = body != nullptr ? const_cast<char*>(body->data())
                                      : WINHTTP_NO_REQUEST_DATA;
    const DWORD bodyLength =
        body != nullptr ? static_cast<DWORD>(body->size()) : 0;
    if (WinHttpSendRequest(request.value, headers, headersLength, bodyData,
                           bodyLength, bodyLength, 0) == FALSE)
        return false;
    if (WinHttpReceiveResponse(request.value, nullptr) == FALSE)
        return false;

    DWORD status = 0;
    DWORD size   = sizeof(status);
    if (WinHttpQueryHeaders(request.value,
                            WINHTTP_QUERY_STATUS_CODE |
                                WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE)
        return false;
    response.status = static_cast<int>(status);

    while (response.body.size() < kMaxResponseBytes)
    {
        DWORD available = 0;
        if (WinHttpQueryDataAvailable(request.value, &available) == FALSE ||
            available == 0)
            break;
        const DWORD want = std::min<DWORD>(
            available,
            static_cast<DWORD>(kMaxResponseBytes - response.body.size()));
        std::string chunk(want, '\0');
        DWORD read = 0;
        if (WinHttpReadData(request.value, chunk.data(), want, &read) ==
                FALSE ||
            read == 0)
            break;
        response.body.append(chunk.data(), read);
    }
    return true;
}

std::string serverDetail(const std::string& body)
{
    if (body.empty())
        return {};
    try
    {
        const auto json   = nlohmann::json::parse(body);
        const auto detail = json.find("detail");
        if (detail != json.end() && detail->is_string())
        {
            std::string text = detail->get<std::string>();
            if (text.size() > 200)
                text.resize(200);
            return text;
        }
    }
    catch (const nlohmann::json::exception&)
    {
    }
    return {};
}
} // namespace

PersonaApplyResult applyPersona(int port, const PersonaCard& card,
                                int& sessionsCleared, std::string& detail)
{
    sessionsCleared = 0;
    detail.clear();
    if (card.state != PersonaCard::State::kReady)
    {
        detail = card.error.empty() ? "角色卡不可用" : card.error;
        return PersonaApplyResult::kRejected;
    }

    HttpResponse current;
    if (!httpRequest(port, L"GET", L"/persona", nullptr, current))
    {
        detail = "无法连接人格接口";
        return PersonaApplyResult::kFailed;
    }

    if (current.status == 200)
    {
        try
        {
            const auto json = nlohmann::json::parse(current.body);
            if (json.at("persona_id").get<std::string>() == card.id &&
                json.at("persona_version").get<std::string>() == card.version)
                return PersonaApplyResult::kApplied;
        }
        catch (const nlohmann::json::exception&)
        {
            detail = "人格接口返回无法解析";
            return PersonaApplyResult::kNoControl;
        }
    }
    else if (current.status == 404 || current.status == 405)
    {
        detail = "服务没有 /persona";
        return PersonaApplyResult::kNoControl;
    }
    else if (current.status == 503)
    {
        detail = "服务未就绪或控制面未启用";
        return PersonaApplyResult::kNotReady;
    }
    else
    {
        detail = "GET /persona HTTP " + std::to_string(current.status);
        return PersonaApplyResult::kFailed;
    }

    std::string body;
    std::string error;
    if (!buildPayload(card.id, card.version, card.prompt, body, error))
    {
        detail = std::move(error);
        return PersonaApplyResult::kRejected;
    }

    HttpResponse switched;
    if (!httpRequest(port, L"POST", L"/persona", &body, switched))
    {
        detail = "无法提交人格切换";
        return PersonaApplyResult::kFailed;
    }
    if (switched.status == 200)
    {
        try
        {
            sessionsCleared = nlohmann::json::parse(switched.body)
                                  .value("sessions_cleared", 0);
        }
        catch (const nlohmann::json::exception&)
        {
        }
        return PersonaApplyResult::kApplied;
    }

    detail = "POST /persona HTTP " + std::to_string(switched.status);
    const auto responseDetail = serverDetail(switched.body);
    if (!responseDetail.empty())
        detail += "：" + responseDetail;
    switch (switched.status)
    {
    case 409:
        return PersonaApplyResult::kBusy;
    case 503:
        return PersonaApplyResult::kNotReady;
    case 400:
    case 413:
    case 422:
        return PersonaApplyResult::kRejected;
    default:
        return PersonaApplyResult::kFailed;
    }
}
