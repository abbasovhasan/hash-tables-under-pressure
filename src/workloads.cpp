#include "workloads.hpp"

#include <map>
#include <numeric>
#include <random>
#include <set>

namespace t14 {
namespace {

class Sampler {
public:
    explicit Sampler(std::uint64_t seed) : engine_(seed) {}

    std::size_t index(std::size_t bound) {
        // Reject the remainder so every result in [0, bound) is equally likely.
        const auto limit = engine_.max() - (engine_.max() % bound);
        auto draw = engine_();
        while (draw >= limit) {
            draw = engine_();
        }
        return static_cast<std::size_t>(draw % bound);
    }

    Edge edge(std::size_t vertex_count) {
        return {static_cast<Value>(index(vertex_count)), static_cast<Value>(index(vertex_count))};
    }

    std::string name(std::size_t length) {
        constexpr std::string_view alphabet =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string bytes(length, ' ');
        for (auto& byte : bytes) {
            byte = alphabet[index(alphabet.size())];
        }
        return bytes;
    }

private:
    std::mt19937_64 engine_;
};

void prepare_vertex_keys(KeyWorkload& workload, const Graph& graph, Domain domain,
                         std::size_t query_count, Sampler& key_sampler, Sampler& miss_sampler) {
    std::set<std::string> present;
    workload.keys.reserve(graph.titles.size());
    for (const auto& title : graph.titles) {
        auto key = title;
        if (domain == Domain::random) {
            do {
                key = key_sampler.name(title.size());
            } while (present.count(key) != 0);
        }
        present.insert(key);
        workload.keys.push_back(std::move(key));
    }

    for (std::size_t i = 0; i < query_count; ++i) {
        const auto length = graph.titles[miss_sampler.index(graph.titles.size())].size();
        auto key = miss_sampler.name(length);
        while (present.count(key) != 0) {
            key = miss_sampler.name(length);
        }
        workload.misses.push_back({std::move(key), std::nullopt});
    }
}

void prepare_edge_keys(KeyWorkload& workload, const Graph& graph, Domain domain,
                       std::size_t query_count, Sampler& key_sampler, Sampler& miss_sampler) {
    const auto vertex_count = graph.titles.size();
    if (static_cast<std::uint64_t>(graph.edges.size()) >=
        static_cast<std::uint64_t>(vertex_count) * vertex_count) {
        throw std::invalid_argument("The edge universe needs at least one absent edge");
    }

    std::set<Edge> present;
    workload.keys.reserve(graph.edges.size());
    for (const auto& edge : graph.edges) {
        auto key = edge;
        if (domain == Domain::random) {
            do {
                key = key_sampler.edge(vertex_count);
            } while (present.count(key) != 0);
        }
        present.insert(key);
        workload.keys.push_back(encode_edge(key));
    }

    for (std::size_t i = 0; i < query_count; ++i) {
        auto key = miss_sampler.edge(vertex_count);
        while (present.count(key) != 0) {
            key = miss_sampler.edge(vertex_count);
        }
        workload.misses.push_back({encode_edge(key), std::nullopt});
    }
}

}  // namespace

KeyWorkload make_key_workload(const Graph& graph, IndexKind kind, Domain domain,
                              std::uint64_t seed, std::size_t query_count) {
    const auto kind_offset = kind == IndexKind::vertex ? 0ULL : 100000ULL;
    Sampler key_sampler{seed + kind_offset + 1000};
    Sampler miss_sampler{seed + kind_offset + 2000};
    Sampler hit_sampler{seed + kind_offset + 3000};
    Sampler order_sampler{seed + kind_offset + 4000};

    KeyWorkload workload;
    workload.misses.reserve(query_count);
    if (kind == IndexKind::vertex) {
        prepare_vertex_keys(workload, graph, domain, query_count, key_sampler, miss_sampler);
    } else {
        prepare_edge_keys(workload, graph, domain, query_count, key_sampler, miss_sampler);
    }

    workload.insertion_order.resize(workload.keys.size());
    std::iota(workload.insertion_order.begin(), workload.insertion_order.end(), std::size_t{0});
    for (auto remaining = workload.insertion_order.size(); remaining > 1; --remaining) {
        std::swap(workload.insertion_order[remaining - 1],
                  workload.insertion_order[order_sampler.index(remaining)]);
    }

    workload.hits.reserve(query_count);
    for (std::size_t i = 0; i < query_count; ++i) {
        const auto key_index = hit_sampler.index(workload.keys.size());
        const Value expected = kind == IndexKind::vertex ? static_cast<Value>(key_index) : 1;
        workload.hits.push_back({workload.keys[key_index], expected});
    }
    return workload;
}

std::array<PathBatch, 3> make_path_batches(const Graph& graph, std::uint64_t seed,
                                           std::size_t paths_per_outcome) {
    std::vector<std::vector<Value>> outgoing(graph.titles.size());
    for (const auto& [source, target] : graph.edges) {
        outgoing[source].push_back(target);
    }
    std::vector<Edge> eligible;
    for (const auto& edge : graph.edges) {
        const auto degree = outgoing[edge.second].size();
        if (degree > 0 && degree < graph.titles.size()) {
            eligible.push_back(edge);
        }
    }
    if (eligible.empty()) {
        throw std::invalid_argument("The graph needs two-hop walks with possible missing second links");
    }

    const std::set<Edge> present(graph.edges.begin(), graph.edges.end());
    Sampler walk_sampler{seed + 200000};
    Sampler corrupt_sampler{seed + 210000};
    std::array<PathBatch, 3> batches{{
        {PathStatus::accepted, {}}, {PathStatus::unknown_title, {}}, {PathStatus::missing_edge, {}}
    }};
    for (auto& batch : batches) {
        batch.paths.reserve(paths_per_outcome);
    }
    for (std::size_t i = 0; i < paths_per_outcome; ++i) {
        const auto [start, middle] = eligible[walk_sampler.index(eligible.size())];
        const auto end = outgoing[middle][walk_sampler.index(outgoing[middle].size())];
        auto absent = static_cast<Value>(corrupt_sampler.index(graph.titles.size()));
        while (present.count({middle, absent}) != 0) {
            absent = static_cast<Value>(corrupt_sampler.index(graph.titles.size()));
        }

        const auto& first = graph.titles[start];
        const auto& second = graph.titles[middle];
        const auto& third = graph.titles[end];
        batches[0].paths.push_back({first, second, third});
        batches[1].paths.push_back({first, second, "[unknown] " + third});
        batches[2].paths.push_back({first, second, graph.titles[absent]});
    }
    return batches;
}

void verify_path_batches(const Graph& graph, const std::array<PathBatch, 3>& batches) {
    std::map<std::string, Value> ids;
    for (std::size_t index = 0; index < graph.titles.size(); ++index) {
        ids.emplace(graph.titles[index], static_cast<Value>(index));
    }
    const std::set<Edge> edges(graph.edges.begin(), graph.edges.end());

    for (const auto& batch : batches) {
        for (const auto& path : batch.paths) {
            const auto first = ids.find(path[0]);
            const auto middle = ids.find(path[1]);
            const auto last = ids.find(path[2]);
            if (first == ids.end() || middle == ids.end() ||
                edges.count({first->second, middle->second}) != 1) {
                throw std::runtime_error("The path oracle rejected the first hop");
            }
            auto expected = PathStatus::unknown_title;
            if (last != ids.end()) {
                expected = edges.count({middle->second, last->second}) != 0
                               ? PathStatus::accepted : PathStatus::missing_edge;
            }
            if (batch.expected != expected) {
                throw std::runtime_error("The path oracle rejected a generated outcome");
            }
        }
    }
}

}  // namespace t14
