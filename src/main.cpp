#include "workloads.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>

namespace {

using namespace t14;

struct Trial {
    std::uint64_t seed;
    std::size_t load_percent;
    std::size_t queries;
    std::size_t repeats;
    std::size_t paths_per_outcome;
};

std::size_t table_capacity(std::size_t keys, std::size_t load_percent) {
    if (keys > (std::numeric_limits<std::size_t>::max() - 99) / 100) {
        throw std::overflow_error("Too many keys to compute capacity");
    }
    return (keys * 100 + load_percent - 1) / load_percent;
}

Value stored_value(IndexKind kind, std::size_t key_index) {
    return kind == IndexKind::vertex ? static_cast<Value>(key_index) : 1;
}

struct BuildStats {
    double mean_insert_comparisons;
    std::size_t occupied_homes;
    std::size_t max_home;
};

template <typename Table>
struct BuiltIndex {
    Table table;
    std::size_t capacity;
    BuildStats build;
};

template <typename Table>
BuiltIndex<Table> build_index(const KeyWorkload& workload, IndexKind kind,
                              HashFunction hash, std::size_t load_percent) {
    const auto capacity = table_capacity(workload.keys.size(), load_percent);
    Table table{capacity, hash};
    std::vector<std::size_t> home_counts(capacity, 0);
    std::uint64_t comparisons = 0;
    for (const auto index : workload.insertion_order) {
        const auto& key = workload.keys[index];
        comparisons += table.insert(key, stored_value(kind, index));
        ++home_counts[hash(key) % capacity];
    }
    const auto used = std::count_if(home_counts.begin(), home_counts.end(),
                                    [](std::size_t count) { return count > 0; });
    return {std::move(table), capacity,
            {static_cast<double>(comparisons) / static_cast<double>(workload.keys.size()),
             static_cast<std::size_t>(used), *std::max_element(home_counts.begin(), home_counts.end())}};
}

template <typename Number>
double quantile(const std::vector<Number>& sorted, double p) {
    const auto position = p * static_cast<double>(sorted.size() - 1);
    const auto lower = static_cast<std::size_t>(position);
    const auto upper = std::min(lower + 1, sorted.size() - 1);
    const double a = static_cast<double>(sorted[lower]);
    const double b = static_cast<double>(sorted[upper]);
    return a + (position - static_cast<double>(lower)) * (b - a);
}

void print_probe_distribution(std::vector<std::size_t> samples) {
    std::sort(samples.begin(), samples.end());
    const auto total = std::accumulate(samples.begin(), samples.end(), std::uint64_t{0});
    std::cout << static_cast<double>(total) / static_cast<double>(samples.size())
              << ',' << quantile(samples, 0.25) << ',' << quantile(samples, 0.5)
              << ',' << quantile(samples, 0.75) << ',' << quantile(samples, 0.95);
}

template <typename Pass>
void time_pass(std::size_t repeats, std::size_t operations, Pass run) {
    using Clock = std::chrono::steady_clock;
    const auto warmup_checksum = run();
    std::vector<double> samples;
    samples.reserve(repeats);
    for (std::size_t i = 0; i < repeats; ++i) {
        const auto start = Clock::now();
        const auto checksum = run();
        const auto stop = Clock::now();
        if (checksum != warmup_checksum) {
            throw std::runtime_error("Timed replay did not match the warm-up");
        }
        const auto elapsed = std::chrono::duration<double, std::nano>(stop - start).count();
        samples.push_back(elapsed / static_cast<double>(operations));
    }
    auto sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    std::cout << ',' << quantile(sorted, 0.5) << ',' << quantile(sorted, 0.25)
              << ',' << quantile(sorted, 0.75) << ',';
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (i > 0) {
            std::cout << '|';
        }
        std::cout << samples[i];
    }
    std::cout << '\n';
}

template <typename Table>
void measure_lookups(const BuiltIndex<Table>& index, const KeyWorkload& workload,
                     IndexKind kind, Domain domain, std::size_t repeats) {
    const auto n = workload.keys.size();
    for (const bool hit : {true, false}) {
        const auto& queries = hit ? workload.hits : workload.misses;
        std::vector<std::size_t> comparisons;
        comparisons.reserve(queries.size());
        for (const auto& query : queries) {
            const auto answer = index.table.find(query.key);
            if (answer.value != query.expected) {
                throw std::runtime_error("A lookup did not match its reference answer");
            }
            comparisons.push_back(answer.key_comparisons);
        }
        const auto& build = index.build;
        std::cout << "lookup," << (domain == Domain::real ? "real" : "random")
                  << ',' << (kind == IndexKind::vertex ? "vertex" : "edge")
                  << ',' << (hit ? "hit" : "miss") << ',' << n << ',' << index.capacity
                  << ',' << static_cast<double>(n) / static_cast<double>(index.capacity)
                  << ',' << queries.size() << ',' << build.mean_insert_comparisons
                  << ',' << build.occupied_homes << ',' << build.max_home << ',';
        print_probe_distribution(std::move(comparisons));
        time_pass(repeats, queries.size(), [&] {
            std::uint64_t checksum = 0;
            for (const auto& query : queries) {
                const auto answer = index.table.find(query.key);
                checksum += answer.key_comparisons;
                checksum += answer.value.value_or(0);
            }
            return checksum;
        });
    }
}

