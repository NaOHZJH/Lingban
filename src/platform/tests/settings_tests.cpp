#include "../settings.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#define NOMINMAX
#include <windows.h>
#include <chrono>

int main(int argc, char** argv)
{
    if (argc == 2) {
        const std::filesystem::path root = argv[1];
        SettingsPaths paths{root, root / "config.toml", root / "platform.json"};
        auto settings = load(paths);
        settings.model = "changed";
        std::wstring error;
        return save(paths, settings, error) ? 0 : 1;
    }
    using namespace std::filesystem;
    int failures = 0;
    const auto check = [&failures](bool ok) { if (!ok) ++failures; };

    const path root = temp_directory_path() / (L"lingban-settings-tests-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    remove_all(root, ec);
    create_directories(root, ec);

    // 提供商映射: 已知地址落到对应下拉项, 未知地址落到"自定义"
    Settings settings;
    settings.baseUrl = "https://api.deepseek.com/v1";
    check(settings.providerIndex() == 0);
    settings.baseUrl = "https://example.invalid/v1";
    check(settings.providerIndex() == (int)providers().size() - 1);

    // 落盘往返: 引号/反斜杠/中文路径都要原样读回
    const path pet = root / L"pets" / L"小猫";
    create_directories(pet / L"idle", ec);
    { std::ofstream frame(pet / L"idle" / L"frame_00.png"); frame << "png"; }

    const SettingsPaths paths{root / L"state", root / L"state" / L"config.toml",
                              root / L"state" / L"platform.json"};
    settings.baseUrl = "https://api.deepseek.com/v1";
    settings.model = "m\"x\\y";
    settings.apiKey = "sk-test";
    settings.logLevel = "DEBUG";
    settings.pet = pet;
    settings.pets = {pet};
    std::wstring error;
    check(save(paths, settings, error));

    const Settings back = load(paths);
    check(back.baseUrl == settings.baseUrl);
    check(back.model == settings.model);
    check(back.apiKey == settings.apiKey);
    check(back.logLevel == "DEBUG");
    check(back.pet == pet);
    check(back.pets.size() == 1 && back.pets[0] == pet);

    // 目录扫描: 含 png 动作子目录才算素材, 已登记目录排在后面
    const path assets = root / L"assets";
    create_directories(assets / L"default" / L"walk", ec);
    { std::ofstream frame(assets / L"default" / L"walk" / L"frame_01.png"); frame << "png"; }
    create_directories(assets / L"empty" / L"walk", ec); // 没有 png, 不算
    const auto list = petDirectories(assets, back);
    check(list.size() == 2);
    check(list.front() == (assets / L"default").lexically_normal());

    // 坏 json 只丢桌宠选择, 不影响 API 配置; 缺文件走默认
    { std::ofstream bad(paths.state); bad << "{not json"; }
    check(load(paths).pets.empty());
    check(load(paths).baseUrl == settings.baseUrl);
    const SettingsPaths missing{root / L"none", root / L"none" / L"config.toml", root / L"none" / L"platform.json"};
    check(load(missing).logLevel == "INFO" && load(missing).apiKey.empty());


    // Preserve fields and understand legal TOML that the former line parser corrupted.
    { std::ofstream f(paths.config); f << "[model]\nbase_url = 'https://example.invalid/v1'\n"
        "model = \"\\u4F60\\u597D\" # comment\napi_key = 'test'\ntimeout_seconds = 12.5\n"
        "context_window = 16384\nmax_output_tokens = 2048\n[logging]\nlevel = 'INFO'\n"; }
    auto original = load(paths);
    check(original.loadError.empty() && original.model == "\xE4\xBD\xA0\xE5\xA5\xBD");
    auto changed = original;
    changed.model = "updated";
    check(save(paths, changed, error));
    auto saved = load(paths);
    check(saved.configSnapshot.find("16384") != std::string::npos);
    check(saved.configSnapshot.find("2048") != std::string::npos);
    check(saved.configSnapshot.find("12.5") != std::string::npos);
    check(serviceSettingsChanged(original, saved));
    check(!serviceSettingsChanged(saved, saved));
    auto petOnly = saved; petOnly.pet = root / "other";
    check(!serviceSettingsChanged(saved, petOnly));
    check(!save(paths, original, error)); // stale editor must not overwrite current settings
    const auto beforeFailure = load(paths);
    HANDLE locked = CreateFileW(paths.state.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(locked != INVALID_HANDLE_VALUE);
    auto failed = beforeFailure; failed.model = "must-not-commit";
    check(!save(paths, failed, error));
    CloseHandle(locked);
    auto recovered = load(paths);
    check(recovered.loadError.empty());
    check(recovered.configSnapshot == beforeFailure.configSnapshot);
    check(recovered.stateSnapshot == beforeFailure.stateSnapshot);
    check(!exists(root / "state" / "settings.pending"));
    // Simulate termination between replacements.
    { std::ofstream f(paths.root / "config.rollback", std::ios::binary); f << recovered.configSnapshot; }
    { std::ofstream f(paths.root / "state.rollback", std::ios::binary); f << recovered.stateSnapshot; }
    { std::ofstream f(paths.root / "settings.pending"); f << R"({"config":true,"state":true})"; }
    { std::ofstream f(paths.config); f << "partial = true\n"; }
    auto afterCrash = load(paths);
    check(afterCrash.loadError.empty() && afterCrash.configSnapshot == recovered.configSnapshot);
    check(!exists(paths.root / "config.rollback"));
    { std::ofstream f(paths.config); f << "[model\n"; }
    auto invalid = load(paths);
    check(!invalid.loadError.empty());
    check(!save(paths, invalid, error));
    { std::ifstream f(paths.config); std::string text((std::istreambuf_iterator<char>(f)), {});
      check(text == "[model\n"); }

    // [character] 读写、model-only 保存保留、清除、损坏段不被静默覆盖。
    const path charRoot = paths.root / L"characters" / L"demo";
    create_directories(charRoot / L"appearance" / L"idle", ec);
    { std::ofstream f(charRoot / L"appearance" / L"idle" / L"frame_00.png"); f << "png"; }
    { std::ofstream f(charRoot / L"persona.md"); f << "prompt"; }
    { std::ofstream f(charRoot / L"card.json"); f << R"({
        "schema_version": 1, "id": "demo", "version": "1", "name": "测试",
        "prompt_file": "persona.md", "appearance": "appearance"
    })"; }
    { std::ofstream f(paths.config); f << "[model]\nbase_url = 'https://example.invalid/v1'\n"
        "model = 'm'\napi_key = 'k'\n[character]\ncard = 'characters/demo/card.json'\n"; }
    auto withCard = load(paths);
    check(withCard.loadError.empty() && withCard.characterError.empty());
    check(withCard.characterCard == weakly_canonical(charRoot / L"card.json"));
    check(withCard.characterCardRaw == "characters/demo/card.json");
    check(withCard.personaSignature != "invalid" && withCard.personaSignature.empty() == false);
    check(withCard.bundleSignature.empty() == false);

    auto modelOnly = withCard;
    modelOnly.model = "m2";
    check(save(paths, modelOnly, error));
    auto preserved = load(paths);
    check(preserved.characterCardRaw == "characters/demo/card.json");
    check(preserved.personaSignature == withCard.personaSignature);

    auto beforePrompt = load(paths);
    { std::ofstream f(charRoot / L"persona.md"); f << "changed prompt"; }
    auto afterPrompt = load(paths);
    check(serviceSettingsChanged(beforePrompt, afterPrompt));
    check(afterPrompt.bundleSignature != beforePrompt.bundleSignature);

    auto builtin = load(paths);
    builtin.characterDirty = true;
    builtin.characterCardRaw.clear();
    check(save(paths, builtin, error));
    auto cleared = load(paths);
    check(cleared.characterCard.empty());
    check(cleared.configSnapshot.find("[character]") == std::string::npos);

    { std::ofstream f(paths.config); f << "[model]\nbase_url = 'https://example.invalid/v1'\n"
        "model = 'm'\napi_key = 'k'\n[character]\nextra = 1\n"; }
    auto brokenSection = load(paths);
    check(brokenSection.loadError.empty());
    check(brokenSection.characterError.empty() == false);
    auto repaired = brokenSection;
    repaired.model = "m3";
    repaired.characterDirty = false;
    check(save(paths, repaired, error));
    { std::ifstream f(paths.config); std::string text((std::istreambuf_iterator<char>(f)), {});
      check(text.find("extra = 1") != std::string::npos); }

    remove_all(root, ec);
    std::cerr << failures << " settings failures\n";
    return failures ? 1 : 0;
}
