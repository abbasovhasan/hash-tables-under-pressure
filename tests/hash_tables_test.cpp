#include "graph.hpp"

#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

void check(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string{message});
    }
}

std::uint64_t example_hash(std::string_view key) {
    if (key == "B") {
        return 3;
    }
    if (key == "C") {
        return 4;
    }
    return 2;
}

void test_hand_trace() {
    t14::SeparateChaining chaining{10, example_hash};
    t14::LinearProbing linear{10, example_hash};

    check(chaining.find("X").key_comparisons == 0, "Empty bucket should cost zero comparisons");
    check(linear.find("X").key_comparisons == 0, "Empty slot should cost zero comparisons");

    for (const auto key : {"A", "B", "C"}) {
        check(chaining.insert(key, 1) == 0, "First insert in a bucket should cost zero comparisons");
        check(linear.insert(key, 1) == 0, "Insert at an empty home slot should cost zero comparisons");
    }
    check(chaining.insert("D", 2) == 1, "Chaining should compare D with A");
    check(linear.insert("D", 2) == 3, "Linear probing should compare D with A, B, and C");

    const auto chain_hit = chaining.find("D");
    const auto linear_hit = linear.find("D");
    check(chain_hit.value == 2 && chain_hit.key_comparisons == 2, "Wrong chaining hit");
    check(linear_hit.value == 2 && linear_hit.key_comparisons == 4, "Wrong linear probing hit");

    const auto chain_miss = chaining.find("X");
    const auto linear_miss = linear.find("X");
    check(!chain_miss.value && chain_miss.key_comparisons == 2, "Wrong chaining miss");
    check(!linear_miss.value && linear_miss.key_comparisons == 4, "Wrong linear probing miss");
    std::cout << "Ten-slot trace for missing X: " << chain_miss.key_comparisons
              << " comparisons with chaining, " << linear_miss.key_comparisons
              << " with linear probing.\n";
}

std::uint64_t last_slot(std::string_view) {
    return 2;
}

void test_full_table() {
    t14::LinearProbing linear{3, last_slot};
    for (const auto key : {"A", "B", "C"}) {
        linear.insert(key, 1);
    }
    const auto wrapped = linear.find("B");
    check(wrapped.value == 1 && wrapped.key_comparisons == 2, "Lookup should wrap to slot zero");

    const auto miss = linear.find("X");
    check(!miss.value && miss.key_comparisons == 3, "A full-table miss should stop after one pass");
    bool rejected = false;
    try {
        linear.insert("X", 2);
    } catch (const std::overflow_error&) {
        rejected = true;
    }
    check(rejected, "A full table should reject a new key");
    check(linear.insert("B", 0) == 2 && linear.find("B").value == 0,
          "Updating an existing key should still work in a full table");
}

template <typename Table>
void check_against_ordered_map(t14::HashFunction hash) {
    Table table{11, hash};
    std::map<std::string, t14::Value> expected;
    const std::string binary_key{"Baku\0Baku", 9};

    const std::pair<std::string, t14::Value> trace[] = {
        {"", 9}, {"Baku", 0}, {"Azerbaijan", 1}, {"Caspian Sea", 2},
        {binary_key, 3}, {"Baku", 4}, {"X", 0}
    };
    for (const auto& [key, value] : trace) {
        expected.insert_or_assign(key, value);
        table.insert(key, value);
    }
    for (const auto& [key, value] : expected) {
        check(table.find(key).value == value, "Table disagrees with the ordered map");
    }
    check(!table.find("Bakku").value, "Unexpected value for an unknown title");
}

void test_hash_functions() {
    check(t14::fnv1a("") == 0xcbf29ce484222325ULL, "Wrong FNV-1a offset basis");
    check(t14::fnv1a("hello") == 0xa430d84680aabd0bULL, "Wrong FNV-1a for hello");
    check(t14::prefix_hash("ABCD") == t14::prefix_hash("ABEF"),
          "The prefix hash should ignore the second half of the key");
    check(t14::fnv1a("ABCD") != t14::fnv1a("ABEF"), "Full-key hash should distinguish this pair");
}

template <typename Table>
void test_graph_paths(const t14::Graph& graph, t14::HashFunction hash) {
    Table vertices{7, hash};
    Table links{7, hash};
    for (std::size_t i = 0; i < graph.titles.size(); ++i) {
        vertices.insert(graph.titles[i], static_cast<t14::Value>(i));
    }
    for (const auto& edge : graph.edges) {
        links.insert(t14::encode_edge(edge), 1);
    }
    const auto valid = t14::validate_path(vertices, links, {"Azerbaijan", "Baku", "Caspian Sea"});
    check(valid.status == t14::PathStatus::accepted && valid.vertices.calls == 3 &&
              valid.edges.calls == 2,
          "The valid path should check three titles and two edges");
    const auto wrong_direction = t14::validate_path(vertices, links, {"Baku", "Azerbaijan"});
    check(wrong_direction.status == t14::PathStatus::missing_edge &&
              wrong_direction.failure_index == 1 && wrong_direction.edges.calls == 1,
          "A reversed edge should be absent");
    const auto unknown = t14::validate_path(vertices, links, {"Baku", "Bakku", "Caspian Sea"});
    check(unknown.status == t14::PathStatus::unknown_title && unknown.failure_index == 1 &&
              unknown.vertices.calls == 2 && unknown.edges.calls == 0,
          "An unknown title should stop validation before the edge checks");
}

void test_graph() {
    const auto graph = t14::load_graph("tests/fixtures/tiny_graph");
    const std::vector<std::string> expected_titles{"Azerbaijan", "Baku", "Caspian Sea", "Étage"};
    const std::vector<t14::Edge> expected_edges{{0, 1}, {1, 2}};
    check(graph.titles == expected_titles && graph.edges == expected_edges,
          "Graph loader changed a title, ID, or direction");
    const std::string expected_bytes{"\x00\x01\x02\x03\xF0\xF1\xF2\xF3", 8};
    check(t14::encode_edge({0x00010203U, 0xF0F1F2F3U}) == expected_bytes,
          "An edge key should store two ordered, big-endian uint32 IDs");
    check(t14::prefix_hash(t14::encode_edge({0, 1})) == t14::prefix_hash(t14::encode_edge({0, 2})),
          "Edges from the same source should collide under the prefix hash");
    for (const auto hash : {t14::fnv1a, t14::prefix_hash}) {
        test_graph_paths<t14::SeparateChaining>(graph, hash);
        test_graph_paths<t14::LinearProbing>(graph, hash);
    }
}

}  // namespace

int main() {
    try {
        test_hash_functions();
        test_hand_trace();
        test_full_table();
        test_graph();
        for (const auto hash : {t14::fnv1a, t14::prefix_hash}) {
            check_against_ordered_map<t14::SeparateChaining>(hash);
            check_against_ordered_map<t14::LinearProbing>(hash);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "All hash-table checks passed.\n";
}
