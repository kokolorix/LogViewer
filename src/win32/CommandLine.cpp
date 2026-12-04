/**
 * @file CommandLine.cpp
 * @brief Parsing and canonical form of the command line, see CommandLine.h.
 */

#include "CommandLine.h"

#include "Util.h"

#include <algorithm>
#include <system_error>

namespace lvw {

namespace {

/// @brief @p p made absolute against the current directory; unchanged if that fails.
std::filesystem::path absolutePath(const std::wstring& p) {
    std::error_code ec;
    std::filesystem::path abs = std::filesystem::absolute(std::filesystem::path(p), ec);
    return ec ? std::filesystem::path(p) : abs.lexically_normal();
}

} // namespace

CommandLine parseCommandLine(const std::vector<std::wstring>& args) {
    CommandLine cl;
    std::vector<std::size_t> plain; // indices in cl.logs that come from single file arguments
    bool merge = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        if ((a == L"-e" || a == L"--encoding") && i + 1 < args.size()) {
            lv::Encoding e;
            if (lv::parseEncodingName(narrow(args[++i]), e)) cl.forced = e;
            continue;
        }
        if (a == L"-m" || a == L"--merge") {
            merge = true;
            continue;
        }
        if (a == L"-n" || a == L"--new") {
            cl.newInstance = true;
            continue;
        }
        if (a == L"--log" && i + 1 < args.size()) {
            // | is not allowed in file names, so it can separate them
            std::vector<std::filesystem::path> group;
            const std::wstring& list = args[++i];
            for (std::size_t from = 0; from <= list.size();) {
                std::size_t bar = std::min(list.find(L'|', from), list.size());
                if (bar > from) group.push_back(absolutePath(list.substr(from, bar - from)));
                from = bar + 1;
            }
            if (!group.empty()) cl.logs.push_back(std::move(group));
            continue;
        }
        if (a.empty()) continue;
        plain.push_back(cl.logs.size());
        cl.logs.push_back({absolutePath(a)});
    }
    // -m: merge all single files into one log (at the position of the first)
    if (merge && plain.size() > 1) {
        auto& target = cl.logs[plain.front()];
        for (std::size_t k = 1; k < plain.size(); ++k) target.push_back(std::move(cl.logs[plain[k]].front()));
        for (std::size_t k = plain.size() - 1; k >= 1; --k)
            cl.logs.erase(cl.logs.begin() + static_cast<std::ptrdiff_t>(plain[k]));
    }
    return cl;
}

std::wstring encodingArgument(lv::Encoding e) {
    switch (e) {
    case lv::Encoding::Cp1252: return L"cp1252";
    case lv::Encoding::Utf16LE: return L"utf-16le";
    case lv::Encoding::Utf16BE: return L"utf-16be";
    default: return L"utf-8";
    }
}

std::vector<std::wstring> toArguments(const CommandLine& cl) {
    std::vector<std::wstring> args;
    if (cl.forced) {
        args.push_back(L"-e");
        args.push_back(encodingArgument(*cl.forced));
    }
    for (const auto& group : cl.logs) {
        std::wstring joined;
        for (const auto& f : group) joined += (joined.empty() ? L"" : L"|") + f.wstring();
        args.push_back(L"--log");
        args.push_back(std::move(joined));
    }
    return args;
}

} // namespace lvw
