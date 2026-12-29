#pragma once

#include <windows.h>
#include <winhttp.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include "../../ext/json/json.hpp"
#include "OffsetLoader.hpp"
#include "UpdateConfig.hpp"
#include "../features/config/config.h"

namespace OffsetUpdater {

    // No third-party default: when configs/external/config.json leaves
    // offsets_provider_url empty, ProviderUrl() below uses the repo-hosted
    // latest dump (update_config::OffsetsLatestUrl()).
    inline constexpr size_t kMaxResponseBytes = 2 * 1024 * 1024;
    struct Result {
        bool ok = false;
        bool downloaded = false;
        std::string version;
        std::string message;
    };

    inline std::wstring Utf8ToWide(const std::string& value) {
        if (value.empty())
            return {};

        int size = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
        if (size <= 1)
            return {};

        std::wstring out(static_cast<size_t>(size - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, out.data(), size);
        return out;
    }

    inline std::string ErrorText(DWORD code) {
        return "Win32 error " + std::to_string(code);
    }

    struct WinHttpHandle {
        HINTERNET value = nullptr;

        WinHttpHandle() = default;
        explicit WinHttpHandle(HINTERNET handle) : value(handle) {}
        ~WinHttpHandle() {
            if (value)
                WinHttpCloseHandle(value);
        }

        WinHttpHandle(const WinHttpHandle&) = delete;
        WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    };

    inline bool ParseHttpsUrl(const std::string& url, std::wstring& host, std::wstring& path,
                              INTERNET_PORT& port, std::string& error) {
        const std::string prefix = "https://";
        if (url.rfind(prefix, 0) != 0) {
            error = "only https:// URLs are allowed";
            return false;
        }

        std::string rest = url.substr(prefix.size());
        if (rest.empty()) {
            error = "empty URL";
            return false;
        }

        size_t slash = rest.find('/');
        std::string hostPart = (slash == std::string::npos) ? rest : rest.substr(0, slash);
        std::string pathPart = (slash == std::string::npos) ? "/" : rest.substr(slash);

        if (hostPart.empty()) {
            error = "missing host";
            return false;
        }

        port = INTERNET_DEFAULT_HTTPS_PORT;
        size_t colon = hostPart.rfind(':');
        if (colon != std::string::npos) {
            std::string portText = hostPart.substr(colon + 1);
            hostPart = hostPart.substr(0, colon);

            if (hostPart.empty() || portText.empty()) {
                error = "invalid host/port";
                return false;
            }

            int parsed = std::atoi(portText.c_str());
            if (parsed <= 0 || parsed > 65535) {
                error = "invalid port";
                return false;
            }
            port = static_cast<INTERNET_PORT>(parsed);
        }

        host = Utf8ToWide(hostPart);
        path = Utf8ToWide(pathPart);
        if (host.empty() || path.empty()) {
            error = "URL conversion failed";
            return false;
        }

        return true;
    }

    inline bool HttpGet(const std::string& url, std::string& body, std::string& error) {
        body.clear();
        error.clear();

        std::wstring host;
        std::wstring path;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        if (!ParseHttpsUrl(url, host, path, port, error))
            return false;

        WinHttpHandle session(WinHttpOpen(L"NIGHTFALL/1.1 offset-updater",
                                          WINHTTP_ACCESS_TYPE_NO_PROXY,
                                          WINHTTP_NO_PROXY_NAME,
                                          WINHTTP_NO_PROXY_BYPASS,
                                          0));
        if (!session.value) {
            error = "WinHttpOpen failed (" + ErrorText(GetLastError()) + ")";
            return false;
        }
        WinHttpSetTimeouts(session.value, 5000, 5000, 10000, 10000);

        WinHttpHandle connect(WinHttpConnect(session.value, host.c_str(), port, 0));
        if (!connect.value) {
            error = "WinHttpConnect failed (" + ErrorText(GetLastError()) + ")";
            return false;
        }

        WinHttpHandle request(WinHttpOpenRequest(connect.value,
                                                 L"GET",
                                                 path.c_str(),
                                                 nullptr,
                                                 WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                 WINHTTP_FLAG_SECURE));
        if (!request.value) {
            error = "WinHttpOpenRequest failed (" + ErrorText(GetLastError()) + ")";
            return false;
        }

        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY,
                              &redirectPolicy, sizeof(redirectPolicy))) {
            error = "WinHttpSetOption(REDIRECT_POLICY) failed (" + ErrorText(GetLastError()) + ")";
            return false;
        }

