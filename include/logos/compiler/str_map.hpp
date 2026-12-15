#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace logos::compiler {

struct StringHash {
    using is_transparent = void;
    using hash_type      = std::hash<std::string_view>;
    size_t operator()(std::string_view sv) const noexcept { return hash_type{}(sv); }
    size_t operator()(const std::string& s) const noexcept { return hash_type{}(s); }
    size_t operator()(const char* s)        const noexcept { return hash_type{}(s); }
};

template <class V>
using StrMap = std::unordered_map<std::string, V, StringHash, std::equal_to<>>;

using StrSet = std::unordered_set<std::string, StringHash, std::equal_to<>>;

// ADR 0046 R2: one archive's defined symbols, answered in place (module_loader).
struct SymbolIndex {
    virtual ~SymbolIndex() = default;
    virtual bool has(std::string_view k, uint64_t h) const = 0;
    virtual size_t size() const = 0;
};
// The `.symx` slot hash: persisted, so fixed here (little-endian words).
inline uint64_t symbol_hash(std::string_view s) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ s.size();
    size_t i = 0;
    for (; i + 8 <= s.size(); i += 8) {
        uint64_t w;
        std::memcpy(&w, s.data() + i, 8);
        h = (h ^ w) * 0xbf58476d1ce4e5b9ull;
        h ^= h >> 31;
    }
    uint64_t w = 0;
    std::memcpy(&w, s.data() + i, s.size() - i);
    h = (h ^ w) * 0x94d049bb133111ebull;
    return h ^ (h >> 29);
}

// The symbols a compile may link instead of emitting: names added here, and
// the linked archives' own indexes, never copied. Copies share one table; a
// write to a shared table copies it first.
class SharedStrSet {
    struct Table {
        std::deque<std::string> blocks;
        std::unordered_set<std::string_view> keys;
        std::vector<const SymbolIndex*> archives;
        void add(std::string_view k) {
            if (keys.count(k)) return;
            keys.insert(blocks.emplace_back(k));
        }
    };
    std::shared_ptr<Table> p_;
    Table& mut() {
        if (!p_) p_ = std::make_shared<Table>();
        else if (p_.use_count() > 1) {
            auto t = std::make_shared<Table>();
            for (std::string_view k : p_->keys) t->add(k);
            t->archives = p_->archives;
            p_ = std::move(t);
        }
        return *p_;
    }
public:
    SharedStrSet() = default;
    bool has(std::string_view k) const {
        if (!p_) return false;
        if (p_->keys.count(k)) return true;
        // A metacall thunk is this compile's JIT scaffolding, never an archive's (emit_module nm_defined).
        if (p_->archives.empty() || k.empty() || k.front() == '/' ||
            k.find("__metacall_thunk_") != std::string_view::npos)
            return false;
        const uint64_t h = symbol_hash(k);
        return std::any_of(p_->archives.begin(), p_->archives.end(),
                           [&](const SymbolIndex* a) { return a->has(k, h); });
    }
    size_t count(std::string_view k) const { return has(k); }
    // An index with no symbols answers no `has`: "empty" is the cheap form.
    bool empty() const { return !p_ || (p_->keys.empty() && p_->archives.empty()); }
    size_t size() const {
        if (!p_) return 0;
        size_t n = p_->keys.size();
        for (const SymbolIndex* a : p_->archives) n += a->size();
        return n;
    }
    void emplace(std::string_view k) { mut().add(k); }
    void add_archive(const SymbolIndex* a) {
        if (!a) return;
        Table& t = mut();
        if (std::find(t.archives.begin(), t.archives.end(), a) == t.archives.end()) t.archives.push_back(a);
    }
};

}  // namespace logos::compiler