template <typename Table>
void measure_paths(const Graph& graph, const BuiltIndex<Table>& vertices, const BuiltIndex<Table>& edges,
                   const std::array<PathBatch, 3>& batches, std::size_t repeats) {
    for (const auto& batch : batches) {
        LookupCounts vertex_total;
        LookupCounts edge_total;
        std::vector<std::size_t> comparisons;
        comparisons.reserve(batch.paths.size());
        for (const auto& path : batch.paths) {
            const auto answer = validate_path(vertices.table, edges.table, path);
            if (answer.status != batch.expected ||
                (answer.status != PathStatus::accepted && answer.failure_index != 2)) {
                throw std::runtime_error("A path did not match its reference outcome");
            }
            vertex_total.calls += answer.vertices.calls;
            vertex_total.comparisons += answer.vertices.comparisons;
            edge_total.calls += answer.edges.calls;
            edge_total.comparisons += answer.edges.comparisons;
            comparisons.push_back(answer.vertices.comparisons + answer.edges.comparisons);
        }
        std::cout << "graph," << path_status_name(batch.expected) << ',' << batch.paths.size()
                  << ',' << vertices.capacity << ',' << edges.capacity
                  << ',' << static_cast<double>(graph.titles.size()) / static_cast<double>(vertices.capacity)
                  << ',' << static_cast<double>(graph.edges.size()) / static_cast<double>(edges.capacity)
                  << ',' << vertex_total.calls << ',' << vertex_total.comparisons
                  << ',' << edge_total.calls << ',' << edge_total.comparisons << ',';
        print_probe_distribution(std::move(comparisons));
        time_pass(repeats, batch.paths.size(), [&] {
            std::uint64_t checksum = 0;
            for (const auto& path : batch.paths) {
                const auto answer = validate_path(vertices.table, edges.table, path);
                checksum += answer.vertices.comparisons + answer.edges.comparisons;
                checksum += static_cast<std::uint64_t>(answer.status);
            }
            return checksum;
        });
    }
}

template <typename Table>
void run_trial(const Graph& graph, HashFunction hash, const Trial& trial) {
    const auto real_vertices = make_key_workload(graph, IndexKind::vertex, Domain::real, trial.seed, trial.queries);
    const auto real_edges = make_key_workload(graph, IndexKind::edge, Domain::real, trial.seed, trial.queries);
    const auto vertex_index = build_index<Table>(real_vertices, IndexKind::vertex, hash, trial.load_percent);
    const auto edge_index = build_index<Table>(real_edges, IndexKind::edge, hash, trial.load_percent);
    const auto paths = make_path_batches(graph, trial.seed, trial.paths_per_outcome);
    verify_path_batches(graph, paths);
    measure_lookups(vertex_index, real_vertices, IndexKind::vertex, Domain::real, trial.repeats);
    measure_lookups(edge_index, real_edges, IndexKind::edge, Domain::real, trial.repeats);
    measure_paths(graph, vertex_index, edge_index, paths, trial.repeats);

    for (const auto kind : {IndexKind::vertex, IndexKind::edge}) {
        const auto random_keys = make_key_workload(graph, kind, Domain::random, trial.seed, trial.queries);
        const auto index = build_index<Table>(random_keys, kind, hash, trial.load_percent);
        measure_lookups(index, random_keys, kind, Domain::random, trial.repeats);
    }
}

template <typename Table>
void verify_indexes(const KeyWorkload& vertices, const KeyWorkload& edges,
                    const std::array<PathBatch, 3>& paths, HashFunction hash) {
    const auto vertex_index = build_index<Table>(vertices, IndexKind::vertex, hash, 90);
    const auto edge_index = build_index<Table>(edges, IndexKind::edge, hash, 90);
    for (std::size_t i = 0; i < vertices.keys.size(); ++i) {
        if (vertex_index.table.find(vertices.keys[i]).value != i) {
            throw std::runtime_error("A graph vertex is absent or has the wrong ID");
        }
    }
    for (const auto& key : edges.keys) {
        if (edge_index.table.find(key).value != 1) {
            throw std::runtime_error("A graph edge is absent");
        }
    }
    for (const auto& query : vertices.misses) {
        if (vertex_index.table.find(query.key).value) {
            throw std::runtime_error("The vertex index found an absent key");
        }
    }
    for (const auto& query : edges.misses) {
        if (edge_index.table.find(query.key).value) {
            throw std::runtime_error("The edge index found an absent key");
        }
    }
    for (const auto& batch : paths) {
        for (const auto& path : batch.paths) {
            const auto answer = validate_path(vertex_index.table, edge_index.table, path);
            if (answer.status != batch.expected ||
                (answer.status != PathStatus::accepted && answer.failure_index != 2)) {
                throw std::runtime_error("A graph path failed its independent check");
            }
        }
    }
}

