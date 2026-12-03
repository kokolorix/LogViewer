#pragma once
// Generische Anmeldeinformationen in der Windows-Anmeldeinformationsverwaltung
// (Credential Manager) des angemeldeten Benutzers, pro Rechner. Uebernommen aus
// ClipWatch; dort liegt so auch die Update-Quelle (ein pCloud-Link ist ein
// Geheimnis und gehoert nicht in die Registry-Einstellungen).

#include <optional>
#include <string>

namespace lvw::credentials {

// Wert der Anmeldeinformation target, std::nullopt wenn es sie nicht gibt.
std::optional<std::wstring> read(const wchar_t* target);

// Speichert value; ein leerer Wert loescht die Anmeldeinformation.
bool write(const wchar_t* target, const std::wstring& value);

} // namespace lvw::credentials
