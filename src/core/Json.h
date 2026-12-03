#pragma once
// Kleiner JSON-Leser (DOM) fuer den Update-Mechanismus: die Versionsmarke
// LogViewer.version.json und die Antworten der pCloud-API.
//
// Nur Lesen; Zahlen als double, Strings als UTF-8. Ungueltiges JSON liefert
// std::nullopt und eine Fehlermeldung mit der Byte-Position.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lv::json {

class Value {
public:
    enum class Type { Null, Boolean, Number, String, Array, Object };

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isObject() const { return type_ == Type::Object; }
    bool isArray() const { return type_ == Type::Array; }

    bool boolean() const { return boolean_; }
    double number() const { return number_; }
    const std::string& string() const { return string_; }

    // Array: Elemente; Objekt: Anzahl Schluessel
    std::size_t size() const { return items_.size(); }
    const Value* at(std::size_t i) const { return i < items_.size() ? &items_[i] : nullptr; }
    // Objekt: Wert zu einem Schluessel (der erste bei Duplikaten), sonst nullptr
    const Value* find(std::string_view key) const;
    const std::string& keyAt(std::size_t i) const { return keys_[i]; }

    // Punkt-Pfad durch Objekte und Arrays, z.B. "metadata.contents.0.name"
    const Value* path(std::string_view dotted) const;
    std::string getString(std::string_view dotted, std::string fallback = {}) const;
    double getNumber(std::string_view dotted, double fallback = 0) const;
    bool getBool(std::string_view dotted, bool fallback = false) const;

private:
    friend class Parser;
    Type type_ = Type::Null;
    bool boolean_ = false;
    double number_ = 0;
    std::string string_;
    std::vector<std::string> keys_;   // nur Objekte, parallel zu items_
    std::vector<Value> items_;
};

std::optional<Value> parse(std::string_view text, std::string* error = nullptr);

} // namespace lv::json
