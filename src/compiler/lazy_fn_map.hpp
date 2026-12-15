#pragma once
// ADR 0045 R5l: a function registry whose archive entries are read on demand.

#include <logos/compiler/str_map.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logos::compiler {

class TypePool;

// An entry is the program's own (registered by collect) or an archive's,
// materialized on the first lookup of its key (`V::from_archive`). There is no
// begin(): a sweep names the entries it means, `materialized()` (an archive
// entry a sweep skips was checked by its producer) or every entry after
// `materialize_all()`. `own_size()` counts the program's own entries.
template <class V> class LazyFnMap {
public:
    using Map = StrMap<V>;
    using iterator = typename Map::iterator;
    using const_iterator = typename Map::const_iterator;
    // The archives' side: keys, entries, and the indexes a sweep would build.
    struct Source {
        virtual ~Source() = default;
        virtual bool has(std::string_view key) const = 0;
        virtual bool load(std::string_view key, V& out) const = 0;   // false: none
        virtual void keys(const std::function<void(std::string_view)>& f) const = 0;
        virtual size_t count() const = 0;
        // The registry keys an index names `name` under (`kind` a SemaChecker index), as (generic, key).
        virtual void index(char kind, std::string_view name, std::vector<std::pair<bool, std::string>>& out) const = 0;
        virtual void bind(TypePool* pool) const = 0;   // the pool an entry's types are read into
        virtual uint64_t seq_floor() const = 0;        // above every archive entry's reg_seq
    };

    LazyFnMap() = default;
    LazyFnMap(const LazyFnMap&) = delete;
    LazyFnMap& operator=(const LazyFnMap&) = delete;
    LazyFnMap(LazyFnMap&& o) noexcept { *this = std::move(o); }
    LazyFnMap& operator=(LazyFnMap&& o) noexcept {
        m_ = std::move(o.m_);
        o.m_.clear();
        archived_ = std::exchange(o.archived_, 0);
        src_ = std::move(o.src_);
        pool_ = std::exchange(o.pool_, nullptr);
        loaded_ = std::move(o.loaded_);
        o.loaded_.clear();
        erased_ = std::move(o.erased_);
        o.erased_.clear();
        return *this;
    }
    LazyFnMap(Map&& m) : m_(std::move(m)) { recount(); }
    LazyFnMap& operator=(Map&& m) { m_ = std::move(m); src_.reset(); erased_.clear(); recount(); return *this; }

    iterator find(std::string_view k) { return materialize(k); }
    const_iterator find(std::string_view k) const { return materialize(k); }
    iterator end() { return m_.end(); }
    const_iterator end() const { return m_.end(); }
    // Without materializing.
    bool contains(std::string_view k) const {
        return m_.find(k) != m_.end() || (src_ && !erased_.count(k) && src_->has(k));
    }
    size_t count(std::string_view k) const { return contains(k); }
    size_t own_size() const { return m_.size() - archived_; }
    bool erased(std::string_view k) const { return erased_.count(k) > 0; }

    std::pair<iterator, bool> insert_or_assign(const std::string& k, V&& v) {
        erased_.erase(k);
        if (auto it = m_.find(k); it != m_.end()) archived_ -= it->second.from_archive;
        archived_ += v.from_archive;
        return m_.insert_or_assign(k, std::move(v));
    }
    iterator erase(iterator it) {
        if (src_ && src_->has(it->first)) erased_.insert(it->first);
        archived_ -= it->second.from_archive;
        return m_.erase(it);
    }
    template <class P> void erase_if(P&& p) {
        for (auto it = m_.begin(); it != m_.end();) it = p(*it) ? erase(it) : std::next(it);
    }

    Map& materialized() { return m_; }
    const Map& materialized() const { return m_; }
    void materialize_all() const {
        if (src_) src_->keys([&](std::string_view k) { (void)materialize(k); });
    }
    const Source* source() const { return src_.get(); }
    // The pool this map's archive entries are read into. The Source is shared by every checker that
    // installs the snapshot, so it is bound again at each load: a lookup from a kept round checker
    // (a metaprogram hook's query) read into the pool the last installer bound, freed by then.
    void bind(TypePool* pool) { pool_ = pool; }
    // Entries read since `load_mark()` leave again: their types are in a pool that dies before the map
    // is handed on (a kept round checker's scratch), and the next holder reads them into its own.
    size_t load_mark() const { return loaded_.size(); }
    void unload_since(size_t mark) {
        for (size_t i = mark; i < loaded_.size(); ++i)
            if (auto it = m_.find(loaded_[i]); it != m_.end() && it->second.from_archive) {
                --archived_;
                m_.erase(it);
            }
        loaded_.resize(std::min(mark, loaded_.size()));
    }
    void attach(std::shared_ptr<const Source> s) {
        src_ = std::move(s);
        if (src_) m_.reserve(m_.size() + src_->count());   // a materialization never rehashes
    }

private:
    void recount() { archived_ = 0; for (auto& [_, v] : m_) archived_ += v.from_archive; }
    iterator materialize(std::string_view k) const {
        if (auto it = m_.find(k); it != m_.end() || !src_ || erased_.count(k)) return it;
        V v;
        if (pool_) src_->bind(pool_);
        if (!src_->load(k, v)) return m_.end();
        ++archived_;
        loaded_.emplace_back(k);
        return m_.emplace(std::string(k), std::move(v)).first;
    }
    mutable Map m_;
    mutable size_t archived_ = 0;   // entries with from_archive
    std::shared_ptr<const Source> src_;
    TypePool* pool_ = nullptr;
    mutable std::vector<std::string> loaded_;   // archive keys in load order (load_mark)
    StrSet erased_;   // archive keys the program erased
};

