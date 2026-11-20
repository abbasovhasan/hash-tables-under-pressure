#ifndef T14_GRAPH_HPP
#define T14_GRAPH_HPP

#include "hash_tables.hpp"

#include <filesystem>
#include <stdexcept>
#include <utility>

namespace t14 {

using Edge = std::pair<Value, Value>;

struct Graph {
    std::vector<std::string> titles;
    std::vector<Edge> edges;
};

// The zero-based position of a title in the source file is its vertex ID.
Graph load_graph(const std::filesystem::path& directory);
std::string encode_edge(Edge edge);

enum class PathStatus { accepted, unknown_title, missing_edge };
std::string_view path_status_name(PathStatus status);

struct LookupCounts {
    std::size_t calls = 0;
    std::size_t comparisons = 0;

    void record(LookupResult result) {
        ++calls;
        comparisons += result.key_comparisons;
    }
};

struct PathResult {
    PathStatus status = PathStatus::accepted;
    std::size_t failure_index = 0;  // Zero-based title index or missing hop's destination index.
    LookupCounts vertices;
    LookupCounts edges;
};

template <typename Table>
PathResult validate_path(const Table& vertices, const Table& edges,
                         const std::vector<std::string>& titles) {
    if (titles.empty()) {
        throw std::invalid_argument("A path needs at least one article title");
    }

    PathResult result;
    std::vector<Value> ids;
    ids.reserve(titles.size());
    for (const auto& title : titles) {
        const auto lookup = vertices.find(title);
        result.vertices.record(lookup);
        if (!lookup.value) {
            result.status = PathStatus::unknown_title;
            result.failure_index = ids.size();
            return result;
        }
        ids.push_back(*lookup.value);
    }

    for (std::size_t index = 1; index < ids.size(); ++index) {
        const auto lookup = edges.find(encode_edge({ids[index - 1], ids[index]}));
        result.edges.record(lookup);
        if (!lookup.value) {
            result.status = PathStatus::missing_edge;
            result.failure_index = index;
            return result;
        }
    }
    return result;
}

}  // namespace t14

#endif
