#include "hash_tables.hpp"

#include <stdexcept>

namespace t14 {

std::uint64_t fnv1a(std::string_view key) noexcept {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const char byte : key) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

std::uint64_t prefix_hash(std::string_view key) noexcept {
    return fnv1a(key.substr(0, key.size() / 2));
}

SeparateChaining::SeparateChaining(std::size_t capacity, HashFunction hash)
    : buckets_(capacity), hash_(hash) {
    if (capacity == 0 || hash == nullptr) {
        throw std::invalid_argument("A hash table needs a positive capacity and a hash function");
    }
}

std::size_t SeparateChaining::insert(std::string_view key, Value value) {
    auto& bucket = buckets_[hash_(key) % buckets_.size()];
    std::size_t comparisons = 0;
    for (auto& entry : bucket) {
        ++comparisons;
        if (entry.key == key) {
            entry.value = value;
            return comparisons;
        }
    }
    bucket.push_back({std::string{key}, value});
    return comparisons;
}

LookupResult SeparateChaining::find(std::string_view key) const {
    const auto& bucket = buckets_[hash_(key) % buckets_.size()];
    std::size_t comparisons = 0;
    for (const auto& entry : bucket) {
        ++comparisons;
        if (entry.key == key) {
            return {entry.value, comparisons};
        }
    }
    return {std::nullopt, comparisons};
}

LinearProbing::LinearProbing(std::size_t capacity, HashFunction hash)
    : slots_(capacity), hash_(hash) {
    if (capacity == 0 || hash == nullptr) {
        throw std::invalid_argument("A hash table needs a positive capacity and a hash function");
    }
}

LinearProbing::SearchResult LinearProbing::search(std::string_view key) const {
    const auto capacity = slots_.size();
    std::size_t index = hash_(key) % capacity;
    for (std::size_t comparisons = 0; comparisons < capacity; ++comparisons) {
        const auto& slot = slots_[index];
        if (!slot) {
            return {index, comparisons};
        }
        if (slot->key == key) {
            return {index, comparisons + 1};
        }
        index = (index + 1) % capacity;
    }
    return {capacity, capacity};
}

std::size_t LinearProbing::insert(std::string_view key, Value value) {
    const auto [index, comparisons] = search(key);
    if (index == slots_.size()) {
        throw std::overflow_error("Linear probing table is full");
    }

    auto& slot = slots_[index];
    if (slot) {
        slot->value = value;
    } else {
        slot.emplace(detail::Entry{std::string{key}, value});
    }
    return comparisons;
}

LookupResult LinearProbing::find(std::string_view key) const {
    const auto [index, comparisons] = search(key);
    if (index < slots_.size() && slots_[index]) {
        return {slots_[index]->value, comparisons};
    }
    return {std::nullopt, comparisons};
}

}  // namespace t14
