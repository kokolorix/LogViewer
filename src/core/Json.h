/**
 * @file Json.h
 * @brief Small JSON reader (DOM) for the update mechanism.
 *
 * Reads the version stamp LogViewer.version.json and the answers of the
 * pCloud API (see Updater.h). Both are a few hundred bytes, so a simple DOM
 * is enough, and a library such as nlohmann/json is not worth the dependency
 * for that; the same reasoning as in ClipWatch.
 *
 * Read only; numbers as @c double, strings as UTF-8. Invalid JSON yields
 * @c std::nullopt and an error message with the byte position. The nesting
 * depth is limited, so a hostile answer from the network cannot overflow the
 * stack.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Minimal JSON reader.
namespace lv::json {

/**
 * @brief A JSON value of any type.
 *
 * One class for all types instead of a @c std::variant: the callers only
 * read a few known paths, and getString() / getNumber() / getBool() with a
 * fallback make a missing or mistyped value a non-event instead of an
 * exception.
 */
class Value {
public:
    /// @brief JSON type of a value.
    enum class Type { Null, Boolean, Number, String, Array, Object };

    Type type() const { return type_; }                          ///< The type.
    bool isNull() const { return type_ == Type::Null; }          ///< @c null?
    bool isObject() const { return type_ == Type::Object; }      ///< Object?
    bool isArray() const { return type_ == Type::Array; }        ///< Array?

    bool boolean() const { return boolean_; }                    ///< Value of a Boolean.
    double number() const { return number_; }                    ///< Value of a Number.
    const std::string& string() const { return string_; }        ///< Value of a String (UTF-8).

    /// @brief Array: number of elements; object: number of keys.
    std::size_t size() const { return items_.size(); }
    /// @brief Element or member @p i, or @c nullptr if out of range.
    const Value* at(std::size_t i) const { return i < items_.size() ? &items_[i] : nullptr; }
    /// @brief Object: value of a key (the first one for duplicates), otherwise @c nullptr.
    const Value* find(std::string_view key) const;
    /// @brief Object: key of member @p i.
    const std::string& keyAt(std::size_t i) const { return keys_[i]; }

    /**
     * @brief Dotted path through objects and arrays, e.g. "metadata.contents.0.name".
     *
     * A number addresses an array element.
     * @return The value, or @c nullptr if any step is missing.
     */
    const Value* path(std::string_view dotted) const;
    /// @brief String at @p dotted, or @p fallback if missing or not a string.
    std::string getString(std::string_view dotted, std::string fallback = {}) const;
    /// @brief Number at @p dotted, or @p fallback if missing or not a number.
    double getNumber(std::string_view dotted, double fallback = 0) const;
    /// @brief Boolean at @p dotted, or @p fallback if missing or not a Boolean.
    bool getBool(std::string_view dotted, bool fallback = false) const;

private:
    friend class Parser;
    Type type_ = Type::Null;
    bool boolean_ = false;
    double number_ = 0;
    std::string string_;
    std::vector<std::string> keys_;   ///< Objects only, parallel to #items_ (keeps the order of the text).
    std::vector<Value> items_;
};

/**
 * @brief Parses a JSON text.
 *
 * A UTF-8 BOM is skipped (PowerShell 5.1 likes to write one).
 * @param text  The text.
 * @param error Receives "what at byte N" on failure; may be @c nullptr.
 * @return The value, or @c std::nullopt if the text is not valid JSON.
 */
std::optional<Value> parse(std::string_view text, std::string* error = nullptr);

} // namespace lv::json
