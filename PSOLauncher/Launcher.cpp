#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <winhttp.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <sstream>
#include <commctrl.h>
#include <uxtheme.h>
#include <cmath>
#include <limits>
#include <bcrypt.h>
#include <objbase.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>
#include <array>
#include <vector>
#include <set>
#include <string>
#include <stdexcept>
#include <thread>
#include <memory>
#include <functional>
#include <algorithm>
#include <cwctype>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace fs = std::filesystem;
using Status = std::function<void(std::wstring)>;
using Transfer = std::function<void(uintmax_t)>;
using DownloadProgress = std::function<void(int, std::wstring)>;
constexpr UINT transferMessage = WM_APP + 3;
constexpr UINT playersMessage = WM_APP + 4;
constexpr UINT_PTR playersTimer = 2;
constexpr UINT_PTR gameLaunchTimer = 3;
constexpr wchar_t lobbiesUrl[] = L"https://ohiohook.cc/relay-test/api/lobbies?v=15";
constexpr wchar_t gameExe[] = L"ProSoccerOnline.exe";
constexpr wchar_t gameShippingExe[] = L"ProSoccerOnline-Win64-Shipping.exe";
constexpr wchar_t manifest[] = L"manifest.tsv";
constexpr wchar_t releaseUrl[] = L"https://ohiohook.cc/pso1/";
constexpr UINT progressMessage = WM_APP + 1, doneMessage = WM_APP + 2;

void Require(bool ok, const char* error)
{
    if (!ok) throw std::runtime_error(error);
}

std::wstring Wide(const std::string& s)
{
    if (s.empty()) return {};
    const int count =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    Require(count > 0, "Invalid UTF-8.");
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), result.data(), count);
    return result;
}

struct InternetHandle
{
    HINTERNET value;
    ~InternetHandle()
    {
        if (value) WinHttpCloseHandle(value);
    }
};

void ReadHttp(const std::wstring& url, std::ostream& file, uintmax_t limit, const Transfer& transferred, bool shortRequest = false)
{
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
    parts.dwUserNameLength = parts.dwPasswordLength = DWORD(-1);
    Require(WinHttpCrackUrl(url.c_str(), 0, 0, &parts) && parts.nScheme == INTERNET_SCHEME_HTTPS && !parts.dwUserNameLength && !parts.dwPasswordLength && (!parts.dwExtraInfoLength || shortRequest), "Use an HTTPS release directory URL.");
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    InternetHandle session{
        WinHttpOpen(L"PSOLauncher/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    Require(session.value != nullptr, "Could not initialize HTTPS.");
    if (shortRequest)
        WinHttpSetTimeouts(session.value, 5000, 5000, 5000, 5000);
    else
        WinHttpSetTimeouts(session.value, 10000, 10000, 15000, 30000);
    InternetHandle connection{WinHttpConnect(session.value, host.c_str(), parts.nPort, 0)};
    Require(connection.value != nullptr, "Could not connect to the update server.");
    InternetHandle request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH)};
    Require(request.value != nullptr, "Could not open update request.");
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    Require(WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)), "Could not configure HTTPS request.");
    Require(WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(request.value, nullptr), "Update download failed.");
    DWORD status = 0, length = sizeof(status);
    Require(WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &length, nullptr), "Could not read the update server's HTTP status.");
    if (status != 200)
    {
        std::string resource;
        resource.reserve(path.size());
        for (const wchar_t character : path)
            resource += static_cast<char>(character);
        throw std::runtime_error("HTTP " + std::to_string(status) + " for " + resource);
    }

    std::array<char, 65536> buffer{};
    uintmax_t total = 0;
    for (;;)
    {
        DWORD read = 0;
        Require(WinHttpReadData(request.value, buffer.data(), static_cast<DWORD>(buffer.size()), &read), "Connection interrupted during download.");
        if (!read) break;
        total += read;
        Require(total <= limit, "Downloaded file exceeds the expected size.");
        file.write(buffer.data(), read);
        Require(bool(file), "Could not write the download file.");
        if (transferred) transferred(read);
    }
}

void Download(const std::wstring& url, const fs::path& output, uintmax_t limit, const Transfer& transferred)
{
    std::ofstream file(output, std::ios::binary);
    Require(bool(file), "Could not create the download file.");
    ReadHttp(url, file, limit, transferred);
    file.close();
    Require(bool(file), "Could not save the download file.");
}

