// The updater of PaneFilter (github.com/danzig666/PaneFilter), adapted: network access can be
// cancelled, there are no extra files, and a folder that needs administrator rights is updated too.

#include "Updater.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

#include "../NetScan.hpp"
#include "../Network.hpp"
#include "../guid.hpp"
#include "UpdaterConfig.hpp"

namespace fui {

intptr_t Message(FARMESSAGEFLAGS flags, const std::vector<std::wstring>& lines,
                 const std::vector<std::wstring>& buttons, const GUID& id) {
  std::vector<const wchar_t*> items;
  items.reserve(lines.size() + buttons.size());
  for (const auto& line : lines) items.push_back(line.c_str());
  for (const auto& button : buttons) items.push_back(button.c_str());
  return PsInfo.Message(&MainGuid, &id, flags, nullptr, items.data(), items.size(),
                        static_cast<intptr_t>(buttons.size()));
}

namespace {
std::vector<std::wstring> SplitLines(const std::wstring& title, const std::wstring& text) {
  std::vector<std::wstring> lines{title};
  size_t start = 0;
  for (;;) {
    size_t nl = text.find(L'\n', start);
    lines.push_back(text.substr(start, nl == std::wstring::npos ? std::wstring::npos : nl - start));
    if (nl == std::wstring::npos) break;
    start = nl + 1;
  }
  return lines;
}
}  // namespace

void ShowError(const std::wstring& title, const std::wstring& text) {
  Message(FMSG_WARNING, SplitLines(title, text), {L"OK"}, UpdateMessageGuid);
}

void ShowInfo(const std::wstring& title, const std::wstring& text) {
  Message(FMSG_LEFTALIGN, SplitLines(title, text), {L"OK"}, UpdateMessageGuid);
}

}  // namespace fui

namespace updater {

namespace {

namespace core = updcfg::core;

std::wstring W(const std::string& s) {
  return core::Utf8ToWide(s);
}

std::wstring Lower(std::wstring s) {
  for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
  return s;
}

class Internet {
public:
  explicit Internet(HINTERNET h = nullptr) : h_(h) {}
  ~Internet() {
    if (h_) WinHttpCloseHandle(h_);
  }
  Internet(const Internet&) = delete;
  Internet& operator=(const Internet&) = delete;
  HINTERNET get() const { return h_; }
  explicit operator bool() const { return h_ != nullptr; }

private:
  HINTERNET h_;
};

// HTTPS GET. Follows redirects (no credentials are ever sent, so that is
// safe). Returns the HTTP status, or 0 with `error` set on network failure.
int HttpsGet(const std::wstring& url, const wchar_t* accept, std::string& body, std::wstring& error) {
  body.clear();
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof(parts);
  wchar_t host[256] = {}, path[4096] = {}, extra[4096] = {};
  parts.lpszHostName = host;
  parts.dwHostNameLength = 256;
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = 4096;
  parts.lpszExtraInfo = extra;
  parts.dwExtraInfoLength = 4096;
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
    error = L"bad URL";
    return 0;
  }
  std::wstring agent = L"far-plugin-updater/" + W(updcfg::kVersion);
  HINTERNET raw = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
  if (!raw) {
    // Before Windows 8.1: the WinHTTP proxy configuration.
    raw = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  }
  Internet session(raw);
  if (!session) {
    error = L"WinHTTP is not available";
    return 0;
  }
  Internet connect(WinHttpConnect(session.get(), host, parts.nPort, 0));
  if (!connect) {
    error = L"cannot connect to " + std::wstring(host);
    return 0;
  }
  std::wstring target = std::wstring(path) + extra;
  Internet request(WinHttpOpenRequest(connect.get(), L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
  if (!request) {
    error = L"cannot open the request";
    return 0;
  }
  WinHttpSetTimeouts(request.get(), 10000, 10000, 30000, 30000);
  std::wstring headers = std::wstring(L"Accept: ") + accept + L"\r\n";
  if (!WinHttpSendRequest(request.get(), headers.c_str(), static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.get(), nullptr)) {
    DWORD code = GetLastError();
    error = code == ERROR_WINHTTP_NAME_NOT_RESOLVED ? L"no internet connection (cannot resolve the host)"
            : code == ERROR_WINHTTP_TIMEOUT          ? L"the connection timed out"
                                                     : L"network error " + std::to_wstring(code);
    return 0;
  }
  DWORD status = 0, size = sizeof(status);
  WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                      &status, &size, WINHTTP_NO_HEADER_INDEX);
  std::vector<char> buffer(64 * 1024);
  for (;;) {
    DWORD read = 0;
    if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
      error = L"the download was interrupted";
      return 0;
    }
    if (!read) break;
    body.append(buffer.data(), read);
    if (body.size() > 64u * 1024 * 1024) {
      error = L"the download is unexpectedly large";
      return 0;
    }
  }
  return static_cast<int>(status);
}

std::vector<int> ParseVersion(std::string s) {
  if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
  std::vector<int> parts;
  int value = 0;
  bool any = false;
  for (char c : s) {
    if (c >= '0' && c <= '9') {
      value = value * 10 + (c - '0');
      any = true;
    } else if (c == '.') {
      parts.push_back(value);
      value = 0;
      any = false;
    } else {
      break;  // "-beta" and the like: ignore the suffix
    }
  }
  if (any || !parts.empty()) parts.push_back(value);
  while (parts.size() < 3) parts.push_back(0);
  return parts;
}

bool IsNewer(const std::string& candidate, const std::string& current) {
  return ParseVersion(candidate) > ParseVersion(current);
}

std::wstring OwnDllPath() {
  HMODULE module = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&CheckForUpdates), &module);
  std::wstring path(MAX_PATH, L'\0');
  for (;;) {
    DWORD len = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (len < path.size()) {
      path.resize(len);
      return path;
    }
    path.resize(path.size() * 2);
  }
}

