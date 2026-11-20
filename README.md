# Hash Tables Under Pressure

T14 investigates how table load, collision strategy, and hash quality affect edge and vertex lookups in a Wikipedia hyperlink graph. The C++17 program implements **separate chaining** and **linear probing** with full-key **FNV-1a** or a deliberately weak prefix hash.

Naida Gachabayova and Hasan Abbasov · Advanced Data Structures and Algorithms · UFAZ

## Build and see the prototype

Use a C++17 compiler and GNU Make. The data and experiment scripts use Python 3 with the standard library. The benchmark runner uses Linux to enforce its address-space and wall-time limits.

```sh
make all test
./build/t14 demo tests/fixtures/tiny_graph linear fnv 80 Azerbaijan Baku 'Caspian Sea'
./build/t14 demo tests/fixtures/tiny_graph chaining prefix 80 Baku Azerbaijan
```

The first path is accepted. The second has known titles and a missing directed link. The output gives title and edge lookup counts and stored-key comparisons.

In the ten-slot unit test, `A`, `B`, `C`, and `D` start at positions 2, 3, 4, and 2. A missing key `X` starts at 2. Chaining compares `A` and `D` in bucket 2. Linear probing compares all four keys and stops at the empty slot. The miss costs **2 and 4 comparisons**, respectively.

## Obtain the graph and check correctness

```sh
python3 scripts/get_wikispeedia.py
./build/t14 verify data/wikispeedia
```

The download script verifies Stanford's original archive and installs only its title and link files under `data/wikispeedia`. For an offline machine, pass `--archive /path/to/wikispeedia_paths-and-graph.tar.gz` to use a copy of the same archive. The full snapshot contains **4,604 articles and 119,882 directed links**. The archive can be obtained from the [Stanford SNAP dataset page](https://snap.stanford.edu/data/wikispeedia.html).

The unit tests cover the hand trace, UTF-8 title decoding, directed pair encoding, updates, and wrap-around. The real-data check verifies every stored key at 90% load in all four configurations and compares graph path outcomes with independent ordered containers.

## Reproduce the experiment

```sh
python3 scripts/run_experiment.py pilot --output build/reproduction-pilot
python3 scripts/run_experiment.py main --output build/reproduction-main
```

Run from the repository root and choose fresh output directories. The runner builds and verifies the C++ program before each phase. It records every trial, all timing samples, per-trial probe distributions, the environment, and the hash of the frozen configuration. See the [checkpoint protocol](experiment/PROTOCOL.md) for exact seeds, timing boundaries, counters, workloads, caps, and predictions.

## Interfaces and complexity

| Component | Interface and cost |
| --- | --- |
| Hash functions | Accept a byte-string view and return a 64-bit unsigned hash. Both take O(L) time for a key of L bytes. |
| Separate chaining | `insert` adds or replaces a value and `find` returns an optional value. Both report comparisons. Under uniform hashing they take O(1 + α) expected key comparisons, with O(n) worst case. |
| Linear probing | The same interface scans forward with wrap-around. It rejects a fresh insertion if full. Under independent uniform homes, hit cost grows as O(1/(1 − α)) and miss cost as O(1/(1 − α)²). At worst it examines all n stored keys. |
| Graph loader and key encoding | `load_graph(directory)` parses named vertices and directed links using ordered containers. It takes O((V + E) log(V + E)) key operations plus title decoding. `encode_edge` writes the two ordered 32-bit IDs into eight bytes in O(1). |
| Path validation | `validate_path(vertices, edges, titles)` returns the status, failure position, and separate title and edge counters. A path of k known titles uses k title lookups and at most k − 1 edge lookups, with O(k) temporary ID storage. |

One probe is one stored-key equality comparison. An empty position contributes zero comparisons. Hashing and key equality can each depend on the number of bytes. Both tables use O(n + m) storage for n entries and m positions, plus the key bytes.

## Sources

- [Stanford SNAP Wikispeedia](https://snap.stanford.edu/data/wikispeedia.html). Robert West and Jure Leskovec, *Human Wayfinding in Information Networks*, WWW 2012. Robert West, Joelle Pineau and Doina Precup, *Wikispeedia*, IJCAI 2009.
- [CMU hashing notes](https://www.cs.cmu.edu/afs/cs/academic/class/15210-f14/www/lectures/hash.pdf), separate chaining. [Princeton hashing lecture](https://www.cs.princeton.edu/courses/archive/fall18/cos226/lectures/34HashTables.pdf), Knuth's linear-probing analysis.
- [RFC 9923](https://www.rfc-editor.org/rfc/rfc9923.html), the 64-bit FNV-1a recurrence and constants.
