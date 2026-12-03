/**
 * @file Credentials.h
 * @brief Generic credentials in the Windows Credential Manager of the current user, per machine.
 *
 * Taken over from ClipWatch, where the update source is stored the same
 * way: a pCloud link is a secret (whoever has it can read the folder) and
 * does not belong into the registry settings, which end up in exports and
 * backups.
 */

#pragma once

#include <optional>
#include <string>

/// Access to the Windows Credential Manager.
namespace lvw::credentials {

/// @brief Value of the credential @p target, @c std::nullopt if there is none.
std::optional<std::wstring> read(const wchar_t* target);

/// @brief Stores @p value; an empty value deletes the credential.
bool write(const wchar_t* target, const std::wstring& value);

} // namespace lvw::credentials