int CountActivePlayers(const std::string& body)
{
    using winrt::Windows::Data::Json::JsonObject;
    const auto response = JsonObject::Parse(winrt::to_hstring(body));
    const auto lobbies = response.GetNamedArray(L"lobbies");
    int total = 0;
    for (const auto& lobby : lobbies)
    {
        const double players = lobby.GetObject().GetNamedNumber(L"players");
        Require(players >= 0 && players <= 128 && players == std::floor(players), "Invalid live player count.");
        total += static_cast<int>(players);
    }
    return total;
}

std::wstring UrlPath(const std::string& path)
{
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring result;
    for (const unsigned char c : path)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
            c == '_' || c == '.' || c == '/')
        {
            result += static_cast<wchar_t>(c);
        }
        else
        {
            result += L'%';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
    }
    return result;
}

std::string Sha256(const fs::path& path)
{
    struct Hash
    {
        BCRYPT_ALG_HANDLE algorithm{};
        BCRYPT_HASH_HANDLE value{};
        ~Hash()
        {
            if (value) BCryptDestroyHash(value);
            if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
        }
    } hash;
    Require(BCryptOpenAlgorithmProvider(&hash.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 && BCryptCreateHash(hash.algorithm, &hash.value, nullptr, 0, nullptr, 0, 0) == 0, "Could not initialize SHA-256.");
    std::ifstream file(path, std::ios::binary);
    Require(bool(file), "Could not read a game file.");
    std::array<unsigned char, 65536> block{};
    while (file)
    {
        file.read(reinterpret_cast<char*>(block.data()), block.size());
        Require(BCryptHashData(hash.value, block.data(), static_cast<ULONG>(file.gcount()), 0) == 0, "Could not calculate SHA-256.");
    }
    Require(file.eof() && !file.bad(), "Game file read failed.");
    std::array<unsigned char, 32> digest{};
    Require(BCryptFinishHash(hash.value, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0, "Could not finish SHA-256.");
    std::string result;
    constexpr char hex[] = "0123456789abcdef";
    for (const auto b : digest)
    {
        result += hex[b >> 4];
        result += hex[b & 15];
    }
    return result;
}

struct Entry
{
    fs::path path;
    std::string urlPath, hash;
    uintmax_t size;
};

fs::path SafePath(const std::string& name)
{
    Require(!name.empty() && name.find_first_of("\\:\"<>|?*") == std::string::npos, "Invalid path in release manifest.");
    const fs::path path(Wide(name));
    Require(!path.has_root_path(), "Absolute path in release manifest.");
    for (const auto& part : path)
    {
        const auto component = part.wstring();
        Require(!component.empty() && component != L"." && component != L".." && component.back() != L'.' && component.back() != L' ' && std::none_of(component.begin(), component.end(), [](wchar_t c) { return c < 32; }), "Unsafe path in release manifest.");
        auto base = part.stem().wstring();
        base.resize(base.find(L'.') == std::wstring::npos ? base.size() : base.find(L'.'));
        std::transform(base.begin(), base.end(), base.begin(), towupper);
        Require(base != L"CON" && base != L"PRN" && base != L"AUX" && base != L"NUL" && !(base.size() == 4 && (base.starts_with(L"COM") || base.starts_with(L"LPT")) && std::wstring(L"123456789¹²³").find(base.back()) != std::wstring::npos), "Reserved device name in release manifest.");
    }
    return path;
}

std::vector<Entry> ReadManifest(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    std::string line;
    std::getline(stream, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    Require(line == "PSO-RELEASE-1", "Unsupported release manifest.");
    std::vector<Entry> entries;
    std::set<std::wstring> names;
    while (std::getline(stream, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto first = line.find('\t'), second = line.find('\t', first + 1);
        Require(first == 64 && second != std::string::npos, "Invalid release manifest entry.");
        auto hash = line.substr(0, first);
        Require(hash.find_first_not_of("0123456789abcdef") == std::string::npos, "Invalid release hash.");
        const auto size = line.substr(first + 1, second - first - 1);
        Require(!size.empty() && size.find_first_not_of("0123456789") == std::string::npos, "Invalid file size.");
        auto name = line.substr(second + 1);
        auto relative = SafePath(name);
        auto key = relative.generic_wstring();
        std::transform(key.begin(), key.end(), key.begin(), towlower);
        Require(!key.starts_with(L".pso-update") && key != L"manifest.tsv" && names.insert(key).second, "Duplicate or reserved release path.");
        entries.push_back({std::move(relative), std::move(name), std::move(hash), std::stoull(size)});
    }
    Require(stream.eof() && !stream.bad() && names.contains(L"prosocceronline.exe"), "The release manifest is incomplete.");
    return entries;
}

bool GameRunning()
{
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    Require(snapshot != INVALID_HANDLE_VALUE, "Could not check whether the game is running.");
    PROCESSENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32First(snapshot, &entry); more; more = Process32Next(snapshot, &entry))
    {
        if (!_wcsicmp(entry.szExeFile, gameExe) || !_wcsicmp(entry.szExeFile, gameShippingExe))
        {
            found = true;
            break;
        }
    }
    CloseHandle(snapshot);
    return found;
}

struct GameLaunch
{
    fs::path executable, shippingExecutable;
    ULONGLONG deadline = 0;
    bool windowFound = false;
};

BOOL CALLBACK IsGameWindow(HWND window, LPARAM context)
{
    if (!IsWindowVisible(window)) return TRUE;
    std::array<wchar_t, 32> className{};
    if (!GetClassNameW(window, className.data(), static_cast<int>(className.size())) ||
        wcscmp(className.data(), L"UnrealWindow") != 0)
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return TRUE;
    std::array<wchar_t, MAX_PATH> path{};
    DWORD length = static_cast<DWORD>(path.size());
    const BOOL read = QueryFullProcessImageNameW(process, 0, path.data(), &length);
    CloseHandle(process);
    if (!read) return TRUE;

    auto& launch = *reinterpret_cast<GameLaunch*>(context);
    launch.windowFound = _wcsicmp(path.data(), launch.executable.c_str()) == 0 ||
                         _wcsicmp(path.data(), launch.shippingExecutable.c_str()) == 0;
    return !launch.windowFound;
}

void RejectReparsePoints(const fs::path& root, const fs::path& relative)
{
    auto current = root;
    for (const auto& part : relative)
    {
        current /= part;
        const DWORD attributes = GetFileAttributesW(current.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES)
            Require(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT), "An update path points outside the installation.");
    }
}

int Update(const fs::path& directory, std::wstring source, const Status& report, const DownloadProgress& progress = {})
{
    Require(!source.empty() && !directory.empty(), "The installation location or release URL is missing.");
    std::error_code directoryError;
    fs::create_directories(directory, directoryError);
    Require(!directoryError, "Could not create the PSO installation folder on the Windows drive.");
    const auto root = fs::canonical(directory);
    const bool remote = source.starts_with(L"https://");
    if (remote && !source.ends_with(L"/")) source += L'/';
    const auto local = remote ? fs::path{} : fs::canonical(source);
    Require(remote || local != root, "The release and installation directories must be separate.");
    const auto stage = root / L".pso-update";
    const auto lockPath = root / L".pso-update.lock";
    RejectReparsePoints(root, L".pso-update.lock");
    RejectReparsePoints(root, L".pso-update");
    struct Lock
    {
        HANDLE value;
        ~Lock()
        {
            if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
        }
    } lock{CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr)};
    Require(lock.value != INVALID_HANDLE_VALUE, "The installation is locked or cannot be written.");
    Require(!fs::exists(stage / L"applying"), "An interrupted installation has backups in .pso-update. Restore them before retrying.");
    fs::remove_all(stage);
    fs::create_directory(stage);
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            if (!fs::exists(path / L"applying", ec) && !ec) fs::remove_all(path, ec);
        }
    } cleanup{stage};
    auto fetch = [&](const fs::path& relative, const std::string& encoded, const fs::path& target, uintmax_t maxSize, const Transfer& transferred = {})
    {
        if (remote)
            Download(source + UrlPath(encoded), target, maxSize, transferred);
        else
        {
            Require(fs::file_size(local / relative) <= maxSize, "Release file exceeds its expected size.");
            fs::copy_file(local / relative, target);
            if (transferred) transferred(fs::file_size(target));
        }
    };
    report(L"Reading release manifest...");
    fetch(manifest, "manifest.tsv", stage / manifest, 16 * 1024 * 1024);
    const auto entries = ReadManifest(stage / manifest);
    std::vector<const Entry*> changed;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (progress)
        {
            const auto percent = static_cast<int>(100.0 * i / entries.size());
            progress(percent, std::to_wstring(percent) + L"% checked");
        }
        const auto& entry = entries[i];
        report(L"Checking " + std::to_wstring(i + 1) + L" / " + std::to_wstring(entries.size()) + L"\n" + entry.path.wstring());
        RejectReparsePoints(root, entry.path);
        const auto destination = root / entry.path;
        if (fs::exists(destination))
        {
            Require(fs::is_regular_file(destination), "A game file path is occupied by a directory.");
            if (fs::file_size(destination) == entry.size && Sha256(destination) == entry.hash) continue;
        }
        changed.push_back(&entry);
    }
    if (progress) progress(100, L"100% checked");
    if (changed.empty()) return 0;
    uintmax_t totalBytes = 0, receivedBytes = 0;
    for (const auto* entry : changed)
    {
        Require(entry->size <= std::numeric_limits<uintmax_t>::max() - totalBytes, "The release size exceeds the supported limit.");
        totalBytes += entry->size;
    }
    ULONGLONG elapsedDownloadMs = 0;
    ULONGLONG fileStarted = 0;
    ULONGLONG lastPublished = 0;
    const auto publishProgress = [&](bool force)
    {
        if (!progress) return;
        const auto now = GetTickCount64();
        if (!force && lastPublished && now - lastPublished < 250) return;
        lastPublished = now;
        if (receivedBytes == totalBytes)
        {
            progress(100, L"100% downloaded");
            return;
        }
        const int percent = static_cast<int>(100.0 * receivedBytes / totalBytes);
        auto label = std::to_wstring(percent) + L"% downloaded";
        const auto elapsed = elapsedDownloadMs + (fileStarted ? now - fileStarted : 0);
        if (receivedBytes && elapsed >= 1000)
        {
            const auto seconds = static_cast<uintmax_t>(std::ceil((static_cast<double>(totalBytes - receivedBytes) / receivedBytes) * (elapsed / 1000.0)));
            if (seconds >= 3600)
                label += L"   •   About " + std::to_wstring(seconds / 3600) + L"h " +
                         std::to_wstring(seconds / 60 % 60) + L"m left";
            else
                label += L"   •   About " + std::to_wstring(seconds / 60) + L"m " +
                         std::to_wstring(seconds % 60) + L"s left";
        }
        else
        {
            label += L"   •   Estimating time left…";
        }
        progress(percent, std::move(label));
    };
    publishProgress(true);
    for (size_t i = 0; i < changed.size(); ++i)
    {
        const auto& entry = *changed[i];
        report(L"Downloading " + std::to_wstring(i + 1) + L" / " + std::to_wstring(changed.size()) + L"\n" + entry.path.wstring());
        const auto target = stage / L"new" / entry.path;
        fs::create_directories(target.parent_path());
        fileStarted = GetTickCount64();
        fetch(entry.path,
              entry.urlPath,
              target,
              entry.size,
              [&](uintmax_t count)
              {
                  receivedBytes += count;
                  publishProgress(false);
              });
        elapsedDownloadMs += GetTickCount64() - fileStarted;
        fileStarted = 0;
        publishProgress(true);
        Require(fs::file_size(target) == entry.size && Sha256(target) == entry.hash, "A downloaded file failed verification. The current installation was preserved.");
    }
    Require(!GameRunning(), "Close the game before applying the update.");
    struct Move
    {
        fs::path destination, backup;
        bool saved = false, installed = false;
    };
    std::vector<Move> moves;
    moves.reserve(changed.size());
    const auto marker = stage / L"applying";
    std::ofstream journal(marker);
    Require(bool(journal), "Could not initialize the update journal.");
    for (const auto* entry : changed)
        journal << entry->urlPath << '\n';
    journal.close();
    Require(bool(journal), "Could not save the update journal.");
    report(L"Applying verified files...");
    try
    {
        for (const auto* entry : changed)
        {
            RejectReparsePoints(root, entry->path);
            auto& move = moves.emplace_back(Move{root / entry->path, stage / L"backup" / entry->path});
            fs::create_directories(move.destination.parent_path());
            if (fs::exists(move.destination))
            {
                fs::create_directories(move.backup.parent_path());
                fs::rename(move.destination, move.backup);
                move.saved = true;
            }
            fs::rename(stage / L"new" / entry->path, move.destination);
            move.installed = true;
        }
        fs::remove(marker);
    }
    catch (...)
    {
        bool restored = true;
        for (auto i = moves.rbegin(); i != moves.rend(); ++i)
        {
            std::error_code ec;
            if (i->installed) fs::remove(i->destination, ec);
            if (i->saved && !ec) fs::rename(i->backup, i->destination, ec);
            if (ec) restored = false;
        }
        if (restored)
            fs::remove(marker);
        else
            throw std::runtime_error("Update recovery failed. Backups are in .pso-update.");
        throw;
    }
    return static_cast<int>(changed.size());
}