std::wstring DirOf(const std::wstring& path) {
  size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

std::wstring LeafOf(const std::wstring& path) {
  size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool CanWriteTo(const std::wstring& dir) {
  std::wstring probe = dir + L"\\.update-write-test-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
  HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  CloseHandle(h);
  return true;
}

std::string Sha256Hex(const std::string& data) {
  // BCryptCreateHash/HashData/FinishHash instead of BCryptHash, which needs Windows 10.
  BCRYPT_ALG_HANDLE alg = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
  unsigned char digest[32] = {};
  BCRYPT_HASH_HANDLE hash = nullptr;
  NTSTATUS st = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);
  if (st == 0) {
    st = BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                        static_cast<ULONG>(data.size()), 0);
    if (st == 0) st = BCryptFinishHash(hash, digest, sizeof(digest), 0);
    BCryptDestroyHash(hash);
  }
  BCryptCloseAlgorithmProvider(alg, 0);
  if (st != 0) return {};
  static const char kHex[] = "0123456789abcdef";
  std::string hex;
  for (unsigned char b : digest) {
    hex.push_back(kHex[b >> 4]);
    hex.push_back(kHex[b & 15]);
  }
  return hex;
}

// "C:\x\y" -> "\Device\HarddiskVolume3\x\y", the form GetMappedFileName uses.
std::wstring ToDevicePath(const std::wstring& path) {
  if (path.size() >= 2 && path[1] == L':') {
    wchar_t drive[3] = {path[0], L':', 0};
    wchar_t device[MAX_PATH] = {};
    if (QueryDosDeviceW(drive, device, MAX_PATH)) return std::wstring(device) + path.substr(2);
  }
  if (path.rfind(L"\\\\", 0) == 0) return L"\\Device\\Mup" + path.substr(1);
  return path;
}

// Paths (device form, lower case) of every image mapped in every running
// far.exe, including this one. `complete` is false if any far.exe could not
// be inspected - then nobody can say a file is unused.
std::vector<std::wstring> ImagesLoadedByFar(bool& complete) {
  complete = true;
  std::vector<std::wstring> images;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    complete = false;
    return images;
  }
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
    if (Lower(entry.szExeFile) != L"far.exe") continue;
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, entry.th32ProcessID);
    if (!process) {
      complete = false;  // e.g. a Far running as administrator
      continue;
    }
    std::vector<HMODULE> modules(1024);
    DWORD needed = 0;
    for (;;) {
      if (!EnumProcessModulesEx(process, modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &needed,
                                LIST_MODULES_ALL)) {
        complete = false;
        needed = 0;
        break;
      }
      if (needed <= modules.size() * sizeof(HMODULE)) break;
      modules.resize(needed / sizeof(HMODULE) + 16);
    }
    for (size_t i = 0; i < needed / sizeof(HMODULE); ++i) {
      wchar_t mapped[MAX_PATH * 2] = {};
      // The name of the file behind the mapping as it is *now*, so a DLL
      // that was renamed to *.old after loading is reported as *.old.
      if (GetMappedFileNameW(process, modules[i], mapped, MAX_PATH * 2)) images.push_back(Lower(mapped));
    }
    CloseHandle(process);
  }
  CloseHandle(snapshot);
  return images;
}

