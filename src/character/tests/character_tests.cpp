// 共享角色卡解析测试：不依赖 GL / WinHTTP / platform 窗口。
#include "../card.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{
int failures = 0;

void check(bool ok, const char *name)
{
    if (ok == false)
    {
        ++failures;
        std::cerr << "FAIL " << name << "\n";
    }
}

void writeFile(const fs::path &path, const std::string &text)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

fs::path makeCard(const fs::path &root, const std::string &id = "demo",
                  const json &overrides = json::object())
{
    const fs::path directory = root / id;
    const fs::path appearance = directory / "appearance";
    writeFile(appearance / "idle" / "frame_00.png", "png");
    writeFile(directory / "persona.md", "你是测试角色。");

    json data = {
        {"schema_version", 1},
        {"id", id},
        {"version", "1"},
        {"name", "测试角色"},
        {"prompt_file", "persona.md"},
        {"appearance", "appearance"},
        {"emotion_actions", {{"happy", "happy"}}},
    };
    data.update(overrides);
    // 测试里用 null 表示“删掉这个字段”，便于构造缺字段的卡。
    for (auto it = data.begin(); it != data.end();)
    {
        if (it.value().is_null())
            it = data.erase(it);
        else
            ++it;
    }
    const fs::path path = directory / "card.json";
    writeFile(path, data.dump(2));
    return path;
}

bool loads(const fs::path &path)
{
    CharacterCard card;
    std::string error;
    return loadCharacterCard(path, card, error);
}

void testValidCard(const fs::path &root)
{
    const fs::path path = makeCard(root);
    CharacterCard card;
    std::string error;
    check(loadCharacterCard(path, card, error), "valid card loads");
    check(card.id == "demo", "id");
    check(card.version == "1", "version");
    check(card.nameUtf8 == "测试角色", "name");
    check(card.systemPromptUtf8 == "你是测试角色。", "prompt");
    check(card.appearance == fs::weakly_canonical(root / "demo" / "appearance"), "appearance");
    check(card.emotionActions.at("happy") == "happy", "custom emotion");
    check(card.emotionActions.at("neutral") == "idle", "default emotion");
    check(emotionActionFor(card, "happy") == "happy", "emotionActionFor custom");
    check(emotionActionFor(card, "angry") == "idle", "emotionActionFor fallback");
    check(isPetAppearanceDirectory(card.appearance), "appearance directory");
}

void testJsonRules(const fs::path &root)
{
    for (const json &value : {json(true), json(1.0), json("1"), json(2)})
    {
        const fs::path path = makeCard(root, "schema", {{"schema_version", value}});
        check(loads(path) == false, "schema_version type/value rejected");
    }

    for (const json &id : {json("bad id"), json("CON"), json(""), json(std::string(65, 'a'))})
    {
        const fs::path path = makeCard(root, "badid", {{"id", id}});
        check(loads(path) == false, "invalid id rejected");
    }

    check(loads(makeCard(root, "extra", {{"emtion_actions", json::object()}})) == false,
          "unknown field rejected");
    check(loads(makeCard(root, "both", {{"system_prompt", "x"}})) == false,
          "both prompt fields rejected");

    json none = {
        {"schema_version", 1},
        {"id", "none"},
        {"version", "1"},
        {"name", "n"},
        {"appearance", "appearance"},
    };
    const fs::path nonePath = root / "none" / "card.json";
    writeFile(nonePath, none.dump());
    writeFile(root / "none" / "appearance" / "idle" / "frame.png", "png");
    check(loads(nonePath) == false, "neither prompt field rejected");

    const fs::path nul =
        makeCard(root, "nul", {{"prompt_file", nullptr}, {"system_prompt", std::string("a\0b", 3)}});
    check(loads(nul) == false, "NUL prompt rejected");

    const fs::path bom = makeCard(root, "bom");
    {
        std::ifstream in(bom, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), {});
        writeFile(bom, "\xEF\xBB\xBF" + text);
    }
    check(loads(bom), "BOM accepted");

    const fs::path duplicate = root / "duplicate" / "card.json";
    writeFile(duplicate,
              R"({"schema_version":1,"id":"a","id":"b","version":"1","name":"n","system_prompt":"x","appearance":"a"})");
    check(loads(duplicate) == false, "duplicate keys rejected");
}

