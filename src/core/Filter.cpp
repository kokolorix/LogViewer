/**
 * @file Filter.cpp
 * @brief Filter nodes: text form (writer and parser), display text, tree operations.
 */

#include "Filter.h"

#include <algorithm>
#include <cctype>

namespace lv {

FilterNode FilterNode::text(std::string pattern, bool regex, bool negate) {
    FilterNode n;
    n.kind = Kind::Text;
    n.pattern = std::move(pattern);
    n.regex = regex;
    n.negate = negate;
    return n;
}

FilterNode FilterNode::valuesIn(FilterColumn c, std::set<std::string> values, bool negate) {
    FilterNode n;
    n.kind = Kind::Values;
    n.column = c;
    n.values = std::move(values);
    n.negate = negate;
    return n;
}

FilterNode FilterNode::group(Combine op, std::vector<FilterNode> children, bool negate) {
    FilterNode n;
    n.kind = Kind::Group;
    n.op = op;
    n.children = std::move(children);
    n.negate = negate;
    return n;
}

std::string_view combineName(Combine op) { return op == Combine::And ? "AND" : "OR"; }

std::string_view filterColumnKey(FilterColumn c) {
    switch (c) {
    case FilterColumn::Level:    return "level";
    case FilterColumn::Process:  return "process";
    case FilterColumn::Thread:   return "thread";
    case FilterColumn::Function: return "function";
    case FilterColumn::Source:   return "file";
    case FilterColumn::Status:   return "status";
    case FilterColumn::Method:   return "method";
    default:                     return "";
    }
}

std::optional<FilterColumn> parseFilterColumnKey(std::string_view s) {
    for (std::size_t i = 0; i < kFilterColumnCount; ++i)
        if (filterColumnKey(static_cast<FilterColumn>(i)) == s) return static_cast<FilterColumn>(i);
    return std::nullopt;
}

namespace {

/// Column name for describe().
std::string_view columnLabel(FilterColumn c) {
    switch (c) {
    case FilterColumn::Level:    return "Level";
    case FilterColumn::Process:  return "Process";
    case FilterColumn::Thread:   return "Thread";
    case FilterColumn::Function: return "Function";
    case FilterColumn::Source:   return "File";
    case FilterColumn::Status:   return "Status";
    case FilterColumn::Method:   return "Method";
    default:                     return "?";
    }
}

/// Cuts to at most @p max bytes (plus "…") without splitting a UTF-8 sequence.
std::string clip(std::string_view s, std::size_t max) {
    if (s.size() <= max) return std::string(s);
    std::size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return std::string(s.substr(0, n)) + "\xE2\x80\xA6"; // …
}

/// Writes @p s as a quoted string with C-style escapes, as the parser reads it back.
void quote(std::string& out, std::string_view s) {
    out += '"';
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:   out += c; break;
        }
    }
    out += '"';
}

/// Writes the text form of @p n (prefixes "disabled", "not", then the node).
void write(std::string& out, const FilterNode& n) {
    if (!n.enabled) out += "disabled ";
    switch (n.kind) {
    case FilterNode::Kind::Text:
        if (n.negate) out += "not ";
        out += n.regex ? "regex " : "text ";
        quote(out, n.pattern);
        if (n.matchCase) out += " case";
        if (n.wholeWord) out += " word";
        break;
    case FilterNode::Kind::Values: {
        out += filterColumnKey(n.column);
        out += n.negate ? " not in [" : " in [";
        bool first = true;
        for (const auto& v : n.values) {
            if (!first) out += ", ";
            first = false;
            quote(out, v);
        }
        out += ']';
        break;
    }
    case FilterNode::Kind::Group:
        if (n.negate) out += "not ";
        out += n.op == Combine::And ? "and(" : "or(";
        for (std::size_t i = 0; i < n.children.size(); ++i) {
            if (i) out += ", ";
            write(out, n.children[i]);
        }
        out += ')';
        break;
    }
}

/// Recursive descent parser of the filter text form; keywords are case-insensitive.
class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    std::optional<FilterNode> parseAll(std::string* error) {
        auto n = node();
        if (n) {
            ws();
            if (p_ != s_.size()) fail("unexpected text");
        }
        if (!err_.empty()) {
            if (error) *error = err_ + " at position " + std::to_string(errPos_ + 1);
            return std::nullopt;
        }
        return n;
    }

