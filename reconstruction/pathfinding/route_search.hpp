// Host reconstruction of no-CD search control flow; not an injected x86 ABI.
#pragma once
#include "route_request.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <stdexcept>
#include <typeinfo>
#include <utility>
#include <vector>

namespace mnm::reconstruction {

using NodeId = std::uint32_t; // engine pointer token, never a host pointer
struct Coordinates { std::int32_t x, y, z; };
struct MapDimensions { std::int32_t x, y, z; };

// File-backed 26-neighbor offset table at VA 0x005e178c; verified by export-search-support.py.
inline constexpr std::array<Coordinates, 26> kAdjacentOffsets{{
    {0,-1,0}, {1,-1,0}, {1,0,0}, {1,1,0}, {0,1,0}, {-1,1,0}, {-1,0,0}, {-1,-1,0},
    {0,0,1}, {0,-1,1}, {1,-1,1}, {1,0,1}, {1,1,1}, {0,1,1}, {-1,1,1}, {-1,0,1}, {-1,-1,1},
    {0,0,-1}, {0,-1,-1}, {1,-1,-1}, {1,0,-1}, {1,1,-1}, {0,1,-1}, {-1,1,-1}, {-1,0,-1}, {-1,-1,-1}
}};

// Payload copied from candidate +8 to node record +8. Only category is needed
// for waypoint emission here; movement-dependent fields stay opaque.
struct MovementPayload {
    std::int32_t category = 5;
    std::array<std::byte, 24> unknown_04{};
};
struct Candidate {
    std::int32_t edge_cost;
    NodeId node;
    MovementPayload movement;
};
struct NodeRecord {
    std::int32_t priority = std::numeric_limits<std::int32_t>::max();
    NodeId predecessor = 0;
    MovementPayload movement{};
};
struct Waypoint {
    std::int32_t x, y, z, direction, vertical_delta;
    std::uint32_t category_is_1_to_3;
    std::int32_t category;
};
static_assert(sizeof(MovementPayload) == 28);
static_assert(sizeof(Candidate) == 36);
static_assert(offsetof(Candidate, movement) == 8);
static_assert(sizeof(NodeRecord) == 36);
static_assert(offsetof(NodeRecord, movement) == 8);
static_assert(sizeof(Waypoint) == 28);

// The map, creature collision checks, movement costs and movement payloads
// must be supplied explicitly. A toy grid is not the recovered game world.
struct SearchWorld {
    MapDimensions dimensions;
    std::function<NodeId(Coordinates)> node_at;
    std::function<Coordinates(NodeId)> coordinates;
    std::function<std::vector<Candidate>(NodeId, const MovementPayload&,
        const ObjectPrefix&, std::uint32_t unknown_argument)> expand;
    // Optional zero-allocation expansion sink: appends candidates into `output`.
    std::function<void(NodeId, const MovementPayload&,
        const ObjectPrefix&, std::uint32_t unknown_argument,
        std::vector<Candidate>& output)> expand_into{};
    // When non-null, `expand_into` is used only if `expand.target_type()` still matches.
    const std::type_info* expand_into_tag = nullptr;
};

// Contiguous binary min-heap preserving exact signed priority order, duplicate
// entries, and FIFO tie-breaking among equal priorities without per-node heap churn.
class SearchOpenQueue {
public:
    using value_type = std::pair<std::int32_t, NodeId>;
    struct HeapItem {
        value_type value;
        std::uint64_t seq;
    };

    class iterator {
    public:
        using value_type = SearchOpenQueue::value_type;
        using difference_type = std::ptrdiff_t;
        using pointer = const value_type*;
        using reference = const value_type&;
        using iterator_category = std::forward_iterator_tag;

        iterator() = default;
        iterator(const SearchOpenQueue* owner, std::size_t index) noexcept
            : owner_(owner), index_(index) {}

        const value_type& operator*() const noexcept { return owner_->heap_[index_].value; }
        const value_type* operator->() const noexcept { return &owner_->heap_[index_].value; }
        iterator& operator++() {
            if (index_ == 0 && !owner_->sorted_ && owner_->heap_.size() > 2) {
                owner_->sort_tail();
            }
            ++index_;
            return *this;
        }
        iterator operator++(int) {
            auto copy = *this;
            ++(*this);
            return copy;
        }
        bool operator==(const iterator& other) const noexcept { return index_ == other.index_; }
        bool operator!=(const iterator& other) const noexcept { return index_ != other.index_; }

    private:
        friend class SearchOpenQueue;
        const SearchOpenQueue* owner_ = nullptr;
        std::size_t index_ = 0;
    };
    using const_iterator = iterator;

