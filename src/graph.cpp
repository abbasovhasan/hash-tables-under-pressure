#include "graph.hpp"

#include <fstream>
#include <limits>
#include <map>
#include <set>

namespace t14 {
namespace {

int hex_digit(char digit) {
    if (digit >= '0' && digit <= '9') {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f') {
        return digit - 'a' + 10;
    }
    if (digit >= 'A' && digit <= 'F') {
        return digit - 'A' + 10;
    }
    return -1;
}

std::string decode_title(std::string_view key) {
    std::string title;
    title.reserve(key.size());
    for (std::size_t index = 0; index < key.size(); ++index) {
        const char byte = key[index];
        if (byte == '%') {
            if (key.size() - index < 3) {
                throw std::runtime_error("Incomplete percent escape in article title");
            }
            const int high = hex_digit(key[index + 1]);
            const int low = hex_digit(key[index + 2]);
            if (high < 0 || low < 0) {
                throw std::runtime_error("Invalid percent escape in article title");
            }
            title.push_back(static_cast<char>(16 * high + low));
            index += 2;
        } else if (byte == '_' || byte == '+') {
            title.push_back(' ');
        } else {
            title.push_back(byte);
        }
    }
    if (title.empty()) {
        throw std::runtime_error("Empty article title");
    }
    return title;
}

template <typename ReadRow>
void read_rows(const std::filesystem::path& file, ReadRow read_row) {
    std::ifstream input{file};
    if (!input) {
        throw std::runtime_error("Cannot open " + file.string());
    }
    std::string row;
    std::size_t number = 0;
    while (std::getline(input, row)) {
        ++number;
        if (!row.empty() && row.back() == '\r') {
            row.pop_back();
        }
        if (row.empty() || row.front() == '#') {
            continue;
        }
        try {
            read_row(row);
        } catch (const std::runtime_error& error) {
            throw std::runtime_error(file.string() + " line " + std::to_string(number) +
                                     " (" + error.what() + ")");
        }
    }
    if (input.bad()) {
        throw std::runtime_error("I/O error reading " + file.string());
    }
}

}  // namespace

Graph load_graph(const std::filesystem::path& directory) {
    Graph graph;
    std::map<std::string, Value> ids;
    read_rows(directory / "articles.tsv", [&](std::string_view row) {
        if (graph.titles.size() > std::numeric_limits<Value>::max() ||
            row.find('\t') != std::string_view::npos) {
            throw std::runtime_error("Invalid article record");
        }
        auto title = decode_title(row);
        if (!ids.emplace(title, static_cast<Value>(graph.titles.size())).second) {
            throw std::runtime_error("Duplicate article title " + title);
        }
        graph.titles.push_back(std::move(title));
    });

    std::set<Edge> unique_edges;
    read_rows(directory / "links.tsv", [&](std::string_view row) {
        const auto tab = row.find('\t');
        if (tab == std::string_view::npos || row.find('\t', tab + 1) != std::string_view::npos) {
            throw std::runtime_error("Expected exactly two link endpoints");
        }
        const auto source = ids.find(decode_title(row.substr(0, tab)));
        const auto target = ids.find(decode_title(row.substr(tab + 1)));
        if (source == ids.end() || target == ids.end()) {
            throw std::runtime_error("Link references an unknown article");
        }
        const Edge edge{source->second, target->second};
        if (!unique_edges.insert(edge).second) {
            throw std::runtime_error("Duplicate directed link");
        }
        graph.edges.push_back(edge);
    });
    if (graph.titles.empty() || graph.edges.empty()) {
        throw std::runtime_error("The graph must contain articles and directed links");
    }
    return graph;
}

std::string encode_edge(Edge edge) {
    const auto [source, destination] = edge;
    const auto packed = (static_cast<std::uint64_t>(source) << 32) | destination;
    unsigned char bytes[8];
    for (std::size_t index = 0; index < sizeof(bytes); ++index) {
        bytes[index] = static_cast<unsigned char>(packed >> (8 * (sizeof(bytes) - index - 1)));
    }
    return {reinterpret_cast<const char*>(bytes), sizeof(bytes)};
}

std::string_view path_status_name(PathStatus status) {
    switch (status) {
        case PathStatus::accepted: return "accepted";
        case PathStatus::unknown_title: return "unknown_title";
        case PathStatus::missing_edge: return "missing_edge";
    }
    throw std::logic_error("Unknown path status");
}

}  // namespace t14
