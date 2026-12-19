/**
 * @file GitHubRelease.cpp
 * @brief Version comparison and the answer of GitHub's releases/latest.
 */

#include "GitHubRelease.h"

#include "Json.h"

#include <cstdlib>

namespace lv::github {
namespace {

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lowered(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = lowerAscii(c);
    return out;
}

bool endsWithNoCase(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && lowered(text.substr(text.size() - suffix.size())) == lowered(suffix);
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

} // namespace

int compareVersions(std::string_view a, std::string_view b) {
    std::size_t ia = 0;
    std::size_t ib = 0;
    // One field of a side: its number, then past the dot; anything else ends that side
    auto field = [](std::string_view s, std::size_t& i) -> unsigned long long {
        unsigned long long value = 0;
        if (i >= s.size() || !isDigit(s[i])) {
            i = s.size();
            return 0;
        }
        while (i < s.size() && isDigit(s[i])) value = value * 10 + static_cast<unsigned>(s[i++] - '0');
        if (i < s.size() && s[i] == '.') ++i;
        else i = s.size();
        return value;
    };
    while (ia < a.size() || ib < b.size()) {
        const auto va = field(a, ia);
        const auto vb = field(b, ib);
        if (va != vb) return va < vb ? -1 : 1;
    }
    return 0;
}

std::string versionFromTag(std::string_view tag) {
    std::size_t start = 0;
    while (start < tag.size() && !isDigit(tag[start])) ++start;
    if (start == tag.size()) return {};
    std::size_t end = start;
    while (end < tag.size() && (isDigit(tag[end]) || tag[end] == '.')) ++end;
    std::string version(tag.substr(start, end - start));
    while (!version.empty() && version.back() == '.') version.pop_back();
    return version;
}

bool parseLatestRelease(std::string_view json, std::string_view platform, Release& release, std::string& error) {
    std::string parseError;
    const auto root = lv::json::parse(json, &parseError);
    if (!root || !root->isObject()) {
        error = "GitHub's answer is no valid JSON" + (parseError.empty() ? std::string() : ": " + parseError);
        return false;
    }
    release = Release{};
    release.tag = root->getString("tag_name");
    release.page = root->getString("html_url");
    release.published = root->getString("published_at").substr(0, 10);
    release.version = versionFromTag(release.tag);
    if (release.version.empty()) release.version = versionFromTag(root->getString("name"));
    if (release.version.empty()) {
        error = "The latest release (" + release.tag + ") has no version in its tag.";
        return false;
    }

    // LogViewer.Version.1.0.0.240.x64.zip; failing that, any ZIP that names the platform
    const lv::json::Value* assets = root->find("assets");
    const lv::json::Value* chosen = nullptr;
    if (assets && assets->isArray()) {
        const std::string suffix = "." + std::string(platform) + ".zip";
        for (std::size_t i = 0; i < assets->size() && !chosen; ++i)
            if (endsWithNoCase(assets->at(i)->getString("name"), suffix)) chosen = assets->at(i);
        const std::string lowerPlatform = lowered(platform);
        for (std::size_t i = 0; i < assets->size() && !chosen; ++i) {
            const std::string name = assets->at(i)->getString("name");
            if (endsWithNoCase(name, ".zip") && lowered(name).find(lowerPlatform) != std::string::npos)
                chosen = assets->at(i);
        }
    }
    if (chosen) {
        release.assetName = chosen->getString("name");
        release.assetUrl = chosen->getString("browser_download_url");
        const double size = chosen->getNumber("size", 0);
        release.assetSize = size > 0 ? static_cast<std::uint64_t>(size) : 0;
        const std::string digest = chosen->getString("digest");
        if (digest.size() > 7 && lowered(digest.substr(0, 7)) == "sha256:") release.assetSha256 = lowered(digest.substr(7));
    }
    return true;
}

} // namespace lv::github