private:
    void ws() {
        while (p_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[p_]))) ++p_;
    }
    void fail(const std::string& what) {
        if (err_.empty()) {
            err_ = what;
            errPos_ = p_;
        }
    }
    std::string ident() {
        ws();
        std::string id;
        while (p_ < s_.size() && (std::isalpha(static_cast<unsigned char>(s_[p_])) || s_[p_] == '_'))
            id += static_cast<char>(std::tolower(static_cast<unsigned char>(s_[p_++])));
        return id;
    }
    // Takes the keyword only if it stands complete ("not" must not match "notes").
    bool keyword(std::string_view kw) {
        std::size_t save = p_;
        if (ident() == kw) return true;
        p_ = save;
        return false;
    }
    bool expect(char c) {
        ws();
        if (p_ < s_.size() && s_[p_] == c) {
            ++p_;
            return true;
        }
        fail(std::string("expected '") + c + "'");
        return false;
    }
    bool peek(char c) {
        ws();
        return p_ < s_.size() && s_[p_] == c;
    }
    std::optional<std::string> str() {
        ws();
        if (p_ >= s_.size() || s_[p_] != '"') {
            fail("expected string");
            return std::nullopt;
        }
        ++p_;
        std::string out;
        while (p_ < s_.size() && s_[p_] != '"') {
            char c = s_[p_++];
            if (c == '\\' && p_ < s_.size()) {
                char e = s_[p_++];
                switch (e) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                default:  out += e; break;
                }
            } else {
                out += c;
            }
        }
        if (p_ >= s_.size()) {
            fail("unterminated string");
            return std::nullopt;
        }
        ++p_;
        return out;
    }

    std::optional<FilterNode> node() {
        if (++depth_ > 64) {
            fail("nesting too deep");
            return std::nullopt;
        }
        bool enabled = true, negate = false;
        if (keyword("disabled")) enabled = false;
        if (keyword("not")) negate = true;
        std::size_t start = p_;
        std::string id = ident();
        std::optional<FilterNode> n;
        if (id == "text" || id == "regex") {
            if (auto s = str()) {
                n = FilterNode::text(std::move(*s), id == "regex", negate);
                // Optional options of the search bar, in this order
                if (keyword("case")) n->matchCase = true;
                if (keyword("word")) n->wholeWord = true;
            }
        } else if (id == "and" || id == "or") {
            if (expect('(')) {
                std::vector<FilterNode> kids;
                bool ok = true;
                if (!peek(')')) {
                    do {
                        auto k = node();
                        if (!k) { ok = false; break; }
                        kids.push_back(std::move(*k));
                        ws();
                    } while (p_ < s_.size() && s_[p_] == ',' && ++p_);
                }
                if (ok && expect(')'))
                    n = FilterNode::group(id == "and" ? Combine::And : Combine::Or, std::move(kids), negate);
            }
        } else if (auto col = parseFilterColumnKey(id)) {
            bool neg = negate;
            if (keyword("not")) neg = !neg;
            if (!keyword("in")) {
                fail("expected 'in'");
            } else if (expect('[')) {
                std::set<std::string> vals;
                bool ok = true;
                if (!peek(']')) {
                    do {
                        auto v = str();
                        if (!v) { ok = false; break; }
                        vals.insert(std::move(*v));
                        ws();
                    } while (p_ < s_.size() && s_[p_] == ',' && ++p_);
                }
                if (ok && expect(']')) n = FilterNode::valuesIn(*col, std::move(vals), neg);
            }
        } else {
            p_ = start;
            ws();
            fail(id.empty() ? "expected filter" : "unknown filter '" + id + "'");
        }
        --depth_;
        if (n) n->enabled = enabled;
        return n;
    }

    std::string_view s_;
    std::size_t p_ = 0;
    int depth_ = 0;
    std::string err_;
    std::size_t errPos_ = 0;
};

/// The sibling list the node is in and (if any) its parent group; @c nullptr for an invalid path.
std::vector<FilterNode>* siblingsOf(std::vector<FilterNode>& rules, const FilterPath& path, FilterNode** parent) {
    *parent = nullptr;
    if (path.empty()) return nullptr;
    std::vector<FilterNode>* list = &rules;
    for (std::size_t d = 0; d + 1 < path.size(); ++d) {
        if (path[d] >= list->size()) return nullptr;
        FilterNode& n = (*list)[path[d]];
        if (!n.isGroup()) return nullptr;
        *parent = &n;
        list = &n.children;
    }
    return path.back() < list->size() ? list : nullptr;
}

} // namespace