#include "LauncherMedia.hpp"

constexpr int bannerWidth = 800;
constexpr int bannerHeight = 450;
constexpr int clientHeight = 632;
constexpr COLORREF panelColor = RGB(17, 22, 32);
HWND statusBox{}, statusPath{}, checkButton{}, playButton{}, progressBar{}, progressLabel{}, musicBox{};
HWND playersLabel{};
bool fetchingPlayers = false;
bool musicOn = false;
double switchPosition = 0, switchStart = 0;
ULONGLONG switchStartedAt = 0;
constexpr UINT_PTR switchTimer = 1;
constexpr double switchDurationMs = 180.0;
HBRUSH panelBrush{};
HFONT interfaceFont{};
LauncherMedia launcherMedia;

LRESULT CALLBACK BannerProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_PAINT)
    {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        if (!launcherMedia.DrawVideo())
        {
            FillRect(dc, &paint.rcPaint, panelBrush);
            const auto icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON, 96, 96, LR_SHARED));
            if (icon)
                DrawIconEx(dc, (bannerWidth - 96) / 2, (bannerHeight - 96) / 2, icon, 96, 96, 0, nullptr, DI_NORMAL);
        }
        EndPaint(window, &paint);
        return 0;
    }
    if (message == WM_SIZE) launcherMedia.DrawVideo();
    return DefWindowProcW(window, message, w, l);
}
bool busy = false;
bool gameReady = false;
GameLaunch gameLaunch;

