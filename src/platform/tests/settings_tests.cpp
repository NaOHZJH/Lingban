#include "include/settings.hpp"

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
        SettingsPaths paths{root, root / "settings.conf"};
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
    settings.baseUrl = "https://api.deepseek.com";
    check(settings.providerIndex() == 0);
    settings.baseUrl = "https://api.deepseek.com/v1";
    check(settings.providerIndex() == 0); // 旧地址仍识别为 DeepSeek
    settings.baseUrl = "https://api.deepseek.com/v1/";
    check(settings.providerIndex() == 0);
    settings.baseUrl = "https://example.invalid/v1";
    check(settings.providerIndex() == (int)providers().size() - 1);

    // 设置页只保留 DeepSeek 与自定义; DeepSeek 预设官方模型 ID
    check(providers().size() == 2);
    check(std::string(providers().front().baseUrl) == "https://api.deepseek.com");
    check(std::string(providers().front().models) == "deepseek-flash\ndeepseek-v4-pro");
    check(std::wstring(providers().back().name) == L"自定义");
    settings.baseUrl.clear();
    check(settings.providerIndex() == 0); // 新配置默认 DeepSeek
    settings.baseUrl = "https://api.openai.com/v1";
    check(settings.providerIndex() == (int)providers().size() - 1); // 旧配置落到自定义, 地址仍可编辑

    // 旧 DeepSeek 地址/模型迁移: 规范地址并映射已退役模型
    {
        Settings legacy;
        legacy.baseUrl = "https://api.deepseek.com/v1/";
        legacy.model = "deepseek-chat";
        check(migrateLegacyDeepSeek(legacy));
        check(legacy.baseUrl == "https://api.deepseek.com" && legacy.model == "deepseek-flash");

        legacy.model = "deepseek-reasoner";
        check(migrateLegacyDeepSeek(legacy) && legacy.model == "deepseek-v4-pro");
        check(migrateLegacyDeepSeek(legacy) == false); // 已是当前值

        Settings custom;
        custom.baseUrl = "https://example.invalid/v1";
        custom.model = "deepseek-chat";
        check(migrateLegacyDeepSeek(custom) == false && custom.model == "deepseek-chat");
    }

    // 可用密钥判定: 明文 / api_key_env 指向的环境变量 / 二者冲突
    {
        Settings key;
        check(!hasUsableApiKey(key));
        key.apiKey = "  sk-test  ";
        check(hasUsableApiKey(key));
        key.apiKey = " \t\r\n";
        check(!hasUsableApiKey(key)); // 服务端 trim 后为空
        key.apiKey.clear();

        const std::wstring envName = L"LINGBAN_TEST_API_KEY_" + std::to_wstring(GetCurrentProcessId());
        key.apiKeyEnv = toUtf8(envName);
        check(!hasUsableApiKey(key)); // 环境变量不存在
        SetEnvironmentVariableW(envName.c_str(), L"  secret  ");
        check(hasUsableApiKey(key));
        SetEnvironmentVariableW(envName.c_str(), L"   ");
        check(!hasUsableApiKey(key)); // 环境变量为空
        SetEnvironmentVariableW(envName.c_str(), L"secret");
        key.apiKey = "sk-test";
        check(!hasUsableApiKey(key)); // 服务要求二者互斥
        key.apiKey.clear();
        check(hasUsableApiKey(key));
        SetEnvironmentVariableW(envName.c_str(), nullptr);
        check(!hasUsableApiKey(key));
    }

    // 落盘往返: 引号/反斜杠/中文路径都要原样读回
    const path pet = root / L"pets" / L"小猫";
    create_directories(pet / L"appearance" / L"idle", ec);
    { std::ofstream frame(pet / L"appearance" / L"idle" / L"frame_00.png"); frame << "png"; }

    const SettingsPaths paths{root / L"state", root / L"state" / L"settings.conf"};
    settings.baseUrl = "https://api.deepseek.com";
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

    // exe 目录内的素材按相对路径落盘: 整个目录搬走也不用改配置, 读回来仍是绝对路径
    const path localPet = paths.root / L"assets" / L"Firefly";
    create_directories(localPet / L"appearance" / L"idle", ec);
    { std::ofstream frame(localPet / L"appearance" / L"idle" / L"frame_00.png"); frame << "png"; }
    auto local = back;
    local.pet = localPet;
    local.pets.clear();
    check(save(paths, local, error));
    check(load(paths).pet == localPet);
    {
        std::ifstream f(paths.settings);
        std::string text((std::istreambuf_iterator<char>(f)), {});
        check(text.find("Firefly") != std::string::npos);
        check(text.find("lingban-settings-tests-") == std::string::npos); // 目录内不再写绝对路径
    }

    // 目录扫描: appearance/<动作> 里有 png 才算素材, 已登记目录排在后面
    const path assets = root / L"assets";
    create_directories(assets / L"default" / L"appearance" / L"walk", ec);
    { std::ofstream frame(assets / L"default" / L"appearance" / L"walk" / L"frame_01.png"); frame << "png"; }
    create_directories(assets / L"empty" / L"appearance" / L"walk", ec); // 没有 png, 不算
    create_directories(assets / L"legacy" / L"walk", ec); // 旧扁平布局, 不再识别
    { std::ofstream frame(assets / L"legacy" / L"walk" / L"frame_01.png"); frame << "png"; }
    const auto list = petDirectories(assets, back);
    check(list.size() == 2);
    check(list.front() == (assets / L"default").lexically_normal());

    // 缺文件走默认
    const SettingsPaths missing{root / L"none", root / L"none" / L"settings.conf"};
    check(load(missing).logLevel == "INFO" && load(missing).apiKey.empty());


    // Preserve fields and understand legal TOML that the former line parser corrupted.
    { std::ofstream f(paths.settings); f << "[model]\nbase_url = 'https://example.invalid/v1'\n"
        "model = \"\\u4F60\\u597D\" # comment\napi_key = 'test'\ntimeout_seconds = 12.5\n"
        "context_window = 16384\nmax_output_tokens = 2048\n[logging]\nlevel = 'INFO'\n"; }
    auto original = load(paths);
    check(original.loadError.empty() && original.model == "\xE4\xBD\xA0\xE5\xA5\xBD");
    auto changed = original;
    changed.model = "updated";
    check(save(paths, changed, error));
    auto saved = load(paths);
    check(saved.snapshot.find("16384") != std::string::npos);
    check(saved.snapshot.find("2048") != std::string::npos);
    check(saved.snapshot.find("12.5") != std::string::npos);
    check(serviceSettingsChanged(original, saved));
    check(!serviceSettingsChanged(saved, saved));
    auto petOnly = saved; petOnly.pet = root / "other";
    check(!serviceSettingsChanged(saved, petOnly));
    check(!save(paths, original, error)); // stale editor must not overwrite current settings
    const auto beforeFailure = load(paths);
    HANDLE locked = CreateFileW(paths.settings.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(locked != INVALID_HANDLE_VALUE);
    auto failed = beforeFailure; failed.model = "must-not-commit";
    check(!save(paths, failed, error));
    CloseHandle(locked);
    auto recovered = load(paths);
    check(recovered.loadError.empty());
    check(recovered.snapshot == beforeFailure.snapshot);
    check(!exists(root / "state" / "settings.pending"));
    // Simulate termination between staging and replace.
    { std::ofstream f(paths.root / "settings.rollback", std::ios::binary); f << recovered.snapshot; }
    { std::ofstream f(paths.root / "settings.pending"); f << "{}"; }
    { std::ofstream f(paths.settings); f << "partial = true\n"; }
    HANDLE journal = CreateFileW((paths.root / "settings.pending").c_str(), GENERIC_READ,
                                 FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(journal != INVALID_HANDLE_VALUE);
    check(!load(paths).loadError.empty());
    check(exists(paths.root / "settings.rollback"));
    CloseHandle(journal);
    auto afterCrash = load(paths);
    check(afterCrash.loadError.empty() && afterCrash.snapshot == recovered.snapshot);
    check(!exists(paths.root / "settings.rollback"));
    { std::ofstream f(paths.settings); f << "[model\n"; }
    auto invalid = load(paths);
    check(!invalid.loadError.empty());
    check(!save(paths, invalid, error));
    { std::ifstream f(paths.settings); std::string text((std::istreambuf_iterator<char>(f)), {});
      check(text == "[model\n"); }

    remove_all(root, ec);
    std::cerr << failures << " settings failures\n";
    return failures ? 1 : 0;
}