// A node-keyed registry (ADR 0045 R5o) whose archive entries are read on the
// first `find` of their key. No begin(), as for LazyFnMap.
template <class V> class LazyKeyMap {
public:
    using Map = StrMap<V>;
    using iterator = typename Map::iterator;
    using const_iterator = typename Map::const_iterator;
    struct Source {
        virtual ~Source() = default;
        virtual bool load(std::string_view key, V& out) const = 0;   // false: none
        virtual void each(const std::function<void(std::string, V&&)>& f) const = 0;   // later wins
    };

    LazyKeyMap() = default;
    LazyKeyMap(const LazyKeyMap&) = delete;
    LazyKeyMap& operator=(const LazyKeyMap&) = delete;
    LazyKeyMap(LazyKeyMap&& o) noexcept { *this = std::move(o); }
    LazyKeyMap& operator=(LazyKeyMap&& o) noexcept {
        m_ = std::move(o.m_);
        o.m_.clear();
        src_ = std::move(o.src_);
        return *this;
    }
    LazyKeyMap& operator=(Map&& m) { m_ = std::move(m); src_.reset(); return *this; }

    iterator find(std::string_view k) { return materialize(k); }
    const_iterator find(std::string_view k) const { return materialize(k); }
    iterator end() { return m_.end(); }
    const_iterator end() const { return m_.end(); }
    size_t count(std::string_view k) const { return find(k) != end(); }
    V& operator[](const std::string& k) { return m_[k]; }   // the program's own entry

    Map& materialized() { return m_; }
    const Map& materialized() const { return m_; }
    void materialize_all() const {
        if (src_) src_->each([&](std::string k, V&& v) { m_.insert_or_assign(std::move(k), std::move(v)); });
    }
    void attach(std::shared_ptr<const Source> s) { src_ = std::move(s); }

private:
    iterator materialize(std::string_view k) const {
        if (auto it = m_.find(k); it != m_.end() || !src_) return it;
        V v;
        if (!src_->load(k, v)) return m_.end();
        return m_.emplace(std::string(k), std::move(v)).first;
    }
    mutable Map m_;
    std::shared_ptr<const Source> src_;
};

}  // namespace logos::compiler
