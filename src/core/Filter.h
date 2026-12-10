/**
 * @file Filter.h
 * @brief Composite filters (like the filter nodes in LogViewPlus).
 *
 * Leaves "text contains / regex" and "column in {values}", groups AND/OR;
 * every node can be negated and disabled. Disabling instead of deleting lets
 * the user try a filter on and off without rebuilding it.
 *
 * A filter can be serialised as text, e.g.
 * @code
 * and(level not in ["TRACE"], or(text "hotkey", regex "clip(board)?", text "Key" case word))
 * @endcode
 * Text was chosen over a binary or JSON format because it goes through the
 * clipboard: copy filters from one log and paste them into another, mail
 * them to a colleague, or write them by hand.
 *
 * The quick filters of the UI (search field, column popups, level badges)
 * stay in FilterState; quickParts() presents them as single nodes so that
 * they can be copied and combined as well.
 *
 * The tree operations work on the rule list of a FilterState (the root is an
 * implicit AND list) and keep the tree minimal: no groups with one child, no
 * empty groups.
 */

#pragma once

#include "LogEntry.h"

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

/// @brief Operator of a filter group.
enum class Combine : std::uint8_t { And, Or };

/**
 * @brief A node of a filter tree: a leaf (text or values) or a group.
 *
 * One struct for all kinds instead of a class hierarchy or a variant: nodes
 * are copied, compared, serialised and edited in the sidebar all the time,
 * and a plain value type with defaulted == makes that trivial.
 */
struct FilterNode {
    /// @brief Kind of node.
    enum class Kind : std::uint8_t { Text, Values, Group };

    Kind kind = Kind::Text;   ///< Kind of node; decides which members below are used.
    bool negate = false;      ///< NOT.
    bool enabled = true;      ///< A disabled node does not restrict anything.

    /// @name Kind::Text
    /// Full text (as the search field) over the visible columns.
    ///@{
    std::string pattern;
    bool regex = false;
    bool matchCase = false;   ///< Upper and lower case differ (text form: suffix "case").
    bool wholeWord = false;   ///< Only whole words (text form: suffix "word"); see TextSearch.
    ///@}

    /// @name Kind::Values
    /// The column value is in #values (negate: not in).
    ///@{
    FilterColumn column = FilterColumn::Level;
    std::set<std::string> values;
    ///@}

    /// @name Kind::Group
    ///@{
    Combine op = Combine::And;
    std::vector<FilterNode> children;
    ///@}

    /// @brief A text leaf.
    static FilterNode text(std::string pattern, bool regex = false, bool negate = false);
    /// @brief A values leaf.
    static FilterNode valuesIn(FilterColumn c, std::set<std::string> values, bool negate = false);
    /// @brief A group.
    static FilterNode group(Combine op, std::vector<FilterNode> children, bool negate = false);

    /// @brief Kind::Group?
    bool isGroup() const { return kind == Kind::Group; }
    friend bool operator==(const FilterNode&, const FilterNode&) = default;
};

/**
 * @brief Path in the rule tree: index in the root list, then index in @c children and so on.
 *
 * Paths instead of pointers, because the sidebar keeps them in its tree items
 * while the vectors behind them are edited and reallocated.
 */
using FilterPath = std::vector<std::size_t>;

/// @brief "AND" / "OR".
std::string_view combineName(Combine op);
/// @brief Key of a column in the text form: "level", "process", "thread", "function", "file", "status", "method".
std::string_view filterColumnKey(FilterColumn c);
/// @brief Inverse of filterColumnKey().
std::optional<FilterColumn> parseFilterColumnKey(std::string_view s);

/// @brief Display text for the sidebar tree, e.g. "Level ∉ {TRACE}", "Text contains “hotkey”", "OR".
std::string describe(const FilterNode& n);

/// @brief Text form of a node (UTF-8), see the file description.
std::string serialize(const FilterNode& n);
/**
 * @brief Parses the text form.
 * @return The node, or @c std::nullopt and a message with position on a syntax error.
 */
std::optional<FilterNode> parseFilter(std::string_view text, std::string* error = nullptr);

/// @name Editing the rule tree (root = AND list)
///@{

/// @brief Node at @p path, or @c nullptr if the path is invalid.
FilterNode* nodeAt(std::vector<FilterNode>& rules, const FilterPath& path);
/// @brief Node at @p path, or @c nullptr if the path is invalid.
const FilterNode* nodeAt(const std::vector<FilterNode>& rules, const FilterPath& path);

/**
 * @brief Removes the node.
 *
 * A group left with one child is replaced by that child, an empty group is
 * removed, so the tree never shows meaningless "AND" nodes.
 */
bool removeAt(std::vector<FilterNode>& rules, const FilterPath& path);

/**
 * @brief Node := op(node, other).
 *
 * If the node already is a non-negated group with the same operator, @p other
 * is only appended: and(and(a, b), c) would be the same as and(a, b, c), just
 * deeper.
 * @return Path of the result.
 */
std::optional<FilterPath> combineAt(std::vector<FilterNode>& rules, const FilterPath& path, FilterNode other, Combine op);

/// @brief Combines the node and its next sibling into op(a, b).
std::optional<FilterPath> combineWithNext(std::vector<FilterNode>& rules, const FilterPath& path, Combine op);

/**
 * @brief Replaces a non-negated group by its children.
 *
 * Only where the meaning is kept: in the (AND) root or in a parent group with
 * the same operator.
 */
bool ungroupAt(std::vector<FilterNode>& rules, const FilterPath& path);

/**
 * @brief Appends a (e.g. pasted) filter as a rule.
 *
 * A non-negated, enabled AND group is dissolved, so that "copy all filters"
 * and "paste" into another log gives the same structure there instead of one
 * nested group.
 */
void appendRule(std::vector<FilterNode>& rules, FilterNode n);

/**
 * @brief Inserts @p n as child @p index of the group at @p parent (empty = root list).
 *
 * Used by drag and drop in the sidebar, which drops between nodes. The index
 * is clamped to the end of the list.
 * @return Path of the inserted node, or @c std::nullopt if @p parent is no group.
 */
std::optional<FilterPath> insertAt(std::vector<FilterNode>& rules, const FilterPath& parent, std::size_t index,
                                   FilterNode n);

/**
 * @brief Moves the node at @p from to child @p index of @p parent (both paths as before the move).
 *
 * Insert first, then remove: removing first could collapse a group (see
 * removeAt()) and invalidate @p parent. The tree stays minimal, i.e. a group
 * left with one child is replaced by it.
 * @return Path of the moved node afterwards; @c std::nullopt if a path is
 *         invalid, the target lies inside the moved node, or the move would
 *         not change anything (same place).
 */
std::optional<FilterPath> moveNode(std::vector<FilterNode>& rules, const FilterPath& from, const FilterPath& parent,
                                   std::size_t index);

/**
 * @brief Moves the node at @p from onto the node at @p to: to := op(to, from) (drag and drop).
 *
 * Like combineAt(), and the source is removed afterwards; a group left with
 * one child is replaced by it (see removeAt()). Both paths as before the move.
 * @return Path of the combined node afterwards; @c std::nullopt if a path is
 *         invalid, both are the same node, or one lies inside the other.
 */
std::optional<FilterPath> combineMove(std::vector<FilterNode>& rules, const FilterPath& from, const FilterPath& to,
                                      Combine op);

///@}

} // namespace lv