    bool empty() const noexcept { return heap_.empty(); }
    std::size_t size() const noexcept { return heap_.size(); }
    std::size_t capacity() const noexcept { return heap_.capacity(); }
    void clear() noexcept {
        heap_.clear();
        next_seq_ = 0;
        sorted_ = true;
    }
    void reserve(std::size_t count) { heap_.reserve(count); }

    void emplace(std::int32_t priority, NodeId node) {
        if (heap_.empty() && heap_.capacity() < 64u) heap_.reserve(64u);
        const HeapItem item{{priority, node}, next_seq_++};
        const bool stays_sorted = sorted_ && (heap_.empty() || !item_less(item, heap_.back()));
        heap_.push_back(item);
        if (!stays_sorted) {
            sorted_ = false;
            std::push_heap(heap_.begin(), heap_.end(), heap_greater);
        }
    }

    const value_type& top() const noexcept { return heap_.front().value; }

    void pop() {
        if (heap_.size() <= 1) {
            heap_.clear();
            sorted_ = true;
            return;
        }
        std::pop_heap(heap_.begin(), heap_.end(), heap_greater);
        heap_.pop_back();
        sorted_ = heap_.size() <= 2;
    }

    iterator begin() const noexcept { return iterator{this, 0}; }
    iterator end() const noexcept { return iterator{this, heap_.size()}; }

    void erase(iterator pos) {
        if (pos.index_ == 0) {
            pop();
            return;
        }
        if (pos.index_ < heap_.size()) {
            heap_.erase(heap_.begin() + static_cast<std::ptrdiff_t>(pos.index_));
        }
    }

private:
    static bool item_less(const HeapItem& a, const HeapItem& b) noexcept {
        return a.value.first != b.value.first ? a.value.first < b.value.first : a.seq < b.seq;
    }
    static bool heap_greater(const HeapItem& a, const HeapItem& b) noexcept {
        return a.value.first != b.value.first ? a.value.first > b.value.first : a.seq > b.seq;
    }
    void sort_tail() const {
        std::sort(heap_.begin() + 1, heap_.end(), item_less);
        sorted_ = true;
    }

    mutable std::vector<HeapItem> heap_;
    std::uint64_t next_seq_ = 0;
    mutable bool sorted_ = true;
};

// Contiguous open-addressed hash map replacing std::map<NodeId, NodeRecord>
// to eliminate per-node heap allocations while preserving deterministic iteration.
class SearchRecordMap {
public:
    using Entry = std::pair<NodeId, NodeRecord>;
    using value_type = Entry;
    using iterator = std::vector<Entry>::iterator;
    using const_iterator = std::vector<Entry>::const_iterator;

    bool empty() const noexcept { return entries_.empty(); }
    std::size_t size() const noexcept { return entries_.size(); }
    std::size_t capacity() const noexcept { return entries_.capacity(); }

    void clear() noexcept {
        if (!entries_.empty()) {
            entries_.clear();
            std::fill(buckets_.begin(), buckets_.end(), 0u);
        }
    }

    void reserve(std::size_t count) {
        if (count == 0) return;
        entries_.reserve(count);
        const std::size_t needed = count * 2;
        if (needed > buckets_.size()) {
            std::size_t cap = buckets_.empty() ? 64u : buckets_.size();
            while (cap < needed) cap <<= 1;
            rehash(cap);
        }
    }

    NodeRecord& operator[](NodeId key) {
        if (buckets_.empty()) rehash(64u);
        std::size_t mask = buckets_.size() - 1;
        std::size_t slot = hash_key(key) & mask;
        while (const std::uint32_t idx = buckets_[slot]) {
            if (entries_[idx - 1u].first == key) return entries_[idx - 1u].second;
            slot = (slot + 1u) & mask;
        }
        if ((entries_.size() + 1u) * 2u > buckets_.size()) {
            rehash(buckets_.size() << 1);
            mask = buckets_.size() - 1;
            slot = hash_key(key) & mask;
            while (buckets_[slot] != 0u) slot = (slot + 1u) & mask;
        }
        entries_.push_back({key, NodeRecord{}});
        buckets_[slot] = static_cast<std::uint32_t>(entries_.size());
        return entries_.back().second;
    }

    std::pair<iterator, bool> emplace(NodeId key, const NodeRecord& record) {
        if (buckets_.empty()) rehash(64u);
        std::size_t mask = buckets_.size() - 1;
        std::size_t slot = hash_key(key) & mask;
        while (const std::uint32_t idx = buckets_[slot]) {
            if (entries_[idx - 1u].first == key) {
                return {entries_.begin() + static_cast<std::ptrdiff_t>(idx - 1u), false};
            }
            slot = (slot + 1u) & mask;
        }
        if ((entries_.size() + 1u) * 2u > buckets_.size()) {
            rehash(buckets_.size() << 1);
            mask = buckets_.size() - 1;
            slot = hash_key(key) & mask;
            while (buckets_[slot] != 0u) slot = (slot + 1u) & mask;
        }
        entries_.push_back({key, record});
        buckets_[slot] = static_cast<std::uint32_t>(entries_.size());
        return {entries_.end() - 1, true};
    }