void Shell(const std::wstring& url) {
  ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::string ExpectedSha(const std::string& shaText) {
  std::string expected = shaText.substr(0, std::min<size_t>(64, shaText.size()));
  for (auto& c : expected) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return expected;
}

bool WriteNewFile(const std::wstring& path, const std::string& bytes) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  DWORD written = 0;
  bool ok = file != INVALID_HANDLE_VALUE &&
            WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
            written == bytes.size() && FlushFileBuffers(file);
  if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  if (!ok) DeleteFileW(path.c_str());
  return ok;
}

struct Answer {
  int status = 0;
  std::string body;
  std::wstring error;
};

const int kCancelled = -1;

// HttpsGet on a worker thread, behind a wait box that Esc gets out of.
Answer Fetch(const std::wstring& url, const wchar_t* accept, const std::wstring& what) {
  Answer cancelled;
  cancelled.status = kCancelled;
  const std::wstring type = accept;
  return CallCancellable(
      [url, type] {
        Answer answer;
        answer.status = HttpsGet(url, type.c_str(), answer.body, answer.error);
        return answer;
      },
      cancelled, what.c_str());
}

// Quoted for PowerShell, which takes typographic quotes for quotes as well.
std::wstring Quoted(const std::wstring& text) {
  std::wstring result = L"'";
  for (wchar_t c : text) {
    result += c;
    if (c == L'\'' || (c >= 0x2018 && c <= 0x201B)) result += c;
  }
  return result + L"'";
}

// The swap, for a folder only administrators can write to. The download is in a place any program
// of the user can write to, so it is checked again once it's out of their reach.
DWORD SwapElevated(const std::wstring& fresh, const std::wstring& hash, const std::wstring& dll, const std::wstring& old) {
  const std::wstring script =
      L"$ErrorActionPreference='Stop'\n"
      L"$fresh=" + Quoted(fresh) + L"; $dll=" + Quoted(dll) + L"; $old=" + Quoted(old) + L"; $new=$dll+'.new'\n"
      L"try {\n"
      L"  [IO.File]::Copy($fresh,$new,$true)\n"
      L"  $sha=[Security.Cryptography.SHA256]::Create()\n"
      L"  $got=[BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($new))).Replace('-','')\n"
      L"  if ($got -ne " + Quoted(hash) + L") { [IO.File]::Delete($new); exit 13 }\n"
      L"  [IO.File]::Move($dll,$old)\n"
      L"  try { [IO.File]::Move($new,$dll) } catch { [IO.File]::Move($old,$dll); [IO.File]::Delete($new); exit 14 }\n"
      // Windows doesn't delete the ones still in use.
      L"  foreach ($f in [IO.Directory]::GetFiles([IO.Path]::GetDirectoryName($dll),[IO.Path]::GetFileName($dll)+'.*.old')) {\n"
      L"    if ($f -ne $old) { try { [IO.File]::Delete($f) } catch {} }\n"
      L"  }\n"
      L"  exit 0\n"
      L"} catch { exit 12 }\n";

  DWORD size = 0;
  const auto* bytes = reinterpret_cast<const BYTE*>(script.data());
  const DWORD count = static_cast<DWORD>(script.size() * sizeof(wchar_t));
  CryptBinaryToStringW(bytes, count, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &size);
  std::wstring encoded(size, L'\0');
  if (!CryptBinaryToStringW(bytes, count, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, &encoded[0], &size)) return GetLastError();
  encoded.resize(size);

  wchar_t system[MAX_PATH] = {};
  GetSystemDirectoryW(system, MAX_PATH);
  const std::wstring shell = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
  const std::wstring parameters = L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + encoded;

  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  info.lpVerb = L"runas";
#ifdef NETWORK_TEST_HOOKS
  if (GetEnvironmentVariableW(L"FARNET_TEST_ELEVATE", nullptr, 0)) info.lpVerb = nullptr;
#endif
  info.lpFile = shell.c_str();
  info.lpParameters = parameters.c_str();
  info.nShow = SW_HIDE;
  if (!ShellExecuteExW(&info)) return GetLastError();
  if (!info.hProcess) return ERROR_GEN_FAILURE;

  DWORD code = ERROR_TIMEOUT;
  if (WaitForSingleObject(info.hProcess, 60000) == WAIT_OBJECT_0) GetExitCodeProcess(info.hProcess, &code);
  CloseHandle(info.hProcess);
  return code;
}

}  // namespace

