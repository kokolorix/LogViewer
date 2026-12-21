/**
 * @file Document.cpp
 * @brief LogDocument and Workspace.
 */

#include "Document.h"

#include "LogNames.h"

#include <algorithm>

namespace lv {

unsigned LogDocument::nextId_ = 1;

namespace {

/**
 * Different names in the same folder: different files, without asking the file system.
 *
 * Opening, selecting and listing logs compares each file with each other one; with a
 * hundred logs of one folder that is thousands of calls of equivalent(), which opens
 * both files. Unsure cases return false: '~' may be a short (8.3) name, and
 * non-ASCII letters may differ only in case.
 */
bool surelyDifferent(const std::filesystem::path& a, const std::filesystem::path& b) {
    if (!a.is_absolute() || !b.is_absolute() || a.parent_path() != b.parent_path()) return false;
    const auto na = a.filename().native(), nb = b.filename().native();
    auto unsure = [](auto c) { return c == '~' || c < 0 || c > 127; };
    if (std::any_of(na.begin(), na.end(), unsure) || std::any_of(nb.begin(), nb.end(), unsure)) return false;
    auto lower = [](auto c) { return c >= 'A' && c <= 'Z' ? static_cast<decltype(c)>(c + ('a' - 'A')) : c; };
    return !std::equal(na.begin(), na.end(), nb.begin(), nb.end(), [&](auto x, auto y) { return lower(x) == lower(y); });
}

} // namespace

bool sameFile(const std::filesystem::path& a, const std::filesystem::path& b) {
    if (surelyDifferent(a, b)) return false;
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec)) return true;
    if (ec) {
        // File does not exist (yet): compare normalised paths
        auto na = std::filesystem::absolute(a, ec).lexically_normal();
        auto nb = std::filesystem::absolute(b, ec).lexically_normal();
        return na == nb;
    }
    return false;
}

LogDocument::LogDocument(std::vector<std::filesystem::path> files, std::optional<Encoding> forced, FilterState filter,
                         std::optional<SortState> sort)
    : id_(nextId_++), forced_(forced) {
    addFiles(files);
    model_ = std::make_unique<LogModel>();
    for (const auto& f : files_) model_->addFile(f, forced_);
    view_ = std::make_unique<LogView>(*model_);
    setFilter(std::move(filter));
    view_->setSort(sort ? *sort : defaultSort(files_.size()));
}

std::string titleOf(const std::vector<std::filesystem::path>& files) {
    constexpr std::size_t kAllNamed = 4;   // up to here every file is named
    const std::size_t named = files.size() > kAllNamed ? 1 : files.size();
    std::string t;
    for (std::size_t i = 0; i < named; ++i) {
        if (!t.empty()) t += " + ";
        auto u8 = files[i].filename().u8string();
        t.append(u8.begin(), u8.end());
    }
    if (named < files.size()) t += " + " + std::to_string(files.size() - named) + " more";
    return t;
}

bool LogDocument::contains(const std::filesystem::path& file) const {
    return std::any_of(files_.begin(), files_.end(), [&](const auto& f) { return sameFile(f, file); });
}

bool LogDocument::addFiles(const std::vector<std::filesystem::path>& files) {
    bool changed = false;
    for (const auto& f : files) {
        std::error_code ec;
        auto abs = std::filesystem::absolute(f, ec);
        if (ec) abs = f;
        if (contains(abs)) continue;
        files_.push_back(abs);
        changed = true;
    }
    return changed;
}

bool LogDocument::removeFile(const std::filesystem::path& file) {
    if (files_.size() < 2) return false;
    auto it = std::find_if(files_.begin(), files_.end(), [&](const auto& f) { return sameFile(f, file); });
    if (it == files_.end()) return false;
    files_.erase(it);
    return true;
}

void LogDocument::reset() {
    FilterState filter = view_ ? view_->filter() : FilterState{};
    auto rowSearch = view_ ? view_->rowSearch() : nullptr;
    auto suspended = view_ ? view_->suspended() : std::nullopt;
    SortState sort = view_ ? view_->sort() : defaultSort(files_.size());
    // Files added or removed: a default order follows the new file count, a chosen one stays
    if (sort == defaultSort(1) || sort == defaultSort(2)) sort = defaultSort(files_.size());
    view_.reset();
    model_ = std::make_unique<LogModel>();
    for (const auto& f : files_) model_->addFile(f, forced_);
    view_ = std::make_unique<LogView>(*model_);
    if (rowSearch) view_->setRowSearch(std::move(rowSearch));
    view_->setSuspended(std::move(suspended));
    setFilter(std::move(filter));
    view_->setSort(sort);
    pendingFirst_.reset();
    dirty_ = false;
    anchor = {};
}

