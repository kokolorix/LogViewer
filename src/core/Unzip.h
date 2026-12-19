/**
 * @file Unzip.h
 * @brief Reads the files of a ZIP archive held in memory, for the update.
 *
 * The release assets on GitHub are ZIP files with one folder per platform
 * (@c x64/LogViewer.exe, @c x64/LogViewer.pdb, @c x64/LogViewer.version.json).
 * Windows has no public API for raw deflate, and the shell's ZIP folder is a
 * COM object with UI, so this is a small reader of its own: the central
 * directory, the entries stored (method 0) or deflated (method 8), and the
 * CRC-32 of every extracted file. No ZIP64, no encryption, no multi-disk
 * archives - none of them occurs in a release asset.
 *
 * Like Json.h free of Windows dependencies, so it can be tested in isolation.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lv::zip {

/// One file of the archive, as the central directory describes it.
struct Entry {
    std::string   name;              ///< Path in the archive, UTF-8, always with @c '/'.
    std::uint16_t method = 0;        ///< 0 = stored, 8 = deflated.
    std::uint32_t crc = 0;           ///< CRC-32 of the extracted file.
    std::uint64_t packedSize = 0;    ///< Size in the archive.
    std::uint64_t size = 0;          ///< Size of the extracted file.
    std::uint64_t headerOffset = 0;  ///< Offset of the local header.

    /// @return @c true for a folder entry (name ends in @c '/').
    bool isFolder() const { return !name.empty() && name.back() == '/'; }
};

/**
 * @brief A ZIP archive in memory.
 *
 * Keeps only a view on the data: it must outlive the archive.
 */
class Archive {
public:
    /**
     * @brief Reads the central directory.
     * @param data  The whole archive.
     * @param error Why it failed.
     * @return @c false if @p data is no readable ZIP archive.
     */
    bool Open(std::string_view data, std::wstring& error);

    /// @return The entries in archive order.
    const std::vector<Entry>& entries() const { return entries_; }

    /**
     * @brief Looks up an entry, case-insensitively for ASCII letters.
     * @param name Path in the archive, with @c '/' or @c '\\'.
     * @return The entry, or @c nullptr.
     */
    const Entry* Find(std::string_view name) const;

    /**
     * @brief Extracts one entry and checks its size and CRC-32.
     * @param entry An entry of this archive.
     * @param out   The extracted file.
     * @param error Why it failed.
     * @return @c false on a damaged entry or an unsupported method.
     */
    bool Extract(const Entry& entry, std::string& out, std::wstring& error) const;

private:
    std::string_view   data_;
    std::vector<Entry> entries_;
};

/**
 * @brief Decompresses raw deflate data (RFC 1951, no zlib or gzip header).
 * @param in       The compressed data.
 * @param out      The result; appended to.
 * @param maxSize  Upper limit for @p out; more is an error.
 * @return @c false on damaged data or if the result exceeds @p maxSize.
 */
bool Inflate(std::string_view in, std::string& out, std::size_t maxSize);

/**
 * @brief CRC-32 as ZIP uses it (polynomial 0xEDB88320).
 * @param data The bytes.
 * @return The checksum.
 */
std::uint32_t Crc32(std::string_view data);

}  // namespace lv::zip
