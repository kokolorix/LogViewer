/**
 * @file CoreLayout.h
 * @brief Detects a stale lvcore library: the core types must have the same layout in the library and in its callers.
 *
 * The core lives in a static library (lvcore.lib / liblvcore.a) and the
 * programs link against it. If a core header changes (a member added) and only
 * the program is rebuilt, e.g. with "Rebuild Project Only" after switching a
 * branch, the program and the library disagree about the layout of the core
 * classes. That is an ODR violation the linker does not report: inline
 * functions such as the implicit destructor of SourceReader exist in both, the
 * linker keeps one of them, and objects built by the other side are destroyed
 * with the wrong offsets. LogViewer then crashed on Reload inside
 * ~SourceReader (a string member beyond the end of the object).
 *
 * coreLayout() is @c consteval, so it is always evaluated in the translation
 * unit that calls it, with the headers that unit was compiled with.
 * libraryCoreLayout() returns the same, evaluated when lvcore was built.
 * Programs compare the two at startup: @c coreLayout() == libraryCoreLayout(),
 * written out in the caller (not wrapped in an inline helper, which could
 * itself end up compiled with the other side's headers).
 */

#pragma once

#include "Document.h"
#include "Selection.h"

#include <cstddef>

namespace lv {

/// @brief Sizes of the core types, as seen by one translation unit.
struct CoreLayout {
    std::size_t logEntry, batch, sourceReader, logModel, filterState, logView, logDocument, workspace, selection;
    bool operator==(const CoreLayout&) const = default;
};

/// @brief Layout as seen by the caller (evaluated at compile time in the calling translation unit).
consteval CoreLayout coreLayout() {
    return {sizeof(LogEntry),    sizeof(SourceReader::Batch), sizeof(SourceReader),
            sizeof(LogModel),    sizeof(FilterState),         sizeof(LogView),
            sizeof(LogDocument), sizeof(Workspace),           sizeof(Selection)};
}

/// @brief Layout as seen when the core library was compiled.
CoreLayout libraryCoreLayout();

} // namespace lv
