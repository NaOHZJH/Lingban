#include "include/persona_card.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace
{
void write(const std::filesystem::path& path, const std::string& text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
}

std::string read(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

bool validId(const std::string& value)
{
    if (value.empty() || value.size() > 64)
        return false;
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        const auto c     = static_cast<unsigned char>(value[i]);
        const bool alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9');
        if (i == 0 && !alpha)
            return false;
        if (!alpha && c != '.' && c != '_' && c != '-')
            return false;
    }
    return true;
}
} // namespace

int main()
{
    using namespace std::filesystem;
    int failures     = 0;
    const auto check = [&failures](bool ok, const char* label)
    {
        if (!ok)
        {
            ++failures;
            std::cerr << "FAIL " << label << "\n";
        }
    };

    const auto root =
        temp_directory_path() /
        ("lingban-persona-test-" +
         std::to_string(
             std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    remove_all(root, ec);
    create_directories(root, ec);

    // 缺失 persona.md: 回退构建期 default.md
    const auto missing = root / L"missing";
    create_directories(missing, ec);
    const auto fallback = loadPersonaCard(missing);
    check(fallback.state == PersonaCard::State::kReady, "fallback ready");
    check(fallback.fromDefault, "fallback fromDefault");
    check(fallback.id == "lingban" && fallback.version == "1",
          "fallback id/version");
    check(fallback.prompt.find("桌面桌宠") != std::string::npos,
          "fallback default.md text");
    check(validId(fallback.id) && validId(fallback.version),
          "fallback id charset");

    // 正常角色卡 + BOM
    const auto cardDir       = root / L"card";
    const std::string prompt = "\xEF\xBB\xBF"
                               "# 测试角色\n你是测试角色。\n[emotion:happy]\n";
    write(cardDir / L"persona.md", prompt);
    const auto card = loadPersonaCard(cardDir);
    check(card.state == PersonaCard::State::kReady && !card.fromDefault,
          "card ready");
    check(card.prompt == "# 测试角色\n你是测试角色。\n[emotion:happy]\n",
          "BOM stripped");
    check(card.id.rfind("pet-", 0) == 0 && validId(card.id), "card id");
    check(card.version.size() == 16 && validId(card.version), "card version");

    // 同内容同目录稳定，内容变化 version 变化，目录变化 id 变化
    const auto again = loadPersonaCard(cardDir);
    check(again.id == card.id && again.version == card.version,
          "stable id/version");
    write(cardDir / L"persona.md", "# 测试角色\n新内容\n");
    const auto changed = loadPersonaCard(cardDir);
    check(changed.id == card.id && changed.version != card.version,
          "content changes version");
    const auto otherDir = root / L"other";
    write(otherDir / L"persona.md", "# 测试角色\n新内容\n");
    const auto other = loadPersonaCard(otherDir);
    check(other.id != changed.id && other.version == changed.version,
          "dir changes id");

    // 非法卡
    const auto emptyDir = root / L"empty";
    write(emptyDir / L"persona.md", "  \r\n\t");
    check(loadPersonaCard(emptyDir).state == PersonaCard::State::kInvalid,
          "empty invalid");

    const auto nulDir = root / L"nul-card";
    write(nulDir / L"persona.md", std::string("a\0b", 3));
    check(loadPersonaCard(nulDir).state == PersonaCard::State::kInvalid,
          "NUL invalid");

    const auto utfDir = root / L"bad-utf8";
    write(utfDir / L"persona.md", std::string("\xFF\xFE", 2));
    check(loadPersonaCard(utfDir).state == PersonaCard::State::kInvalid,
          "invalid UTF-8");

    const auto bigDir = root / L"big";
    write(bigDir / L"persona.md", std::string(256 * 1024 + 1, 'a'));
    check(loadPersonaCard(bigDir).state == PersonaCard::State::kInvalid,
          "over 256 KiB");

    const auto escapedDir = root / L"escaped";
    write(escapedDir / L"persona.md", std::string(256 * 1024, '"'));
    check(loadPersonaCard(escapedDir).state == PersonaCard::State::kInvalid,
          "JSON body over 512 KiB");

    // 生成的头与源 default.md 一致
#ifdef DESKTOP_PET_SOURCE_DIR
    const auto sourceDefault = path(DESKTOP_PET_SOURCE_DIR) / L"src" /
                               L"ai_service" / L"resources" / L"persona" /
                               L"default.md";
    const auto expected      = read(sourceDefault);
    const auto withoutCr     = [](std::string text)
    {
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
        return text;
    };
    check(!expected.empty() &&
              withoutCr(fallback.prompt) == withoutCr(expected),
          "generated default matches default.md");
#endif

    remove_all(root, ec);
    if (failures != 0)
    {
        std::cerr << failures << " persona card checks failed\n";
        return 1;
    }
    std::cout << "persona card checks passed\n";
    return 0;
}
