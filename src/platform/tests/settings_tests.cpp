#include "../settings.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

int main()
{
    using namespace std::filesystem;
    int failures = 0;
    const auto check = [&failures](bool ok) { if (!ok) ++failures; };

    const path root = temp_directory_path() / L"lingban-settings-tests";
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

    remove_all(root, ec);
    std::cerr << failures << " settings failures\n";
    return failures ? 1 : 0;
}