LogModel::ApplyResult LogDocument::apply(std::uint16_t source, SourceReader::Batch&& batch) {
    // Rotation removes the entries of this source; the clear boundary is an
    // index, so it has to move down by as many removed entries as lay below it.
    std::uint32_t first = view_->firstEntry();
    if (batch.reset && first > 0) {
        const auto& es = model_->entries();
        const auto removed = std::count_if(es.begin(), es.begin() + first,
                                           [source](const LogEntry& e) { return e.source == source; });
        first -= static_cast<std::uint32_t>(removed);
    }
    auto r = model_->apply(source, std::move(batch));
    if (r.invalidated) {
        // Entries removed -> indices invalid; rebuild even when paused
        view_->setFirstEntry(first);
        pendingFirst_.reset();
        dirty_ = false;
        anchor.selected.reset();
        anchor.top.reset();
    } else {
        if (r.added && !pendingFirst_) pendingFirst_ = r.firstNew;
        if (r.updated) dirty_ = true;
    }
    return r;
}

void LogDocument::flush() {
    if (dirty_) {
        // Entries replaced in place: whether they pass the filter and where they
        // sort may have changed. Entry indices stay valid, so do selection and anchor.
        view_->rebuild();
    } else if (pendingFirst_) {
        view_->appendFrom(*pendingFirst_);
    }
    pendingFirst_.reset();
    dirty_ = false;
}

void LogDocument::clearView() {
    // Up to the end of the model, not of the view: pending entries were read before the click
    view_->setFirstEntry(static_cast<std::uint32_t>(model_->size()));
    pendingFirst_.reset();   // setFirstEntry rebuilds from all entries
    dirty_ = false;
    anchor = {};
}

void LogDocument::showAll() {
    view_->setFirstEntry(0);
    pendingFirst_.reset();
    dirty_ = false;
}

bool LogDocument::setFilter(FilterState f) {
    regexError_.clear();
    std::string err;
    bool ok = view_->setFilter(std::move(f), &err);
    if (!ok) regexError_ = err.empty() ? "Invalid regex" : err;
    pendingFirst_.reset(); // setFilter rebuilds from all entries
    dirty_ = false;
    return ok;
}

void LogDocument::setRowSearch(std::shared_ptr<const TextSearch> search) {
    if (view_->rowSearch() == search) return;
    view_->setRowSearch(std::move(search));
    pendingFirst_.reset();   // setRowSearch rebuilds from all entries
    dirty_ = false;
}

void LogDocument::setSuspended(std::optional<LogView::Suspended> s) {
    if (view_->suspended() == s) return;
    view_->setSuspended(std::move(s));
    pendingFirst_.reset();   // rebuilt from all entries
    dirty_ = false;
}

// ---------------------------------------------------------------- Workspace --

LogDocument& Workspace::add(std::unique_ptr<LogDocument> doc, bool activate) {
    docs_.push_back(std::move(doc));
    if (activate || !activeIndex_) activeIndex_ = docs_.size() - 1;
    return *docs_.back();
}

bool Workspace::close(unsigned id) {
    auto i = indexOf(id);
    if (!i) return false;
    docs_.erase(docs_.begin() + static_cast<std::ptrdiff_t>(*i));
    if (docs_.empty()) {
        activeIndex_.reset();
    } else if (activeIndex_) {
        if (*activeIndex_ > *i || *activeIndex_ == docs_.size()) --*activeIndex_;
    }
    return true;
}

LogDocument* Workspace::find(unsigned id) {
    auto i = indexOf(id);
    return i ? docs_[*i].get() : nullptr;
}

std::optional<std::size_t> Workspace::indexOf(unsigned id) const {
    for (std::size_t i = 0; i < docs_.size(); ++i)
        if (docs_[i]->id() == id) return i;
    return std::nullopt;
}

LogDocument* Workspace::findSingleFile(const std::filesystem::path& file) {
    for (auto& d : docs_)
        if (d->files().size() == 1 && sameFile(d->files().front(), file)) return d.get();
    return nullptr;
}

bool Workspace::move(unsigned id, std::size_t index) {
    auto from = indexOf(id);
    if (!from) return false;
    index = std::min(index, docs_.size());
    if (index > *from) --index;   // the gap left behind shifts the later positions
    if (index == *from) return true;
    const LogDocument* active = this->active();
    auto doc = std::move(docs_[*from]);
    docs_.erase(docs_.begin() + static_cast<std::ptrdiff_t>(*from));
    docs_.insert(docs_.begin() + static_cast<std::ptrdiff_t>(index), std::move(doc));
    if (active) activeIndex_ = indexOf(active->id());
    return true;
}

bool Workspace::sortByTitle(bool descending) {
    auto less = [&](const auto& a, const auto& b) {
        return descending ? naturalLess(b->title(), a->title()) : naturalLess(a->title(), b->title());
    };
    if (std::is_sorted(docs_.begin(), docs_.end(), less)) return false;
    const LogDocument* active = this->active();
    std::stable_sort(docs_.begin(), docs_.end(), less);
    if (active) activeIndex_ = indexOf(active->id());
    return true;
}

bool Workspace::activate(unsigned id) {
    auto i = indexOf(id);
    if (!i) return false;
    activeIndex_ = *i;
    return true;
}

void Workspace::activateNext(int delta) {
    if (docs_.empty()) return;
    const auto n = static_cast<long long>(docs_.size());
    long long cur = activeIndex_ ? static_cast<long long>(*activeIndex_) : 0;
    activeIndex_ = static_cast<std::size_t>(((cur + delta) % n + n) % n);
}

} // namespace lv