    NodeRecord& at(NodeId key) {
        const auto idx = find_index(key);
        if (idx == entries_.size()) throw std::out_of_range("SearchRecordMap::at");
        return entries_[idx].second;
    }

    const NodeRecord& at(NodeId key) const {
        const auto idx = find_index(key);
        if (idx == entries_.size()) throw std::out_of_range("SearchRecordMap::at");
        return entries_[idx].second;
    }

    std::size_t count(NodeId key) const noexcept {
        return find_index(key) != entries_.size() ? 1u : 0u;
    }

    iterator begin() noexcept { return entries_.begin(); }
    iterator end() noexcept { return entries_.end(); }
    const_iterator begin() const noexcept { return entries_.begin(); }
    const_iterator end() const noexcept { return entries_.end(); }

private:
    static std::size_t hash_key(NodeId key) noexcept {
        std::uint32_t x = key;
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        x *= 0x846ca68bu;
        x ^= x >> 16;
        return static_cast<std::size_t>(x);
    }

    std::size_t find_index(NodeId key) const noexcept {
        if (buckets_.empty()) return entries_.size();
        const std::size_t mask = buckets_.size() - 1;
        std::size_t slot = hash_key(key) & mask;
        while (const std::uint32_t idx = buckets_[slot]) {
            if (entries_[idx - 1u].first == key) return static_cast<std::size_t>(idx - 1u);
            slot = (slot + 1u) & mask;
        }
        return entries_.size();
    }

    void rehash(std::size_t new_bucket_count) {
        buckets_.assign(new_bucket_count, 0u);
        const std::size_t mask = new_bucket_count - 1;
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            std::size_t slot = hash_key(entries_[i].first) & mask;
            while (buckets_[slot] != 0u) slot = (slot + 1u) & mask;
            buckets_[slot] = static_cast<std::uint32_t>(i + 1u);
        }
    }

    std::vector<Entry> entries_;
    std::vector<std::uint32_t> buckets_;
};

// Container representation is host-side. Signed priority order, duplicate
// entries and FIFO ordering among equal priorities follow the inspected tree.
struct SearchState {
    SearchOpenQueue open;
    SearchRecordMap records;
    NodeId best_node = 0;
    std::int32_t best_heuristic = 0;
    bool initialized = false;
};

// Re-entrant thread-local SearchState pool keeping open/records buffers warm
// across repeated searches while preserving value semantics on SearchState.
class ScopedSearchState {
public:
    ScopedSearchState() {
        auto& p = pool();
        if (!p.empty()) {
            state = std::move(p.back());
            p.pop_back();
        }
        reset();
    }
    ~ScopedSearchState() {
        auto& p = pool();
        if (p.size() < 4u && state.open.capacity() <= 65536u && state.records.capacity() <= 65536u) {
            reset();
            p.push_back(std::move(state));
        }
    }
    ScopedSearchState(const ScopedSearchState&) = delete;
    ScopedSearchState& operator=(const ScopedSearchState&) = delete;

    SearchState state;

private:
    void reset() noexcept {
        state.open.clear();
        state.records.clear();
        state.best_node = 0;
        state.best_heuristic = 0;
        state.initialized = false;
    }
    static std::vector<SearchState>& pool() {
        thread_local std::vector<SearchState> states;
        return states;
    }
};
enum class SearchStop { queue_empty, target_bound, budget_exhausted };
struct SearchResult {
    SearchStop stop;
    std::size_t expansions;
    std::vector<NodeId> path; // start through closest discovered node, inclusive
};

// 0x004eac10 and 0x004ec780, including x86 DWORD wrapping arithmetic.
std::int32_t distance_metric(std::int32_t dx, std::int32_t dy, std::int32_t dz);
std::int32_t wrapped_difference(std::int32_t a, std::int32_t b, std::int32_t dimension);
std::int32_t route_heuristic(Coordinates a, Coordinates b, MapDimensions dimensions);

// 26 candidate offsets in the exact 0x005e178c table order. This enumerates
// wrapped cells only; it makes no claim that they are legal creature moves.
std::vector<Coordinates> adjacent_cells(Coordinates from, MapDimensions dimensions);

SearchResult route_search(RouteContextPrefix& context, const ObjectPrefix& object,
    std::uint32_t unknown_argument, Coordinates target, std::int32_t& remaining_budget,
    SearchState& state, const SearchWorld& world);

// Connect the search to the existing route-request reconstruction.
struct ReconstructedSearch { SearchState state; SearchWorld world; };
SearchBackend search_backend(ReconstructedSearch& search);

} // namespace mnm::reconstruction
