#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <filesystem>
#include <stdexcept>
inline std::filesystem::path userDataRoot()
{
    PWSTR local = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local);
    std::filesystem::path root;
    if (SUCCEEDED(result) && local) root = std::filesystem::path(local) / L"DesktopPet";
    CoTaskMemFree(local);
    if (root.empty()) throw std::runtime_error("Cannot resolve user data directory");
    return root;
}
