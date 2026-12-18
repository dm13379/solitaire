// Compare the cost of growing and cancelling searches. Build with src/game.cpp.
#include "game.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <memory_resource>
#include <unordered_set>

namespace {
using Key = std::array<uint8_t, 67>;
using Clock = std::chrono::steady_clock;
double ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Hash {
    size_t operator()(const Key& k) const {
        uint64_t h = 14695981039346656037ull;
        for (auto v : k) h = (h ^ v) * 1099511628211ull;
        return size_t(h);
    }
};

struct Meter : std::pmr::memory_resource {
    size_t live = 0, peak = 0;
    void* do_allocate(size_t size, size_t align) override {
        live += size;
        peak = std::max(peak, live);
        return std::pmr::new_delete_resource()->allocate(size, align);
    }
    void do_deallocate(void* p, size_t size, size_t align) override {
        live -= size;
        std::pmr::new_delete_resource()->deallocate(p, size, align);
    }
    bool do_is_equal(const std::pmr::memory_resource& o) const noexcept override {
        return this == &o;
    }
};

struct Standard {
    std::pmr::unordered_set<Key, Hash> set;
    Standard(Meter& meter, size_t reserve) : set(&meter) {
        if (reserve) set.reserve(reserve);
    }
    bool insert(const Key& k) { return set.insert(k).second; }
};

struct Paged {
    struct Entry {
        Key key;
        Entry* next;
    };
    std::pmr::vector<Entry*> buckets;
    std::pmr::deque<std::array<Entry, 1024>> pages;
    size_t n = 0;
    Paged(Meter& meter, size_t count) : buckets(count, nullptr, &meter), pages(&meter) {}
    bool insert(const Key& k) {
        Entry*& head = buckets[Hash{}(k) % buckets.size()];
        for (Entry* p = head; p; p = p->next)
            if (p->key == k) return false;
        if (n % 1024 == 0) pages.emplace_back();
        Entry& e = pages.back()[n++ % 1024];
        e = {k, head};
        head = &e;
        return true;
    }
};

template<typename Table>
void measure(const char* label, const std::vector<Key>& keys, size_t buckets) {
    Meter meter;
    double init, insert, worst = 0;
    auto start = Clock::now();
    {
        Table table(meter, buckets);
        init = ms(start);
        start = Clock::now();
        for (size_t i = 0; i < keys.size(); i += 512) {
            auto batch = Clock::now();
            for (size_t j = i; j < std::min(i + 512, keys.size()); ++j)
                if (!table.insert(keys[j])) std::abort();
            worst = std::max(worst, ms(batch));
        }
        insert = ms(start);
        for (const auto& k : keys)
            if (table.insert(k)) std::abort();
        start = Clock::now();
    }
    auto destroy = ms(start);
    if (meter.live) std::abort();
    std::printf("%s peak %zu bytes, ms: init %.3f inserts %.3f worst512 %.3f free %.3f\n",
                label, meter.peak, init, insert, worst, destroy);
}
}  // namespace

int main() {
    // At the opening, the 52 card IDs alone determine all piles.
    Game g;
    std::vector<Key> keys;
    for (uint32_t seed = 0; keys.size() < 100000; ++seed) {
        if (!Game::inPool(seed)) continue;
        g.dealSeeded(seed);
        Key k{};
        int i = 0;
        auto put = [&](Card c) { k[i++] = uint8_t(int(c.suit) * 13 + c.rank - 1); };
        for (const auto& p : g.tableau)
            for (Card c : p) put(c);
        for (Card c : g.stock) put(c);
        keys.push_back(k);
    }
    measure<Standard>("Standard", keys, 0);
    measure<Standard>("Reserved", keys, keys.size());
    measure<Paged>("Paged", keys, 131072);
}
