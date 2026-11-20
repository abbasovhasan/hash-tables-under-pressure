# T14 checkpoint protocol

## Research question and predictions

How do load factor, collision strategy, and hash quality change the number of stored keys examined by the vertex and edge indexes of a real graph?

1. **H1 · Load sensitivity.** For full-key FNV-1a, from 25% to 90% load the mean direct miss cost will increase by more in linear probing than in chaining, for each real key type.
2. **H2 · Theory on random keys.** At loads of 50%, 70%, 80%, and 90%, at least 24 of the 32 random-key, full-key comparisons with theory will be within 20% relative error. The 32 cells cover both key types, both collision strategies, and both lookup outcomes.
3. **H3 · Hash quality by key type.** At 80% load, changing from FNV-1a to the prefix hash will increase the mean real-key hit cost for both strategies. The increase in comparisons will be larger for edges than for names in each strategy.
4. **H4 · Graph structure.** At 80% load, the hit penalty from using the prefix hash will be larger for real edges than for random edges in both strategies. The prefix hash sends every outgoing edge of a vertex to the same home position, so real hubs can create heavy concentrations.

## Graph, key encoding, and interfaces

The [Wikispeedia snapshot](https://snap.stanford.edu/data/wikispeedia.html) supplies 4,604 named vertices and 119,882 directed links, including 110 self-links. Both indexes are meaningful here because path queries refer to article titles and require the direction of each hyperlink. The data download pins the SHA-256 of the source archive and both input files.

The loader reads `articles.tsv` and `links.tsv`, skips comment lines, and checks unique titles and directed edges. It decodes URL escapes into UTF-8 bytes and converts raw underscores and plus signs to spaces. Vertex IDs are zero-based positions in the article file. An edge key is the source ID followed by the destination ID, each encoded as an unsigned big-endian 32-bit integer. The vertex table maps a title to an ID, and the edge table maps a pair to the value 1.

Both custom tables expose `insert(key, value)` and `find(key)`. A duplicate insertion replaces the value. An unsuccessful lookup returns an empty optional. Separate chaining uses vectors of entries in each bucket. Linear probing checks adjacent slots with wrap-around until it finds a match, an empty slot, or has examined the entire table. The tables have fixed capacities and the linear table rejects fresh inserts when full.

Full-key [64-bit FNV-1a](https://www.rfc-editor.org/rfc/rfc9923.html) mixes all key bytes. The prefix hash applies the same recurrence to only the first half, rounded down. It therefore ignores the destination ID of every edge and the suffix of every title. Full-key FNV-1a is a candidate for good dispersion on these inputs. Its agreement with the ideal model is an empirical question.

## Fixed experiment grid

- Two collision strategies × two hashes × five target loads × five main seeds give **100 capped trials**. Each trial covers real and random vertex and edge indexes, plus three path-validation outcomes on the real graph.
- Keep the entire key set fixed over the load sweep. For each index with `n` keys, use `m = ceil(100n / p)` at target percentage `p` and compare with theory at the actual `α = n/m`. Each condition uses its seed's identical input keys, insertion permutation, and query sequence. Strategies and hashes run in shuffled order within each seed/load block.
- Random vertex controls have independent uniformly chosen characters from a 64-character alphabet, the same UTF-8 byte-length profile as the real titles, and no duplicates. Random edge controls are unique ordered pairs sampled uniformly from the same 4,604-ID universe, including possible self-links.
- Each direct trace contains 4,096 hits sampled uniformly with replacement from the stored keys and 4,096 misses. Draw absent names using the same length profile and alphabet for both domains. Draw absent edges uniformly from ordered pairs and reject any present pair.
- The graph algorithm resolves all titles and then verifies consecutive directed edges. A path stops at its first missing title or edge. Start from 512 seeded two-hop walks. Derive one unknown-title case per walk by altering the final title and one missing-link case by replacing the final title with the name of a non-neighbor of the middle vertex. Each outcome has its own batch. The walk-induced queries can weight popular edges more heavily than the uniform direct trace.
- The pilot covers the same grid with one held-out seed, 512 direct queries per status, 128 paths per outcome, and two timing repeats. Its records stay separate. Exact seeds and caps are in [protocol.json](protocol.json).

## Counters, correctness, and timing

- **One probe** is one stored-key equality comparison. It is an examined bucket entry for chaining and an examined occupied slot for linear probing. Compute each probe count without charging the hash calculation or a read of an empty bucket or slot. Report mean insertion comparisons over the whole table build, which progresses from empty to the target load. Home occupancy counts keys by their *initial* index before collision handling.
- The hand-worked ten-slot collision test expects two comparisons for a miss with chaining and four with linear probing. A hand-checked directed graph tests both failure types, UTF-8 titles, and byte encoding. An ordered map checks table behavior independently. Before timing, the full verification checks every real title and edge at 90% load in all four configurations. Ordered maps and sets check candidate graph paths, and each benchmark trace checks its expected lookup results outside the timer.
- Load inputs, build indexes, generate traces, and collect probe distributions outside the timed passes. Each batch gets one untimed warm-up followed by seven passes in the main run. A timed pass includes lookup and checksum accumulation. Graph timing also includes title resolution, edge encoding, and path control flow. Record nanoseconds per lookup or per path, with the median and all repeat values.
- Every trial runs in its own process with a 45-second wall timeout and a 512 MiB Linux address-space cap. Record elapsed wall time, exit status, and all incomplete cells. Pilot and main runs record the compiler, executable hash, data hashes, host environment, and protocol hash.

## Theory and analysis rules

| Strategy | Expected hit comparisons | Expected miss comparisons |
| --- | --- | --- |
| Chaining | `1 + (n − 1)/(2m)` | `α` |
| Linear probing | `(1 + 1/(1 − α))/2` | `(1/(1 − α)² − 1)/2` |

Chaining assumes uniform home buckets. For a miss, each of the `n` stored keys has probability `1/m` of occupying the query bucket. For a uniformly chosen hit, each of the other `n − 1` keys has probability `1/m` of sharing its bucket and precedes it in half of the averaged key pairs. The linear-probing expressions are Knuth's large-table predictions under independent uniform home slots. The classical miss count includes the terminating empty slot, so our comparison count subtracts one. Apply theory to the direct traces. Cite [CMU's hashing notes](https://www.cs.cmu.edu/afs/cs/academic/class/15210-f14/www/lectures/hash.pdf) and [Knuth's analysis in the Princeton hashing lecture](https://www.cs.princeton.edu/courses/archive/fall18/cos226/lectures/34HashTables.pdf).

- Average the per-seed mean comparison counts and report their interquartile range. For operation-level tails, report the median of the five per-seed 95th percentiles, using linear interpolation between ordered samples.
- Report the median of per-seed timing medians and the interquartile range of those medians. Compare the two strategies on matching seeds using linear/chaining timing ratios and report how many seeds favor each strategy. Judge spread by the paired ratio's interquartile range and the agreement of the five paired results.
- Define linear-probing degradation separately for each key type, data domain, and hash as the first tested load where the mean direct miss reaches **10 key comparisons**. Show the prior tested load if one exists. Report the count of seeds that reach the threshold at that point. The threshold describes the tested grid and workloads.
- Compare the prefix penalty with full-key FNV-1a in both absolute comparisons and ratios. Use the same complete seed pairs if any cell times out. The full grid and individual failed trials stay visible in the run ledger.
