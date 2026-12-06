#pragma once

#include <filesystem>
#include <string>

// 角色卡：<角色目录>/persona.md 作为 system prompt 预置给 ai-service。
// persona.md 缺失时回退到构建期生成的 default.md（fromDefault=true）。
struct PersonaCard
{
    enum class State
    {
        kReady,
        kInvalid,
    };

    State state      = State::kInvalid;
    bool fromDefault = false;
    std::string id;
    std::string version;
    std::string prompt;
    std::string error; // 面向用户的原因，绝不包含人格正文
    std::wstring name; // 历史对话里显示的桌宠名，来自首个 "# xxx 角色卡" 标题，缺省“灵伴”
};

enum class PersonaApplyResult
{
    kApplied,   // 已一致或切换成功
    kNoControl, // 服务没有 /persona（旧版本或不是本服务）
    kNotReady,  // 503，可重试
    kBusy,      // 409，可重试
    kRejected,  // 400/413/422，角色卡不可用，不应重试
    kFailed,    // 网络或其他错误，可重试
};

// 读取并校验角色卡；persona.md 缺失时返回 default.md 卡片，不抛异常。
PersonaCard loadPersonaCard(const std::filesystem::path& characterDir);

// 在已确认是 AI 服务的端口上预置角色卡；不抛异常，不记录正文。
PersonaApplyResult applyPersona(int port, const PersonaCard& card,
                                int& sessionsCleared, std::string& detail);
