/**
 * @file Json.cpp
 * @brief JSON parser and path access.
 */

#include "Json.h"

#include <charconv>
#include <cstdint>

namespace lv::json {

const Value* Value::find(std::string_view key) const {
    if (type_ != Type::Object) return nullptr;
    for (std::size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key) return &items_[i];
    return nullptr;
}

const Value* Value::path(std::string_view dotted) const {
    const Value* v = this;
    while (v && !dotted.empty()) {
        std::size_t dot = dotted.find('.');
        std::string_view part = dotted.substr(0, dot);
        dotted = dot == std::string_view::npos ? std::string_view{} : dotted.substr(dot + 1);
        if (v->isArray()) {
            std::size_t index = 0;
            auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), index);
            if (ec != std::errc{} || end != part.data() + part.size()) return nullptr;
            v = v->at(index);
        } else {
            v = v->find(part);
        }
    }
    return v;
}

std::string Value::getString(std::string_view dotted, std::string fallback) const {
    const Value* v = path(dotted);
    return v && v->type_ == Type::String ? v->string_ : fallback;
}

double Value::getNumber(std::string_view dotted, double fallback) const {
    const Value* v = path(dotted);
    return v && v->type_ == Type::Number ? v->number_ : fallback;
}

bool Value::getBool(std::string_view dotted, bool fallback) const {
    const Value* v = path(dotted);
    return v && v->type_ == Type::Boolean ? v->boolean_ : fallback;
}

/// Recursive descent parser behind json::parse(); stops at the first error.
class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    std::optional<Value> run(std::string* error) {
        Value v;
        skipSpace();
        bool ok = value(v, 0);
        if (ok) {
            skipSpace();
            if (pos_ != text_.size()) ok = fail("unexpected data after the value");
        }
        if (!ok) {
            if (error) *error = error_ + " at byte " + std::to_string(pos_);
            return std::nullopt;
        }
        return v;
    }

private:
    /// Limit for nested arrays/objects, so untrusted input cannot overflow the stack.
    static constexpr int kMaxDepth = 64;

    bool fail(const char* what) {
        if (error_.empty()) error_ = what;
        return false;
    }
    void skipSpace() {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\r' || text_[pos_] == '\n'))
            ++pos_;
    }
    bool literal(std::string_view word) {
        if (text_.substr(pos_, word.size()) != word) return fail("invalid literal");
        pos_ += word.size();
        return true;
    }

    bool value(Value& v, int depth) {
        if (depth > kMaxDepth) return fail("nested too deeply");
        if (pos_ >= text_.size()) return fail("unexpected end");
        switch (text_[pos_]) {
        case '{': return object(v, depth);
        case '[': return array(v, depth);
        case '"': v.type_ = Value::Type::String; return string(v.string_);
        case 't': v.type_ = Value::Type::Boolean; v.boolean_ = true; return literal("true");
        case 'f': v.type_ = Value::Type::Boolean; v.boolean_ = false; return literal("false");
        case 'n': v.type_ = Value::Type::Null; return literal("null");
        default: return number(v);
        }
    }

    bool object(Value& v, int depth) {
        v.type_ = Value::Type::Object;
        ++pos_; // {
        skipSpace();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            skipSpace();
            if (pos_ >= text_.size() || text_[pos_] != '"') return fail("expected a key");
            std::string key;
            if (!string(key)) return false;
            skipSpace();
            if (pos_ >= text_.size() || text_[pos_] != ':') return fail("expected ':'");
            ++pos_;
            skipSpace();
            Value item;
            if (!value(item, depth + 1)) return false;
            v.keys_.push_back(std::move(key));
            v.items_.push_back(std::move(item));
            skipSpace();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    bool array(Value& v, int depth) {
        v.type_ = Value::Type::Array;
        ++pos_; // [
        skipSpace();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            skipSpace();
            Value item;
            if (!value(item, depth + 1)) return false;
            v.items_.push_back(std::move(item));
            skipSpace();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool hex4(std::uint32_t& out) {
        if (pos_ + 4 > text_.size()) return fail("truncated \\u escape");
        out = 0;
        for (int i = 0; i < 4; ++i) {
            char c = text_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return fail("invalid \\u escape");
        }
        return true;
    }

    static void appendUtf8(std::string& s, std::uint32_t cp) {
        if (cp < 0x80) {
            s += static_cast<char>(cp);
        } else if (cp < 0x800) {
            s += static_cast<char>(0xC0 | (cp >> 6));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool string(std::string& out) {
        ++pos_; // "
        for (;;) {
            if (pos_ >= text_.size()) return fail("unterminated string");
            char c = text_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return fail("control character in string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= text_.size()) return fail("unterminated string");
            switch (char e = text_[pos_++]) {
            case '"': case '\\': case '/': out += e; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    std::uint32_t low = 0;
                    if (text_.substr(pos_, 2) == "\\u") {
                        pos_ += 2;
                        if (!hex4(low)) return false;
                    }
                    if (low >= 0xDC00 && low <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    else cp = 0xFFFD;
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                appendUtf8(out, cp);
                break;
            }
            default: return fail("invalid escape");
            }
        }
    }

    bool number(Value& v) {
        std::size_t start = pos_;
        if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
        auto digits = [&] {
            std::size_t from = pos_;
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
            return pos_ > from;
        };
        if (!digits()) return fail("invalid value");
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            if (!digits()) return fail("invalid number");
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
            if (!digits()) return fail("invalid number");
        }
        double d = 0;
        auto [end, ec] = std::from_chars(text_.data() + start, text_.data() + pos_, d);
        if (ec == std::errc::invalid_argument || end != text_.data() + pos_) return fail("invalid number");
        v.type_ = Value::Type::Number;
        v.number_ = d;
        return true;
    }

    std::string_view text_;
    std::size_t pos_ = 0;
    std::string error_;
};

std::optional<Value> parse(std::string_view text, std::string* error) {
    // Skip a UTF-8 BOM (PowerShell 5.1 likes to write one)
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    return Parser(text).run(error);
}

} // namespace lv::json