std::string describe(const FilterNode& n) {
    switch (n.kind) {
    case FilterNode::Kind::Text: {
        std::string opts;
        if (n.matchCase) opts += "Aa";
        if (n.wholeWord) opts += opts.empty() ? "W" : ", W";
        if (!opts.empty()) opts = " (" + opts + ")";
        if (n.regex) return std::string(n.negate ? "Not regex /" : "Regex /") + clip(n.pattern, 60) + "/" + opts;
        return std::string(n.negate ? "Text doesn't contain \xE2\x80\x9C" : "Text contains \xE2\x80\x9C") +
               clip(n.pattern, 60) + "\xE2\x80\x9D" + opts;
    }
    case FilterNode::Kind::Values: {
        std::string s(columnLabel(n.column));
        s += n.negate ? " \xE2\x88\x89 {" : " \xE2\x88\x88 {"; // ∉ / ∈
        std::size_t i = 0;
        for (const auto& v : n.values) {
            if (i == 3) {
                s += ", +" + std::to_string(n.values.size() - 3);
                break;
            }
            if (i++) s += ", ";
            s += v.empty() ? "(empty)" : clip(v, 40);
        }
        return s + "}";
    }
    case FilterNode::Kind::Group:
        return std::string(n.negate ? "NOT " : "") + std::string(combineName(n.op));
    }
    return {};
}

std::string serialize(const FilterNode& n) {
    std::string out;
    write(out, n);
    return out;
}

std::optional<FilterNode> parseFilter(std::string_view text, std::string* error) {
    return Parser(text).parseAll(error);
}

FilterNode* nodeAt(std::vector<FilterNode>& rules, const FilterPath& path) {
    FilterNode* parent;
    auto* list = siblingsOf(rules, path, &parent);
    return list ? &(*list)[path.back()] : nullptr;
}

const FilterNode* nodeAt(const std::vector<FilterNode>& rules, const FilterPath& path) {
    return nodeAt(const_cast<std::vector<FilterNode>&>(rules), path);
}

bool removeAt(std::vector<FilterNode>& rules, const FilterPath& path) {
    FilterNode* parent;
    auto* list = siblingsOf(rules, path, &parent);
    if (!list) return false;
    list->erase(list->begin() + static_cast<std::ptrdiff_t>(path.back()));
    if (!parent) return true;

    FilterPath parentPath(path.begin(), path.end() - 1);
    if (parent->children.empty()) return removeAt(rules, parentPath);
    if (parent->children.size() == 1) {
        // op(x) == x; NOT op(x) == NOT x; a disabled group disables x too
        FilterNode only = std::move(parent->children.front());
        only.negate = only.negate != parent->negate;
        only.enabled = only.enabled && parent->enabled;
        *parent = std::move(only);
    }
    return true;
}

std::optional<FilterPath> combineAt(std::vector<FilterNode>& rules, const FilterPath& path, FilterNode other,
                                    Combine op) {
    FilterNode* n = nodeAt(rules, path);
    if (!n) return std::nullopt;
    if (n->isGroup() && n->op == op && !n->negate && n->enabled) {
        n->children.push_back(std::move(other));
        return path;
    }
    std::vector<FilterNode> kids;
    kids.push_back(std::move(*n));
    kids.push_back(std::move(other));
    *n = FilterNode::group(op, std::move(kids));
    return path;
}

std::optional<FilterPath> combineWithNext(std::vector<FilterNode>& rules, const FilterPath& path, Combine op) {
    FilterNode* parent;
    auto* list = siblingsOf(rules, path, &parent);
    if (!list || path.back() + 1 >= list->size()) return std::nullopt;
    auto next = list->begin() + static_cast<std::ptrdiff_t>(path.back() + 1);
    FilterNode b = std::move(*next);
    list->erase(next);
    return combineAt(rules, path, std::move(b), op);
}

bool ungroupAt(std::vector<FilterNode>& rules, const FilterPath& path) {
    FilterNode* parent;
    auto* list = siblingsOf(rules, path, &parent);
    if (!list) return false;
    FilterNode& g = (*list)[path.back()];
    if (!g.isGroup() || g.negate) return false;
    const Combine parentOp = parent ? parent->op : Combine::And;
    if (g.op != parentOp && g.children.size() > 1) return false;
    std::vector<FilterNode> kids = std::move(g.children);
    if (!g.enabled)
        for (auto& k : kids) k.enabled = false;
    auto pos = list->erase(list->begin() + static_cast<std::ptrdiff_t>(path.back()));
    list->insert(pos, std::make_move_iterator(kids.begin()), std::make_move_iterator(kids.end()));
    return true;
}