        if (!WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            error = "WinHttpSendRequest failed (" + ErrorText(GetLastError()) + ")";
            return false;
        }

        if (!WinHttpReceiveResponse(request.value, nullptr)) {
            error = "WinHttpReceiveResponse failed (" + ErrorText(GetLastError()) + ")";
            return false;
        }

        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        if (!WinHttpQueryHeaders(request.value,
                                 WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX,
                                 &status,
                                 &statusSize,
                                 WINHTTP_NO_HEADER_INDEX)) {
            error = "WinHttpQueryHeaders failed (" + ErrorText(GetLastError()) + ")";
            return false;
        }

        if (status != 200) {
            error = "HTTP " + std::to_string(status);
            return false;
        }

        char buffer[8192];
        for (;;) {
            DWORD read = 0;
            if (!WinHttpReadData(request.value, buffer, sizeof(buffer), &read)) {
                error = "WinHttpReadData failed (" + ErrorText(GetLastError()) + ")";
                return false;
            }

            if (read == 0)
                break;

            if (body.size() + read > kMaxResponseBytes) {
                error = "response is larger than 2 MiB";
                return false;
            }

            body.append(buffer, read);
        }

        if (body.empty()) {
            error = "empty response";
            return false;
        }

        return true;
    }

    inline bool ReadFile(const std::string& path, std::string& content) {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
            return false;

        std::ostringstream buffer;
        buffer << file.rdbuf();
        content = buffer.str();
        return true;
    }

    inline bool WriteAtomic(const std::string& path, const std::string& data, std::string& error) {
        namespace fs = std::filesystem;

        std::string tempPath = path + ".tmp";
        {
            std::ofstream file(tempPath, std::ios::binary | std::ios::trunc);
            if (!file.is_open()) {
                error = "cannot create " + tempPath;
                return false;
            }

            file.write(data.data(), static_cast<std::streamsize>(data.size()));
            file.flush();
            if (!file) {
                error = "cannot write " + tempPath;
                file.close();
                std::error_code ec;
                fs::remove(tempPath, ec);
                return false;
            }
        }

        if (fs::exists(path)) {
            std::error_code ec;
            fs::copy_file(path, path + ".bak", fs::copy_options::overwrite_existing, ec);
        }

        std::wstring wideTemp = Utf8ToWide(tempPath);
        std::wstring widePath = Utf8ToWide(path);
        if (!MoveFileExW(wideTemp.c_str(), widePath.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            error = "cannot replace offsets.json (" + ErrorText(GetLastError()) + ")";
            std::error_code ec;
            fs::remove(tempPath, ec);
            return false;
        }

        return true;
    }

    // Writes to the first writable candidate path (exe dir first, then the
    // per-user fallback). An unsigned exe dropped into a folder that Defender
    // or the ACLs refuse to let it write still keeps working offsets.
    inline bool WriteAtomicAny(const std::vector<std::string>& paths, const std::string& data,
                               std::string& savedPath, std::string& error) {
        namespace fs = std::filesystem;
        error.clear();
        savedPath.clear();

        for (const std::string& candidate : paths) {
            const fs::path parent = fs::path(candidate).parent_path();
            if (!parent.empty()) {
                std::error_code ec;
                fs::create_directories(parent, ec);
            }

            std::string candidateError;
            if (WriteAtomic(candidate, data, candidateError)) {
                savedPath = candidate;
                return true;
            }

            if (error.empty())
                error = candidateError + " (" + candidate + ")";
        }

        return false;
    }

    inline bool GetJsonVersion(const nlohmann::json& json, std::string& version) {
        if (!json.is_object())
            return false;

        if (json.contains("Roblox Version") && json["Roblox Version"].is_string()) {
            version = json["Roblox Version"].get<std::string>();
            return true;
        }

        if (json.contains("ClientVersion") && json["ClientVersion"].is_string()) {
            version = json["ClientVersion"].get<std::string>();
            return true;
        }

        return false;
    }

    inline bool IsNumber(const nlohmann::json& value) {
        return value.is_number_integer() || value.is_number_unsigned();
    }

    inline bool ValidateOffsets(const std::string& content, const std::string& expectedVersion,
                                std::string& version, std::string& error) {
        version.clear();
        error.clear();

        nlohmann::json json;
        try {
            json = nlohmann::json::parse(content);
        }
        catch (const std::exception& e) {
            error = std::string("invalid JSON: ") + e.what();
            return false;
        }

        if (!json.is_object()) {
            error = "root is not an object";
            return false;
        }

        if (!GetJsonVersion(json, version)) {
            error = "missing 'Roblox Version'";
            return false;
        }

        if (!expectedVersion.empty() && version != expectedVersion) {
            error = "provider has " + version + ", running client is " + expectedVersion;
            return false;
        }

        if (!json.contains("Offsets") || !json["Offsets"].is_object()) {
            error = "missing 'Offsets' object";
            return false;
        }

        const auto& offsets = json["Offsets"];

        struct Critical {
            const char* ns;
            const char* key;
            uint64_t min;
            uint64_t max;
        };

        static const Critical critical[] = {
            { "FakeDataModel", "Pointer", 0x100000, 0x20000000 },
            { "VisualEngine", "Pointer", 0x100000, 0x20000000 },
            { "TaskScheduler", "Pointer", 0x100000, 0x20000000 },
            { "FakeDataModel", "RealDataModel", 1, 0x100000 },
            { "DataModel", "Workspace", 1, 0x100000 },
            { "DataModel", "PlaceId", 1, 0x100000 },
            { "DataModel", "GameId", 1, 0x100000 },
            { "DataModel", "JobId", 1, 0x100000 },
            { "DataModel", "ScriptContext", 1, 0x100000 },
            { "DataModel", "PlaceVersion", 1, 0x100000 },
            { "DataModel", "GameLoaded", 1, 0x100000 },
            { "DataModel", "ToRenderView1", 1, 0x100000 },
            { "DataModel", "ToRenderView2", 1, 0x100000 },
            { "DataModel", "ToRenderView3", 1, 0x100000 },
            { "Instance", "Parent", 1, 0x100000 },
            { "Instance", "ChildrenStart", 1, 0x100000 },
            { "Instance", "ChildrenEnd", 1, 0x100000 },
            { "Instance", "ClassDescriptor", 1, 0x100000 },
            { "Instance", "ClassBase", 1, 0x100000 },
            { "Instance", "NameContainer", 1, 0x100000 },
            { "Player", "LocalPlayer", 1, 0x100000 },
            { "Player", "ModelInstance", 1, 0x100000 },
            { "Player", "UserId", 1, 0x100000 },
            { "Workspace", "CurrentCamera", 1, 0x100000 },
            { "Workspace", "World", 1, 0x100000 },
            { "World", "Gravity", 1, 0x100000 },
            { "World", "AirProperties", 1, 0x100000 },
            { "World", "Primitives", 1, 0x100000 },
            { "Camera", "Position", 1, 0x100000 },
            { "Camera", "Rotation", 1, 0x100000 },
            { "Camera", "FieldOfView", 1, 0x100000 },
            { "Camera", "ViewportSize", 1, 0x100000 },
            { "Humanoid", "Health", 1, 0x100000 },
            { "Humanoid", "MaxHealth", 1, 0x100000 },
            { "Humanoid", "Walkspeed", 1, 0x100000 },
            { "BasePart", "Primitive", 1, 0x100000 },
            { "Primitive", "Position", 1, 0x100000 },
            { "Primitive", "Size", 1, 0x100000 },
            { "Primitive", "Owner", 1, 0x100000 },
            { "VisualEngine", "ViewMatrix", 1, 0x100000 },
            { "VisualEngine", "RenderView", 1, 0x100000 },
            { "VisualEngine", "FakeDataModel", 1, 0x100000 },
            { "VisualEngine", "Dimensions", 1, 0x100000 },
            { "RunService", "HeartbeatFPS", 1, 0x100000 },
            { "RunService", "HeartbeatTask", 1, 0x100000 },
            { "RenderJob", "RenderView", 1, 0x100000 },
            { "RenderJob", "RealDataModel", 1, 0x100000 },
            { "RenderJob", "FakeDataModel", 1, 0x100000 },
        };

        for (const auto& entry : critical) {
            if (!offsets.contains(entry.ns) ||
                !offsets[entry.ns].is_object() ||
                !offsets[entry.ns].contains(entry.key) ||
                !IsNumber(offsets[entry.ns][entry.key])) {
                error = std::string("missing or invalid ") + entry.ns + "." + entry.key;
                return false;
            }

            uint64_t value = offsets[entry.ns][entry.key].get<uint64_t>();
            if (value < entry.min || value > entry.max) {
                error = std::string("out-of-range ") + entry.ns + "." + entry.key;
                return false;
            }
        }

        return true;
    }

    inline std::string MakeVersionedUrl(const std::string& baseUrl, const std::string& version) {
        if (version.rfind("version-", 0) != 0)
            return {};

        if (version.find_first_not_of("0123456789abcdefABCDEF", 8) != std::string::npos)
            return {};

        const std::string suffix = "/offsets.json";
        if (baseUrl.size() <= suffix.size())
            return {};

        if (baseUrl.compare(baseUrl.size() - suffix.size(), suffix.size(), suffix) != 0)
            return {};

        return baseUrl.substr(0, baseUrl.size() - suffix.size()) + "/" + version + suffix;
    }

    inline std::string ProviderUrl() {
        return external_config::offsets_provider_url.empty()
            ? update_config::OffsetsLatestUrl()
            : external_config::offsets_provider_url;
    }

    inline std::string ReadCachedVersion(const std::string& path) {
        std::string content;
        if (!ReadFile(path, content) || content.empty())
            return {};

        try {
            nlohmann::json json = nlohmann::json::parse(content);
            std::string version;
            if (GetJsonVersion(json, version))
                return version;
        }
        catch (...) {
        }

        return {};
    }

    // Called while the cheat is starting, after the Roblox process is attached.
    // It only downloads when the cached offsets do not match the running client.
    inline Result EnsureOffsets(const std::string& runningVersion, const std::string& path = "offsets.json") {
        Result result;

        if (!external_config::offsets_auto_update) {
            result.message = "auto-update disabled";
            return result;
        }

        if (runningVersion.empty()) {
            result.message = "could not read the Roblox version; keeping cached offsets";
            return result;
        }

        const std::vector<std::string> candidates = OffsetLoader::CandidatePaths(path);
        std::string cachedPath;
        std::string cachedContent;
        std::string cachedVersion;
        std::string cachedValidatedVersion;
        bool cachedValid = false;

        for (const std::string& candidate : candidates) {
            std::string content;
            if (!ReadFile(candidate, content) || content.empty())
                continue;

            std::string candidateVersion;
            std::string validateError;
            std::string validated;
            if (ValidateOffsets(content, runningVersion, validated, validateError)) {
                cachedPath = candidate;
                cachedContent = std::move(content);
                cachedVersion = validated;
                cachedValidatedVersion = validated;
                cachedValid = true;
                break;
            }

            // Remember the stale version so the log can still say what was cached.
            if (cachedVersion.empty()) {
                std::string anyVersion = ReadCachedVersion(candidate);
                if (!anyVersion.empty())
                    cachedVersion = anyVersion;
            }
        }

        if (cachedValid) {
            // A matching Roblox version string is not enough: an earlier
            // automatic dump may contain the same version but a wrong
            // pointer value. Always compare against the pinned remote
            // dump; only reuse the cache when it is identical (or when
            // the remote check is unavailable).
            const std::string pinnedUrl = MakeVersionedUrl(ProviderUrl(), runningVersion);
            if (!pinnedUrl.empty()) {
                std::string remoteBody;
                std::string remoteError;
                std::string remoteVersion;
                if (HttpGet(pinnedUrl, remoteBody, remoteError) &&
                    ValidateOffsets(remoteBody, runningVersion, remoteVersion, remoteError)) {
                    if (remoteBody == cachedContent) {
                        result.ok = true;
                        result.version = cachedValidatedVersion;
                        result.message = "cached offsets match " + runningVersion;
                        return result;
                    }
                    printf("[offsets] Cached %s dump differs from GitHub; refreshing it.\n",
                           runningVersion.c_str());
                    std::string writeError;
                    std::string savedPath;
                    if (WriteAtomicAny(candidates, remoteBody, savedPath, writeError)) {
                        result.ok = true;
                        result.downloaded = true;
                        result.version = remoteVersion;
                        result.message = "updated offsets to " + remoteVersion;
                        return result;
                    }
                    result.message = "cached offsets differ from GitHub but refresh failed: " + writeError;
                    return result;
                }
            }

            result.ok = true;
            result.version = cachedValidatedVersion;
            result.message = "cached offsets match " + runningVersion;
            return result;
        }

        std::string url = ProviderUrl();
        printf("[offsets] Cached offsets are missing or stale (%s -> %s).\n",
               cachedVersion.empty() ? "none" : cachedVersion.c_str(),
               runningVersion.c_str());
        printf("[offsets] Fetching %s\n", url.c_str());

        std::string body;
        std::string error;
        if (!HttpGet(url, body, error)) {
            result.message = "download failed: " + error + " (using cached/built-in offsets)";
            return result;
        }

        std::string version;
        if (!ValidateOffsets(body, runningVersion, version, error)) {
            std::string versionedUrl = MakeVersionedUrl(url, runningVersion);
            if (versionedUrl.empty()) {
                result.message = "no matching offsets: " + error;
                return result;
            }

            printf("[offsets] Latest file did not match (%s); trying %s\n",
                   error.c_str(), versionedUrl.c_str());

            std::string versionedBody;
            std::string versionedError;
            if (!HttpGet(versionedUrl, versionedBody, versionedError) ||
                !ValidateOffsets(versionedBody, runningVersion, version, versionedError)) {
                result.message = "no matching offsets: " +
                    (versionedError.empty() ? error : versionedError);
                return result;
            }

            body.swap(versionedBody);
        }

        std::string savedPath;
        if (!WriteAtomicAny(candidates, body, savedPath, error)) {
            result.message = "could not save offsets.json: " + error;
            return result;
        }

        result.ok = true;
        result.downloaded = true;
        result.version = version;
        result.message = "updated offsets to " + version;
        if (savedPath != path)
            result.message += " (stored at " + savedPath + ")";
        return result;
    }

    // Used by the --update-offsets command. It does not need a running Roblox
    // client, but still validates the JSON before replacing offsets.json.
    inline Result UpdateLatest(const std::string& expectedVersion = "",
                               const std::string& path = "offsets.json") {
        Result result;
        std::string url = ProviderUrl();

        printf("[offsets] Fetching %s\n", url.c_str());

        std::string body;
        std::string error;
        if (!HttpGet(url, body, error)) {
            result.message = "download failed: " + error;
            return result;
        }

        std::string version;
        if (!ValidateOffsets(body, expectedVersion, version, error)) {
            if (expectedVersion.empty()) {
                result.message = "invalid offsets: " + error;
                return result;
            }

            std::string versionedUrl = MakeVersionedUrl(url, expectedVersion);
            if (versionedUrl.empty()) {
                result.message = "no matching offsets: " + error;
                return result;
            }

            printf("[offsets] Latest file did not match (%s); trying %s\n",
                   error.c_str(), versionedUrl.c_str());

            std::string versionedBody;
            std::string versionedError;
            if (!HttpGet(versionedUrl, versionedBody, versionedError) ||
                !ValidateOffsets(versionedBody, expectedVersion, version, versionedError)) {
                result.message = "no matching offsets: " +
                    (versionedError.empty() ? error : versionedError);
                return result;
            }

            body.swap(versionedBody);
        }

        std::string savedPath;
        if (!WriteAtomicAny(OffsetLoader::CandidatePaths(path), body, savedPath, error)) {
            result.message = "could not save offsets.json: " + error;
            return result;
        }

        result.ok = true;
        result.downloaded = true;
        result.version = version;
        result.message = "updated offsets to " + version;
        if (savedPath != path)
            result.message += " (stored at " + savedPath + ")";
        return result;
    }

} // namespace OffsetUpdater
