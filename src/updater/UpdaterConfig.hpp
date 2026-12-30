#pragma once

#include "Json.hpp"
#include "Text.hpp"
#include "../version.hpp"

#define UPDATER_STR2(x) #x
#define UPDATER_STR(x) UPDATER_STR2(x)

namespace updcfg {
namespace core = ::gh;
inline constexpr const char* kOwner = "danzig666";
inline constexpr const char* kRepo = "far-network2";
// Release asset, plus "<name>.sha256". Saved under the name of the running DLL.
#ifdef _WIN64
inline constexpr const char* kDllName = "Network.x64.dll";
#else
inline constexpr const char* kDllName = "Network.x86.dll";
#endif
// Matches the release tags, v3.0.<build>
inline constexpr const char* kVersion = "3.0." UPDATER_STR(PLUGIN_BUILD);
inline constexpr const wchar_t* kProduct = L"far-network2";
}  // namespace updcfg