fs::path GameFolder()
{
    std::array<wchar_t, MAX_PATH> directory{};
    const UINT length = GetSystemWindowsDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    Require(length && length < directory.size(), "Could not detect the Windows system drive.");
    const auto drive = fs::path(directory.data()).root_path();
    Require(!drive.empty(), "Could not detect the Windows system drive.");
    return drive / L"pso1";
}
void SetBusy(bool value)
{
    busy = value;
    EnableWindow(checkButton, !value);
    EnableWindow(playButton, !value && gameReady);
}

void RunUpdate(HWND window)
{
    gameReady = false;
    SetBusy(true);
    SendMessageW(progressBar, PBM_SETPOS, 0, 0);
    SetWindowTextW(progressLabel, L"");
    SetWindowTextW(statusPath, L"");
    std::thread(
        [window]
        {
            auto send = [window](UINT message, std::wstring value, WPARAM succeeded = 0)
            {
                auto payload = std::make_unique<std::wstring>(std::move(value));
                if (PostMessageW(window, message, succeeded, reinterpret_cast<LPARAM>(payload.get())))
                    payload.release();
            };
            try
            {
                const auto folder = GameFolder();
                const int changed = Update(
                    folder,
                    releaseUrl,
                    [&](std::wstring value) { send(progressMessage, std::move(value)); },
                    [window](int percent, std::wstring label)
                    {
                        auto payload = std::make_unique<std::wstring>(std::move(label));
                        if (PostMessageW(window, transferMessage, percent, reinterpret_cast<LPARAM>(payload.get())))
                            payload.release();
                    });
                send(doneMessage, changed ? std::to_wstring(changed) + L" file(s) updated." : L"The game is up to date.", TRUE);
            }
            catch (const std::exception& e)
            {
                try
                {
                    send(doneMessage, Wide(e.what()));
                }
                catch (...)
                {
                    send(doneMessage, L"The update could not be completed.");
                }
            }
        })
        .detach();
}

