#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

// 一张通过校验的角色卡。Python 服务、platform、pet 共用同一份 JSON 契约，
// 字段与规则见 docs/character-card.md。
struct CharacterCard
{
    int schemaVersion = 0;
    std::string id;
    std::string version;
    std::string nameUtf8;        // 界面显示用，UTF-8
    std::string systemPromptUtf8; // AI 服务使用；platform/pet 只做校验
    std::filesystem::path cardPath;
    std::filesystem::path appearance; // 绝对路径，位于卡目录内
    std::map<std::string, std::string> emotionActions; // emotion -> 动作目录名
};

// 读取并校验 card.json；失败返回 false，error 为面向用户的中文 UTF-8 消息。
bool loadCharacterCard(const std::filesystem::path &cardPath, CharacterCard &card,
                       std::string &error);

// 动作子目录中至少有一个 PNG：与 Anime 的素材读取规则一致。
bool isPetAppearanceDirectory(const std::filesystem::path &directory);

// root 下每个子目录若有合法 card.json，返回其 card.json 路径（已排序）。
std::vector<std::filesystem::path> scanCharacterCards(const std::filesystem::path &root);

// 情绪到动作名；未知情绪或缺省映射回退 "idle"。
std::string emotionActionFor(const CharacterCard &card, const std::string &emotion);

// 卡内容与形象目录的稳定签名，用于判断是否需要重启服务/pet。
std::string characterPersonaSignature(const std::filesystem::path &cardPath);
std::string characterBundleSignature(const std::filesystem::path &cardPath);

std::string toUtf8(const std::wstring &text);
std::wstring toWide(const std::string &text);
