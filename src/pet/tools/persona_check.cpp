#include "include/persona_card.hpp"

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <string>

// 开发自检: 对已启动的 ai-service 预置角色卡并打印结果; 仅 Debug 构建,
// 不随应用分发。 用法: persona_check <port> <character-dir>
int wmain(int argc, wchar_t** argv)
{
    if (argc < 3)
    {
        std::printf("usage: persona_check <port> <character-dir>\n");
        return 2;
    }
    const long port                       = std::wcstol(argv[1], nullptr, 10);
    const std::filesystem::path directory = argv[2];
    const auto card                       = loadPersonaCard(directory);
    std::printf("state=%s fromDefault=%d id=%s version=%s error=%s\n",
                card.state == PersonaCard::State::kReady ? "ready" : "invalid",
                card.fromDefault ? 1 : 0, card.id.c_str(), card.version.c_str(),
                card.error.c_str());
    if (card.state != PersonaCard::State::kReady || port <= 0 || port > 65535)
        return 1;

    int cleared = 0;
    std::string detail;
    const auto result =
        applyPersona(static_cast<int>(port), card, cleared, detail);
    std::printf("result=%d sessions_cleared=%d detail=%s\n",
                static_cast<int>(result), cleared, detail.c_str());
    return result == PersonaApplyResult::kApplied ? 0 : 1;
}
