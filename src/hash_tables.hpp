#ifndef T14_HASH_TABLES_HPP
#define T14_HASH_TABLES_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace t14 {

using Value = std::uint32_t;
using HashFunction = std::uint64_t (*)(std::string_view);

struct LookupResult {
    std::optional<Value> value;
    std::size_t key_comparisons;
};

std::uint64_t fnv1a(std::string_view key) noexcept;
std::uint64_t prefix_hash(std::string_view key) noexcept;

namespace detail {
struct Entry {
    std::string key;
    Value value;
};
}

class SeparateChaining {
public:
    SeparateChaining(std::size_t capacity, HashFunction hash);

    // Insert a new key or replace an existing value. Return the key comparisons.
    std::size_t insert(std::string_view key, Value value);
    LookupResult find(std::string_view key) const;

private:
    std::vector<std::vector<detail::Entry>> buckets_;
    HashFunction hash_;
};

class LinearProbing {
public:
    LinearProbing(std::size_t capacity, HashFunction hash);

    // Insert or replace a value. Throw std::overflow_error if a new key cannot fit.
    std::size_t insert(std::string_view key, Value value);
    LookupResult find(std::string_view key) const;

private:
    struct SearchResult {
        std::size_t index;
        std::size_t key_comparisons;
    };

    SearchResult search(std::string_view key) const;

    std::vector<std::optional<detail::Entry>> slots_;
    HashFunction hash_;
};

}  // namespace t14

#endif
