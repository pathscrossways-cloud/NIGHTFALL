#pragma once
// -----------------------------------------------------------------------------
//  Self-update.
//
//  On every start (unless --no-update is passed) the binary fetches
//  version.json from the repository, compares it against kAppVersion, and, if a
//  newer build exists, downloads the fresh NIGHTFALL.exe from the latest GitHub
//  release and hot-swaps itself through a tiny batch script, then relaunches.
//
//  This solves the "the game updated, so the cheat must update" problem on the
//  code side. The offset side is handled separately by OffsetUpdater, which
//  pulls matching offsets.json for the detected Roblox client version.
// -----------------------------------------------------------------------------

#include <windows.h>
#include <winhttp.h>
#include <string>
#include <fstream>
#include <sstream>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include "../../ext/json/json.hpp"
#include "UpdateConfig.hpp"

#pragma comment(lib, "winhttp.lib")

namespace self_update
{
    struct handle
    {
        HINTERNET v = nullptr;
        handle() = default;
        explicit handle(HINTERNET h) : v(h) {}
        ~handle() { if (v) WinHttpCloseHandle(v); }
        handle(const handle&) = delete;
        handle& operator=(const handle&) = delete;
    };

    inline std::wstring Widen(const std::string& s)
    {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        if (n <= 1) return {};
        std::wstring out(static_cast<size_t>(n - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
        return out;
    }

    inline bool ParseHttps(const std::string& url, std::wstring& host, std::wstring& path, INTERNET_PORT& port)
    {
        const std::string prefix = "https://";
        if (url.rfind(prefix, 0) != 0) return false;

        std::string rest = url.substr(prefix.size());
        size_t slash = rest.find('/');
        std::string hostPart = (slash == std::string::npos) ? rest : rest.substr(0, slash);
        std::string pathPart = (slash == std::string::npos) ? "/" : rest.substr(slash);
        if (hostPart.empty()) return false;

        port = INTERNET_DEFAULT_HTTPS_PORT;
        size_t colon = hostPart.rfind(':');
        if (colon != std::string::npos)
        {
            int p = std::atoi(hostPart.substr(colon + 1).c_str());
            if (p <= 0 || p > 65535) return false;
            port = static_cast<INTERNET_PORT>(p);
            hostPart = hostPart.substr(0, colon);
        }

        host = Widen(hostPart);
        path = Widen(pathPart);
        return !host.empty() && !path.empty();
    }

    // Follows redirects (needed for github.com/releases/.../download -> CDN).
    inline bool HttpGet(const std::string& url, std::string& body, std::string& error)
    {
        body.clear();
        std::wstring host, path;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        if (!ParseHttps(url, host, path, port)) { error = "bad url"; return false; }

        handle session(WinHttpOpen(L"NIGHTFALL-updater/1.0",
                                   WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session.v) { error = "WinHttpOpen failed"; return false; }
        WinHttpSetTimeouts(session.v, 5000, 5000, 15000, 15000);

        handle conn(WinHttpConnect(session.v, host.c_str(), port, 0));
        if (!conn.v) { error = "connect failed"; return false; }

        handle req(WinHttpOpenRequest(conn.v, L"GET", path.c_str(), nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE));
        if (!req.v) { error = "open request failed"; return false; }

        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(req.v, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));

        if (!WinHttpSendRequest(req.v, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(req.v, nullptr))
        {
            error = "request failed (" + std::to_string(GetLastError()) + ")";
            return false;
        }

        DWORD status = 0, slen = sizeof(status);
        WinHttpQueryHeaders(req.v, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
        if (status != 200) { error = "HTTP " + std::to_string(status); return false; }

        char buf[16384];
        for (;;)
        {
            DWORD got = 0;
            if (!WinHttpReadData(req.v, buf, sizeof(buf), &got)) { error = "read failed"; return false; }
            if (got == 0) break;
            body.append(buf, got);
            if (body.size() > (256ull * 1024ull * 1024ull)) { error = "oversized response"; return false; }
        }

        if (body.empty()) { error = "empty response"; return false; }
        return true;
    }

    struct manifest
    {
        bool ok = false;
        std::string latest;
        std::string asset;
        std::string notes;
    };

    inline manifest FetchManifest()
    {
        manifest m;
        std::string body, err;
        if (!HttpGet(update_config::ManifestUrl(), body, err))
        {
            std::printf("[update] manifest unavailable (%s)\n", err.c_str());
            return m;
        }

        try
        {
            auto j = nlohmann::json::parse(body);
            m.latest = j.value("latest", std::string{});
            m.asset  = j.value("asset",  std::string{});
            m.notes  = j.value("notes",  std::string{});
            m.ok = !m.latest.empty();
        }
        catch (const std::exception& e)
        {
            std::printf("[update] manifest parse error: %s\n", e.what());
        }
        return m;
    }

    inline std::vector<int> ParseVersion(const std::string& raw)
    {
        std::vector<int> out;
        std::string s = raw;
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(s.begin());

        std::string cur;
        for (size_t i = 0; i <= s.size(); ++i)
        {
            if (i == s.size() || s[i] == '.' || s[i] == '-' || s[i] == '+')
            {
                if (!cur.empty()) { out.push_back(std::atoi(cur.c_str())); cur.clear(); }
                if (i < s.size() && (s[i] == '-' || s[i] == '+')) break;
            }
            else if (s[i] >= '0' && s[i] <= '9') cur.push_back(s[i]);
            else break;
        }
        return out;
    }

    // Returns >0 if a is newer than b.
    inline int CompareVersion(const std::string& a, const std::string& b)
    {
        auto av = ParseVersion(a);
        auto bv = ParseVersion(b);
        const size_t n = (av.size() > bv.size()) ? av.size() : bv.size();
        for (size_t i = 0; i < n; ++i)
        {
            int x = (i < av.size()) ? av[i] : 0;
            int y = (i < bv.size()) ? bv[i] : 0;
            if (x != y) return (x > y) ? 1 : -1;
        }
        return 0;
    }

    inline bool LooksLikeExe(const std::string& data)
    {
        return data.size() > 512 * 1024 && data.size() >= 2 &&
               static_cast<unsigned char>(data[0]) == 'M' &&
               static_cast<unsigned char>(data[1]) == 'Z';
    }

    inline std::filesystem::path ExeDir()
    {
        wchar_t p[MAX_PATH]{};
        DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return std::filesystem::current_path();
        return std::filesystem::path(p).parent_path();
    }

    inline std::string ExeName()
    {
        wchar_t p[MAX_PATH]{};
        DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return "NIGHTFALL.exe";
        return std::filesystem::path(p).filename().string();
    }

    inline bool ScheduleSwap(const std::filesystem::path& dir, const std::string& current, const std::string& updated)
    {
        // A detached cmd waits for this process to release the exe, swaps in the
        // fresh build and restarts it. Loop on the move until it succeeds.
        const std::string bat =
            "@echo off\r\n"
            "set \"DIR=%~dp0\"\r\n"
            ":nf_wait\r\n"
            "ping 127.0.0.1 -n 2 >nul\r\n"
            "move /y \"%DIR%" + updated + "\" \"%DIR%" + current + "\" >nul 2>&1\r\n"
            "if errorlevel 1 goto nf_wait\r\n"
            "start \"\" \"%DIR%" + current + "\"\r\n"
            "del \"%~f0\"\r\n";

        const std::filesystem::path batPath = dir / "_nightfall_update.bat";
        {
            std::ofstream f(batPath, std::ios::binary | std::ios::trunc);
            if (!f.is_open()) return false;
            f.write(bat.data(), static_cast<std::streamsize>(bat.size()));
        }

        std::wstring cmd = L"cmd.exe /c \"" + batPath.wstring() + L"\"";
        std::wstring work = dir.wstring();

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        BOOL created = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                      CREATE_NO_WINDOW, nullptr, work.c_str(), &si, &pi);
        if (!created) return false;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }

    // Returns true when the caller should terminate (an update is being applied).
    // Returns false to continue starting normally.
    inline bool Run(bool skip, bool check_only = false)
    {
        if (skip) return false;

        std::printf("[update] checking %s\n", update_config::ManifestUrl().c_str());
        manifest m = FetchManifest();
        if (!m.ok) return false;

        const int cmp = CompareVersion(m.latest, update_config::kAppVersion);
        if (cmp <= 0)
        {
            std::printf("[update] up to date (local %s, remote %s)\n",
                        update_config::kAppVersion, m.latest.c_str());
            return false;
        }

        std::printf("[update] newer build available: %s -> %s\n",
                    update_config::kAppVersion, m.latest.c_str());
        if (!m.notes.empty()) std::printf("[update] %s\n", m.notes.c_str());
        if (check_only) return false;

        const std::string url = m.asset.empty() ? update_config::ReleaseAssetUrl() : m.asset;

        std::string data, err;
        std::printf("[update] downloading %s\n", url.c_str());
        if (!HttpGet(url, data, err))
        {
            std::printf("[update] download failed: %s (continuing on current build)\n", err.c_str());
            return false;
        }

        if (!LooksLikeExe(data))
        {
            std::printf("[update] downloaded file does not look like an executable; aborting update\n");
            return false;
        }

        const auto dir = ExeDir();
        const std::string current = ExeName();
        const std::string updated = current + ".new";

        {
            std::ofstream f(dir / updated, std::ios::binary | std::ios::trunc);
            if (!f.is_open())
            {
                std::printf("[update] cannot write %s; aborting\n", updated.c_str());
                return false;
            }
            f.write(data.data(), static_cast<std::streamsize>(data.size()));
        }

        if (!ScheduleSwap(dir, current, updated))
        {
            std::printf("[update] could not schedule swap; aborting\n");
            return false;
        }

        std::printf("[update] restarting on %s\n", m.latest.c_str());
        return true;
    }
}