void verify_graph(const Graph& graph) {
    constexpr std::uint64_t verify_seed = 1400;
    const auto vertices = make_key_workload(graph, IndexKind::vertex, Domain::real, verify_seed, 256);
    const auto edges = make_key_workload(graph, IndexKind::edge, Domain::real, verify_seed, 256);
    const auto paths = make_path_batches(graph, verify_seed, 256);
    verify_path_batches(graph, paths);
    for (const auto hash : {fnv1a, prefix_hash}) {
        verify_indexes<SeparateChaining>(vertices, edges, paths, hash);
        verify_indexes<LinearProbing>(vertices, edges, paths, hash);
    }
    std::cout << "Verified " << graph.titles.size() << " titles, " << graph.edges.size()
              << " directed links, 512 absent keys and 768 graph paths in all four configurations.\n";
}

template <typename Table>
void demo_path(const Graph& graph, HashFunction hash, std::size_t load_percent,
               const std::vector<std::string>& path) {
    Table vertices{table_capacity(graph.titles.size(), load_percent), hash};
    Table edges{table_capacity(graph.edges.size(), load_percent), hash};
    for (std::size_t i = 0; i < graph.titles.size(); ++i) {
        vertices.insert(graph.titles[i], static_cast<Value>(i));
    }
    for (const auto& edge : graph.edges) {
        edges.insert(encode_edge(edge), 1);
    }
    const auto answer = validate_path(vertices, edges, path);
    std::cout << path_status_name(answer.status);
    if (answer.status != PathStatus::accepted) {
        std::cout << " at path position " << answer.failure_index + 1;
    }
    std::cout << "\nTitle lookups: " << answer.vertices.calls << ", key comparisons: "
              << answer.vertices.comparisons << "\nLink lookups: " << answer.edges.calls
              << ", key comparisons: " << answer.edges.comparisons << '\n';
}

std::uint64_t parse_number(std::string_view text) {
    std::uint64_t result = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    if (error != std::errc{} || end != text.data() + text.size()) {
        throw std::invalid_argument("Invalid unsigned integer " + std::string{text});
    }
    return result;
}

std::size_t parse_count(std::string_view text) {
    const auto count = parse_number(text);
    if (count == 0 || count > std::numeric_limits<std::size_t>::max()) {
        throw std::invalid_argument("Counts must be positive and fit in size_t");
    }
    return static_cast<std::size_t>(count);
}

int run(int argc, char** argv) {
    if (argc < 3) {
        throw std::invalid_argument(
            "Usage: t14 verify DATASET | t14 demo DATASET STRATEGY HASH LOAD TITLE [TITLE...] | "
            "t14 trial DATASET STRATEGY HASH LOAD SEED QUERIES REPEATS PATHS");
    }
    const std::string_view command = argv[1];
    if (command == "verify" && argc == 3) {
        verify_graph(load_graph(argv[2]));
        return 0;
    }
    if ((command != "trial" || argc != 10) && (command != "demo" || argc < 7)) {
        throw std::invalid_argument("Invalid command or argument count. Run t14 for usage.");
    }

    const std::string_view strategy = argv[3];
    const std::string_view hash_name = argv[4];
    if (strategy != "chaining" && strategy != "linear") {
        throw std::invalid_argument("Strategy must be chaining or linear");
    }
    if (hash_name != "fnv" && hash_name != "prefix") {
        throw std::invalid_argument("Hash must be fnv or prefix");
    }
    const auto load_percent = parse_count(argv[5]);
    if (load_percent >= 100) {
        throw std::invalid_argument("Load percentage must be in [1, 99]");
    }
    const auto hash = hash_name == "fnv" ? fnv1a : prefix_hash;
    const auto graph = load_graph(argv[2]);
    if (command == "demo") {
        const std::vector<std::string> titles(argv + 6, argv + argc);
        if (strategy == "chaining") {
            demo_path<SeparateChaining>(graph, hash, load_percent, titles);
        } else {
            demo_path<LinearProbing>(graph, hash, load_percent, titles);
        }
        return 0;
    }

    const Trial trial{parse_number(argv[6]), load_percent, parse_count(argv[7]),
                      parse_count(argv[8]), parse_count(argv[9])};
    std::cout << std::setprecision(12);
    if (strategy == "chaining") {
        run_trial<SeparateChaining>(graph, hash, trial);
    } else {
        run_trial<LinearProbing>(graph, hash, trial);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
