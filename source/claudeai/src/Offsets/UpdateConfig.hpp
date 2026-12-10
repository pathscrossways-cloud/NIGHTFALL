#pragma once
// -----------------------------------------------------------------------------
//  Single source of truth for every update endpoint.
//
//  Set kRepoOwner / kRepoName to your GitHub repository. Everything else
//  (manifest URL, offsets URL, release asset URL) is derived from it, so there
//  is only one place to edit. `tools/configure.ps1` can rewrite these for you.
// -----------------------------------------------------------------------------

#include <string>

namespace update_config
{
    // --- EDIT THESE TWO ---
    inline constexpr const char* kRepoOwner  = "pathscrossways-cloud";
    inline constexpr const char* kRepoName   = "nightfall";
    // ----------------------

    inline constexpr const char* kRepoBranch = "main";
    inline constexpr const char* kAssetName  = "NIGHTFALL.exe";

    // Bumped by tools/release.ps1 (and by CI) on every release. The running
    // build compares this against version.json["latest"] to decide whether it
    // should replace itself.
    inline constexpr const char* kAppVersion = "1.7.3";

    inline std::string RawBase()
    {
        return std::string("https://raw.githubusercontent.com/") +
               kRepoOwner + "/" + kRepoName + "/" + kRepoBranch;
    }

    inline std::string ManifestUrl()
    {
        return RawBase() + "/version.json";
    }

    inline std::string OffsetsLatestUrl()
    {
        return RawBase() + "/offsets.json";
    }

    // Pinned per-client offsets: <base>/version-<hash>/offsets.json
    inline std::string OffsetsVersionedUrl(const std::string& version)
    {
        return RawBase() + "/" + version + "/offsets.json";
    }

    inline std::string ReleaseAssetUrl()
    {
        return std::string("https://github.com/") + kRepoOwner + "/" + kRepoName +
               "/releases/latest/download/" + kAssetName;
    }
}