void CleanupOldFiles() {
  std::wstring dll = OwnDllPath();
  std::wstring dir = DirOf(dll);
  if (dir.empty()) return;
  std::vector<std::wstring> candidates;
  WIN32_FIND_DATAW fd;
  HANDLE find = FindFirstFileW((dll + L".*.old").c_str(), &fd);
  if (find == INVALID_HANDLE_VALUE) return;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) candidates.push_back(dir + L"\\" + fd.cFileName);
  } while (FindNextFileW(find, &fd));
  FindClose(find);
  if (candidates.empty()) return;

  bool complete = false;
  std::vector<std::wstring> loaded = ImagesLoadedByFar(complete);
  if (!complete) return;  // some Far could not be checked: keep everything
  for (const auto& path : candidates) {
    std::wstring device = Lower(ToDevicePath(path));
    if (std::find(loaded.begin(), loaded.end(), device) != loaded.end()) continue;  // still in use
    // Windows also refuses to delete a DLL any process has loaded, so a
    // failure here just means "try again next time".
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(path.c_str());
  }
}

void CheckForUpdates() {
  const std::wstring title = L"Check for updates";
  const std::wstring current = W(updcfg::kVersion);
  std::wstring api = L"https://api.github.com/repos/" + W(updcfg::kOwner) + L"/" + W(updcfg::kRepo) + L"/releases/latest";
#ifdef NETWORK_TEST_HOOKS
  wchar_t testUrl[256];
  if (GetEnvironmentVariableW(L"FARNET_TEST_UPDATE_URL", testUrl, 256)) api = testUrl;
#endif

  const Answer latest = Fetch(api, L"application/vnd.github+json", L"Asking GitHub for the latest version...");
  const int status = latest.status;
  if (status == kCancelled) return;
  if (status == 0) {
    fui::ShowError(title, L"Could not reach GitHub:\n" + latest.error);
    return;
  }
  if (status == 404) {
    fui::ShowInfo(title, L"No releases were found.");
    return;
  }
  if (status != 200) {
    fui::ShowError(title, L"GitHub answered with HTTP " + std::to_wstring(status) +
                              (status == 403 ? L".\nThe hourly limit for anonymous requests may be used up." : L"."));
    return;
  }
  core::JsonValue release;
  try {
    release = core::ParseJson(latest.body);
  } catch (const std::exception&) {
    fui::ShowError(title, L"GitHub sent an unexpected answer.");
    return;
  }
  std::string tag = release["tag_name"].asString();
  std::wstring page = W(release["html_url"].asString());
  if (!IsNewer(tag, updcfg::kVersion)) {
    fui::ShowInfo(title, std::wstring(updcfg::kProduct) + L" is up to date.\nYou have version " + current +
                             L"; the latest release is " + W(tag) + L".");
    return;
  }

  std::vector<std::wstring> lines{title, std::wstring(updcfg::kProduct) + L" " + W(tag) + L" is available.",
                                  L"You have version " + current + L".", L"\x1"};
  {
    std::wstring notes = W(release["body"].asString());
    size_t start = 0, shown = 0;
    while (start < notes.size() && shown < 10) {
      size_t end = notes.find(L'\n', start);
      std::wstring line = notes.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
      while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
      if (!line.empty()) {
        if (line.size() > 72) line = line.substr(0, 69) + L"...";
        lines.push_back(line);
        ++shown;
      }
      if (end == std::wstring::npos) break;
      start = end + 1;
    }
  }
  intptr_t choice = fui::Message(FMSG_LEFTALIGN, lines, {L"&Update now", L"Open release &page", L"&Cancel"}, UpdateMessageGuid);
  if (choice == 1) Shell(page);
  if (choice != 0) return;

  std::wstring dll = OwnDllPath();
  std::string dllName = updcfg::kDllName;
  std::string dllUrl, shaUrl;
  uint64_t dllSize = 0;
  for (const auto& asset : release["assets"].items()) {
    std::string name = asset["name"].asString();
    if (name == dllName) {
      dllUrl = asset["browser_download_url"].asString();
      dllSize = asset["size"].asUInt();
    } else if (name == dllName + ".sha256") {
      shaUrl = asset["browser_download_url"].asString();
    }
  }
  if (dllUrl.empty() || shaUrl.empty()) {
    if (fui::Message(FMSG_WARNING, {title, L"This release has no files for automatic updates.", L"Please update by hand."},
                     {L"Open release &page", L"&Close"}, UpdateMessageGuid) == 0) {
      Shell(page);
    }
    return;
  }

  const std::wstring downloading = L"Downloading " + W(tag) + L"...";
  Answer sha = Fetch(W(shaUrl), L"application/octet-stream", downloading);
  Answer file = sha.status == 200 ? Fetch(W(dllUrl), L"application/octet-stream", downloading) : sha;
  if (file.status == kCancelled) return;
  if (file.status != 200) {
    fui::ShowError(title, L"The download failed: " + (file.error.empty() ? L"HTTP " + std::to_wstring(file.status) : file.error));
    return;
  }
  const std::string& dllBytes = file.body;
  const std::string expected = ExpectedSha(sha.body);
  if ((dllSize && dllBytes.size() != dllSize) || dllBytes.size() < 4096 || dllBytes.compare(0, 2, "MZ") != 0 ||
      expected.size() != 64 || Sha256Hex(dllBytes) != expected) {
    fui::ShowError(title, L"The downloaded file failed its integrity check.\nNothing was changed.");
    return;
  }

  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t stamp[32];
  swprintf(stamp, 32, L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
  const std::wstring old = dll + L"." + current + L"-" + stamp + L".old";

  bool writable = CanWriteTo(DirOf(dll));
#ifdef NETWORK_TEST_HOOKS
  if (GetEnvironmentVariableW(L"FARNET_TEST_ELEVATE", nullptr, 0)) writable = false;
#endif

  if (writable) {
    // Write next to the old file, then swap by renaming (allowed while the DLL is loaded).
    const std::wstring fresh = dll + L".new";
    if (!WriteNewFile(fresh, dllBytes)) {
      fui::ShowError(title, L"Could not write " + fresh + L".\nNothing was changed.");
      return;
    }
    if (!MoveFileExW(dll.c_str(), old.c_str(), 0)) {
      DeleteFileW(fresh.c_str());
      fui::ShowError(title, L"Could not rename the current plugin file.\nNothing was changed.");
      return;
    }
    if (!MoveFileExW(fresh.c_str(), dll.c_str(), 0)) {
      MoveFileExW(old.c_str(), dll.c_str(), 0);  // put the old one back
      DeleteFileW(fresh.c_str());
      fui::ShowError(title, L"Could not put the new plugin file in place.\nThe old version was restored.");
      return;
    }
    CleanupOldFiles();  // removes earlier leftovers nobody uses; this run's .old is still loaded
  } else {
    // This plugin comes with Far, so it's normally in Program Files, and it can't move to the
    // profile like others can: Far would find two of them.
    wchar_t temp[MAX_PATH + 1] = {};
    GetTempPathW(MAX_PATH + 1, temp);
    const std::wstring fresh = std::wstring(temp) + L"far-network2-" + std::to_wstring(GetCurrentProcessId()) + L"-" + stamp + L".dll";
    if (!WriteNewFile(fresh, dllBytes)) {
      fui::ShowError(title, L"Could not write " + fresh + L".\nNothing was changed.");
      return;
    }
    HANDLE screen = PsInfo.SaveScreen(0, 0, -1, -1);
    fui::Message(FMSG_NONE, {title, L"Waiting for administrator rights to replace the plugin..."}, {}, UpdateMessageGuid);
    const DWORD result = SwapElevated(fresh, W(expected), dll, old);
    PsInfo.RestoreScreen(nullptr);
    PsInfo.RestoreScreen(screen);
    DeleteFileW(fresh.c_str());
    if (result == ERROR_CANCELLED) {
      fui::ShowInfo(title, L"Administrator rights were not given.\nNothing was changed.");
      return;
    }
    if (result != 0) {
      fui::ShowError(title, L"Could not replace the plugin file (error " + std::to_wstring(result) + L").\nPlease update from the release page.");
      return;
    }
  }

  fui::Message(FMSG_LEFTALIGN,
               {title, std::wstring(updcfg::kProduct) + L" was updated to " + W(tag) + L".", L"\x1",
                L"Restart Far to start using the new version.",
                L"Far windows that are open now keep the old version until they restart.",
                L"The old file (" + LeafOf(old) + L")",
                L"is deleted by a later update or start of Far, once nothing uses it."},
               {L"OK"}, UpdateMessageGuid);
}

}  // namespace updater
