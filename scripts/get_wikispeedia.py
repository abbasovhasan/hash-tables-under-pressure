#!/usr/bin/env python3
"""Fetch and verify the source archive, then extract only its graph tables."""

import argparse
import hashlib
import io
from pathlib import Path
import tarfile
import urllib.request


SOURCE = "https://snap.stanford.edu/data/wikispeedia/wikispeedia_paths-and-graph.tar.gz"
ARCHIVE_HASH = "97697096f5d2dcb77aa69e3992305c6c561de89edb9fb10b5ad9feaf8ba534d5"
TABLE_HASHES = {
    "articles.tsv": "a70d592a51542cf8bcf69fd166ba9c4045765d5a0e321ad4673766b1c62344be",
    "links.tsv": "fc2352342a87b993c077e34233e4ca0a980968ba4587c491f24e1f11e823a24d",
}


def verify(data, expected, label):
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f"SHA-256 mismatch for {label}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, help="Read an existing Stanford .tar.gz")
    parser.add_argument("--output", type=Path, default=Path("data/wikispeedia"))
    args = parser.parse_args()
    if args.archive:
        archive = args.archive.read_bytes()
    else:
        with urllib.request.urlopen(SOURCE, timeout=60) as response:
            archive = response.read(12_000_000)
    verify(archive, ARCHIVE_HASH, "Stanford archive")

    graph_tables = {}
    with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as collection:
        for name, expected in TABLE_HASHES.items():
            member = collection.getmember(f"wikispeedia_paths-and-graph/{name}")
            if not member.isfile():
                raise ValueError(f"Expected a regular file for {name}")
            with collection.extractfile(member) as source:
                graph_tables[name] = source.read()
            verify(graph_tables[name], expected, name)

    args.output.mkdir(parents=True, exist_ok=True)
    for name, data in graph_tables.items():
        destination = args.output / name
        if destination.exists():
            verify(destination.read_bytes(), TABLE_HASHES[name], destination)
        else:
            with destination.open("xb") as output:
                output.write(data)
    print(f"Verified articles.tsv and links.tsv in {args.output}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, tarfile.TarError, KeyError) as error:
        raise SystemExit(str(error)) from error
