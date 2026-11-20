#ifndef T14_WORKLOADS_HPP
#define T14_WORKLOADS_HPP

#include "graph.hpp"

#include <array>

namespace t14 {

enum class IndexKind { vertex, edge };
enum class Domain { real, random };

struct Query {
    std::string key;
    std::optional<Value> expected;
};

struct KeyWorkload {
    std::vector<std::string> keys;
    std::vector<std::size_t> insertion_order;
    std::vector<Query> hits;
    std::vector<Query> misses;
};

struct PathBatch {
    PathStatus expected;
    std::vector<std::vector<std::string>> paths;
};

KeyWorkload make_key_workload(const Graph& graph, IndexKind kind, Domain domain,
                              std::uint64_t seed, std::size_t query_count);
std::array<PathBatch, 3> make_path_batches(const Graph& graph, std::uint64_t seed,
                                           std::size_t paths_per_outcome);

// Evaluate candidate paths against independent ordered containers.
void verify_path_batches(const Graph& graph, const std::array<PathBatch, 3>& batches);

}  // namespace t14

#endif