void testPaths(const fs::path &root)
{
    const fs::path card = makeCard(root, "paths");
    const auto with = [&](const json &overrides) {
        return makeCard(root, "paths-" + std::to_string(std::hash<std::string>{}(overrides.dump())),
                        overrides);
    };
    check(loads(with({{"prompt_file", "../outside.md"}})) == false, "prompt_file escape");
    check(loads(with({{"appearance", "../"}})) == false, "appearance escape");
    check(loads(with({{"appearance", toUtf8((root / "absolute").wstring())}})) == false,
          "appearance absolute");
    check(loads(with({{"appearance", "missing"}})) == false, "appearance missing");
    check(loads(with({{"emotion_actions", {{"happy", "../x"}}}})) == false,
          "emotion action escape");
    check(loads(with({{"emotion_actions", {{"angry", "angry"}}}})) == false,
          "unknown emotion");
    check(loads(card), "base card still valid");
}

void testNoPng(const fs::path &root)
{
    const fs::path directory = root / "nopng";
    writeFile(directory / "persona.md", "prompt");
    fs::create_directories(directory / "appearance" / "idle");
    writeFile(directory / "card.json",
              json{{"schema_version", 1},
                   {"id", "nopng"},
                   {"version", "1"},
                   {"name", "n"},
                   {"system_prompt", "x"},
                   {"appearance", "appearance"}}
                  .dump());
    check(loads(directory / "card.json") == false, "appearance without PNG rejected");
}

void testScan(const fs::path &root)
{
    const fs::path scanRoot = root / "scan-root";
    makeCard(scanRoot, "one");
    makeCard(scanRoot, "two");
    const fs::path bad = scanRoot / "bad" / "card.json";
    writeFile(bad, "{not json");
    const auto cards = scanCharacterCards(scanRoot);
    check(cards.size() == 2, "scan returns valid cards only");
}

void testSignatures(const fs::path &root)
{
    const fs::path path = makeCard(root, "signature");
    const std::string persona = characterPersonaSignature(path);
    const std::string bundle = characterBundleSignature(path);
    check(persona == characterPersonaSignature(path), "persona signature stable");
    check(bundle == characterBundleSignature(path), "bundle signature stable");

    writeFile(root / "signature" / "persona.md", "改过的提示词。");
    check(persona != characterPersonaSignature(path), "persona signature changes with prompt");
    check(bundle != characterBundleSignature(path), "bundle signature changes with prompt");

    const std::string afterPrompt = characterPersonaSignature(path);
    writeFile(root / "signature" / "appearance" / "idle" / "frame_01.png", "png");
    check(afterPrompt == characterPersonaSignature(path), "persona signature ignores assets");
    check(characterBundleSignature(path) != bundle, "bundle signature changes with assets");
}

void testUtf8(const fs::path &root)
{
    const std::string text = "灵伴 · 测试";
    check(toUtf8(toWide(text)) == text, "UTF-8 round trip");
    const fs::path path = makeCard(root, "utf8", {{"name", text}});
    CharacterCard card;
    std::string error;
    check(loadCharacterCard(path, card, error), "UTF-8 name loads");
    check(card.nameUtf8 == text, "UTF-8 name preserved");
}
} // namespace

int main()
{
    const fs::path root = fs::temp_directory_path() /
                          (L"lingban-character-tests-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    testValidCard(root);
    testJsonRules(root);
    testPaths(root);
    testNoPng(root);
    testScan(root);
    testSignatures(root);
    testUtf8(root);

    fs::remove_all(root, ec);
    std::cerr << failures << " character failures\n";
    return failures == 0 ? 0 : 1;
}