void RefreshActivePlayers(HWND window)
{
    if (fetchingPlayers) return;
    fetchingPlayers = true;
    try
    {
        std::thread(
            [window]
            {
                int count = -1;
                try
                {
                    std::ostringstream response;
                    ReadHttp(lobbiesUrl, response, 1024 * 1024, {}, true);
                    winrt::init_apartment();
                    struct Apartment
                    {
                        ~Apartment()
                        {
                            winrt::uninit_apartment();
                        }
                    } apartment;
                    count = CountActivePlayers(response.str());
                }
                catch (...)
                {
                    // A network or response error is shown as unavailable.
                }
                PostMessageW(window, playersMessage, 0, count);
            })
            .detach();
    }
    catch (...)
    {
        fetchingPlayers = false;
        SetWindowTextW(playersLabel, L"Active Players   —");
    }
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_CREATE)
    {
        auto control = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int width, int height, INT_PTR id = 0)
        {
            const HWND child = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height, window, reinterpret_cast<HMENU>(id), GetModuleHandleW(nullptr), nullptr);
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(interfaceFont), TRUE);
            return child;
        };
        const HWND banner = control(L"PSOBackgroundVideo", L"", 0, 0, 0, bannerWidth, bannerHeight);
        try
        {
            if (!launcherMedia.StartVideo(banner)) launcherMedia.Stop();
        }
        catch (...)
        {
            launcherMedia.Stop();
        }
        statusBox =
            control(L"STATIC", L"Checking for updates...", SS_ENDELLIPSIS | SS_NOPREFIX, 24, 469, 590, 22);
        statusPath = control(L"STATIC", L"", SS_PATHELLIPSIS | SS_NOPREFIX, 24, 496, 752, 23);
        musicBox = control(L"BUTTON", L"Music", BS_OWNERDRAW | WS_TABSTOP, 620, 460, 156, 34, 4);
        DWORD music = 1, size = sizeof(music);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\PSOLauncher", L"Music", RRF_RT_REG_DWORD, nullptr, &music, &size);
        musicOn = music && launcherMedia.Music(true);
        switchPosition = musicOn ? 1.0 : 0.0;
        SetWindowTextW(musicBox, musicOn ? L"Music on" : L"Music off");
        progressBar = control(PROGRESS_CLASSW, L"", PBS_SMOOTH, 24, 526, 752, 12);
        SetWindowTheme(progressBar, L"", L"");
        SendMessageW(progressBar, PBM_SETBKCOLOR, 0, RGB(42, 53, 70));
        SendMessageW(progressBar, PBM_SETBARCOLOR, 0, RGB(41, 191, 146));
        progressLabel = control(L"STATIC", L"", 0, 24, 546, 752, 22);
        checkButton = control(L"BUTTON", L"Check for updates", WS_TABSTOP | BS_OWNERDRAW, 24, 575, 176, 36, 2);
        playButton = control(L"BUTTON", L"Play", WS_TABSTOP | BS_OWNERDRAW, 630, 575, 146, 36, 3);
        playersLabel = control(L"STATIC", L"Active Players   —", SS_CENTER | SS_CENTERIMAGE, 212, 575, 406, 36);
        SetTimer(window, playersTimer, 30000, nullptr);
        RefreshActivePlayers(window);
        return 0;
    }
    if (message == WM_CTLCOLORSTATIC || message == WM_CTLCOLORBTN)
    {
        const HDC dc = reinterpret_cast<HDC>(w);
        SetTextColor(dc, reinterpret_cast<HWND>(l) == playersLabel ? RGB(103, 220, 184) : RGB(233, 238, 245));
        SetBkColor(dc, panelColor);
        return reinterpret_cast<LRESULT>(panelBrush);
    }
    if (message == WM_DRAWITEM && w == 4)
    {
        const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(l);
        const RECT area = item.rcItem;
        FillRect(item.hDC, &area, panelBrush);
        const HGDIOBJ originalBrush = SelectObject(item.hDC, GetStockObject(DC_BRUSH));
        const HGDIOBJ originalPen = SelectObject(item.hDC, GetStockObject(NULL_PEN));
        const bool focused = (item.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS;
        SetDCBrushColor(item.hDC, item.itemState & ODS_SELECTED ? RGB(43, 55, 72) : focused                     ? RGB(36, 49, 66) : RGB(29, 39, 53));
        RoundRect(item.hDC, area.left, area.top, area.right, area.bottom, 14, 14);
        const auto blend = [](int from, int to)
        { return static_cast<int>(std::lround(from + (to - from) * switchPosition)); };
        SetDCBrushColor(item.hDC, RGB(blend(68, 41), blend(82, 191), blend(101, 146)));
        const int track = area.right - 53, top = area.top + 8;
        RoundRect(item.hDC, track, top, track + 41, top + 18, 18, 18);
        const int knob = track + 3 + static_cast<int>(std::lround(21 * switchPosition));
        SetDCBrushColor(item.hDC, RGB(245, 248, 252));
        Ellipse(item.hDC, knob, top + 3, knob + 14, top + 15);
        SelectObject(item.hDC, originalPen);
        SelectObject(item.hDC, originalBrush);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, RGB(233, 238, 245));
        SelectObject(item.hDC, interfaceFont);
        RECT label{area.left + 12, area.top, track - 6, area.bottom};
        DrawTextW(item.hDC, musicOn ? L"Music on" : L"Music off", -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        return TRUE;
    }
    if (message == WM_DRAWITEM && (w == 2 || w == 3))
    {
        const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(l);
        const bool disabled = (item.itemState & ODS_DISABLED) != 0;
        const bool pressed = (item.itemState & ODS_SELECTED) != 0;
        COLORREF fill = disabled ? RGB(36, 44, 56) : RGB(45, 56, 73);
        if (!disabled && w == 3) fill = pressed ? RGB(26, 144, 113) : RGB(41, 191, 146);
        if (!disabled && w == 2 && pressed) fill = RGB(58, 73, 93);
        const HBRUSH brush = CreateSolidBrush(fill);
        FillRect(item.hDC, &item.rcItem, brush);
        DeleteObject(brush);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, disabled ? RGB(145, 155, 168) : w == 3 ? RGB(8, 30, 26) : RGB(241, 245, 249));
        SelectObject(item.hDC, interfaceFont);
        RECT label = item.rcItem;
        DrawTextW(item.hDC, w == 3 ? L"Play" : L"Check for updates", -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (item.itemState & ODS_FOCUS)
        {
            InflateRect(&label, -3, -3);
            DrawFocusRect(item.hDC, &label);
        }
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(w) == 4 && HIWORD(w) == BN_CLICKED)
    {
        const bool next = !musicOn;
        if (launcherMedia.Music(next))
        {
            musicOn = next;
            switchStart = switchPosition;
            switchStartedAt = GetTickCount64();
            if (!SetTimer(window, switchTimer, 15, nullptr)) switchPosition = musicOn ? 1.0 : 0.0;
        }
        const DWORD enabled = musicOn ? 1 : 0;
        SetWindowTextW(musicBox, musicOn ? L"Music on" : L"Music off");
        InvalidateRect(musicBox, nullptr, FALSE);
        RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\PSOLauncher", L"Music", REG_DWORD, &enabled, sizeof(enabled));
        return 0;
    }
    if (message == WM_COMMAND && !busy && HIWORD(w) == BN_CLICKED)
    {
        switch (LOWORD(w))
        {
        case 2:
            RunUpdate(window);
            return 0;
        case 3:
            if (!gameReady) return 0;
            try
            {
                Require(!GameRunning(), "The game is already running.");
                const auto folder = GameFolder();
                gameLaunch.executable = folder / gameExe;
                gameLaunch.shippingExecutable =
                    folder / L"ProSoccerOnline" / L"Binaries" / L"Win64" / gameShippingExe;
                Require(SetTimer(window, gameLaunchTimer, 250, nullptr) != 0, "Could not monitor game startup.");
                Require(reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", gameLaunch.executable.c_str(), nullptr, folder.c_str(), SW_SHOWNORMAL)) > 32, "Could not start the game.");
                gameLaunch.deadline = GetTickCount64() + 90000;
                SetBusy(true);
                SetWindowTextW(statusBox, L"Starting the game...");
                SetWindowTextW(statusPath, L"");
            }
            catch (const std::exception& error)
            {
                KillTimer(window, gameLaunchTimer);
                SetWindowTextW(statusBox, Wide(error.what()).c_str());
                SetWindowTextW(statusPath, L"");
            }
            return 0;
        }
    }
    if (message == WM_TIMER && w == gameLaunchTimer)
    {
        if (!gameLaunch.deadline) return 0;
        EnumWindows(IsGameWindow, reinterpret_cast<LPARAM>(&gameLaunch));
        if (gameLaunch.windowFound)
        {
            DestroyWindow(window);
        }
        else if (GetTickCount64() >= gameLaunch.deadline)
        {
            KillTimer(window, gameLaunchTimer);
            gameLaunch = {};
            SetBusy(false);
            SetWindowTextW(statusBox, L"The game window did not open in time.");
        }
        return 0;
    }
    if (message == WM_TIMER && w == playersTimer)
    {
        RefreshActivePlayers(window);
        return 0;
    }
    if (message == playersMessage)
    {
        fetchingPlayers = false;
        const auto label = l >= 0 ? std::to_wstring(l) + L"  Active Players" : L"Active Players   —";
        SetWindowTextW(playersLabel, label.c_str());
        return 0;
    }
    if (message == WM_TIMER && w == switchTimer)
    {
        const auto t = std::clamp((GetTickCount64() - switchStartedAt) / switchDurationMs, 0.0, 1.0);
        const auto eased = t * t * (3.0 - 2.0 * t);
        switchPosition = switchStart + ((musicOn ? 1.0 : 0.0) - switchStart) * eased;
        if (t >= 1.0) KillTimer(window, switchTimer);
        InvalidateRect(musicBox, nullptr, FALSE);
        return 0;
    }
    if (message == transferMessage)
    {
        std::unique_ptr<std::wstring> label(reinterpret_cast<std::wstring*>(l));
        SendMessageW(progressBar, PBM_SETPOS, w, 0);
        SetWindowTextW(progressLabel, label->c_str());
        return 0;
    }
    if (message == progressMessage || message == doneMessage)
    {
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(l));
        const auto line = text->find(L'\n');
        if (line != std::wstring::npos)
        {
            SetWindowTextW(statusBox, text->substr(0, line).c_str());
            SetWindowTextW(statusPath, text->c_str() + line + 1);
        }
        else
        {
            const auto resource = text->find(L" for /");
            if (resource != std::wstring::npos)
            {
                SetWindowTextW(statusBox, text->substr(0, resource).c_str());
                SetWindowTextW(statusPath, text->c_str() + resource + 5);
            }
            else
            {
                SetWindowTextW(statusBox, text->c_str());
                SetWindowTextW(statusPath, L"");
            }
        }
        if (message == doneMessage)
        {
            gameReady = w != 0;
            SetBusy(false);
        }
        return 0;
    }
    if (message == WM_CLOSE && busy && !gameLaunch.deadline) return 0;
    if (message == WM_DESTROY)
    {
        KillTimer(window, gameLaunchTimer);
        KillTimer(window, playersTimer);
        launcherMedia.Stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (args && count == 4 && std::wstring(args[1]) == L"--update")
    {
        int result = 0;
        try
        {
            Update(args[2], args[3], [](std::wstring) {});
        }
        catch (...)
        {
            result = 1;
        }
        LocalFree(args);
        return result;
    }
    if (args) LocalFree(args);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&controls);
    panelBrush = CreateSolidBrush(panelColor);
    interfaceFont = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    WNDCLASSW bannerClass{};
    bannerClass.hInstance = instance;
    bannerClass.lpfnWndProc = BannerProc;
    bannerClass.lpszClassName = L"PSOBackgroundVideo";
    RegisterClassW(&bannerClass);
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = panelBrush;
    cls.lpszClassName = L"PSOLauncher";
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    cls.hIconSm =
        static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_SHARED));
    RegisterClassExW(&cls);
    constexpr DWORD windowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT bounds{0, 0, bannerWidth, clientHeight};
    AdjustWindowRect(&bounds, windowStyle, FALSE);
    const HWND window = CreateWindowW(cls.lpszClassName, L"Pro Soccer Online Launcher", windowStyle, CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left, bounds.bottom - bounds.top, nullptr, nullptr, instance, nullptr);
    if (!window)
    {
        CoUninitialize();
        return 1;
    }
    ShowWindow(window, show);
    RunUpdate(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        if (!IsDialogMessageW(window, &message))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    CoUninitialize();
    return static_cast<int>(message.wParam);
}