void appendRule(std::vector<FilterNode>& rules, FilterNode n) {
    if (n.isGroup() && n.op == Combine::And && !n.negate && n.enabled) {
        for (auto& k : n.children) rules.push_back(std::move(k));
        return;
    }
    rules.push_back(std::move(n));
}

std::optional<FilterPath> insertAt(std::vector<FilterNode>& rules, const FilterPath& parent, std::size_t index,
                                   FilterNode n) {
    std::vector<FilterNode>* list = &rules;
    if (!parent.empty()) {
        FilterNode* g = nodeAt(rules, parent);
        if (!g || !g->isGroup()) return std::nullopt;
        list = &g->children;
    }
    index = std::min(index, list->size());
    list->insert(list->begin() + static_cast<std::ptrdiff_t>(index), std::move(n));
    FilterPath p = parent;
    p.push_back(index);
    return p;
}

std::optional<FilterPath> moveNode(std::vector<FilterNode>& rules, const FilterPath& from, const FilterPath& parent,
                                   std::size_t index) {
    const FilterNode* src = nodeAt(rules, from);
    if (!src) return std::nullopt;
    // Into itself or one of its descendants?
    if (parent.size() >= from.size() && std::equal(from.begin(), from.end(), parent.begin())) return std::nullopt;
    const FilterPath fromParent(from.begin(), from.end() - 1);
    if (parent == fromParent && (index == from.back() || index == from.back() + 1)) return std::nullopt;   // same place

    auto dest = insertAt(rules, parent, index, *src);
    if (!dest) return std::nullopt;
    // The insertion shifts the source if it is a later sibling of the new node or below one
    FilterPath old = from;
    const std::size_t L = parent.size();
    if (old.size() > L && std::equal(parent.begin(), parent.end(), old.begin()) && old[L] >= (*dest)[L]) ++old[L];

    // Removing the source shifts the new node if it lies after the source in the same list
    const std::size_t R = old.size() - 1;
    const FilterPath oldParent(old.begin(), old.end() - 1);
    const bool sameList = dest->size() > R && std::equal(oldParent.begin(), oldParent.end(), dest->begin());
    if (sameList && old[R] < (*dest)[R]) --(*dest)[R];
    const FilterNode* p = oldParent.empty() ? nullptr : nodeAt(rules, oldParent);
    const bool collapses = p && p->children.size() == 2;   // left with one child -> replaced by it
    removeAt(rules, old);
    if (collapses && sameList) dest->erase(dest->begin() + static_cast<std::ptrdiff_t>(R));   // node moved up one level
    return dest;
}

std::optional<FilterPath> combineMove(std::vector<FilterNode>& rules, const FilterPath& from, const FilterPath& to,
                                      Combine op) {
    const FilterNode* src = nodeAt(rules, from);
    if (!src || !nodeAt(rules, to)) return std::nullopt;
    auto isPrefix = [](const FilterPath& a, const FilterPath& b) {
        return a.size() <= b.size() && std::equal(a.begin(), a.end(), b.begin());
    };
    if (isPrefix(from, to) || isPrefix(to, from)) return std::nullopt;   // same node or one inside the other

    // Combining replaces the target in place: no other path changes
    FilterNode moved = *src;
    auto at = combineAt(rules, to, std::move(moved), op);
    if (!at) return std::nullopt;

    // Removing the source shifts the result if it lies after the source in the same list...
    FilterPath dest = *at;
    const std::size_t R = from.size() - 1;
    const FilterPath fromParent(from.begin(), from.end() - 1);
    const bool below = dest.size() > R && isPrefix(fromParent, dest);
    if (below && from[R] < dest[R]) --dest[R];
    // ...and moves it up one level if the source's group collapses into it
    const FilterNode* p = fromParent.empty() ? nullptr : nodeAt(rules, fromParent);
    const bool collapses = p && p->children.size() == 2;
    removeAt(rules, from);
    if (collapses && below) dest.erase(dest.begin() + static_cast<std::ptrdiff_t>(R));
    return dest;
}

} // namespace lv
