Names found for GrayWolf itself, merged into the hash packages by .github/scripts/hash-packages.ps1
(after cod-name-db's, so they win for a key both give): <package stem>/<any>.csv, one "hash,name" a
line (hex key, no header), imported with
  GrayWolf.exe import-hash-csv <csv> --import-hash-name <package stem> [--name-db-dir <package_index>]
Every name is checked against its key when it is found; nothing here is a guess.

fnv1a_v2_xmaterials/mw4_composites.csv: Modern Warfare 4's blended (composite) materials, whose names
the map compiler makes per map ("twc/*91n_259n"), recovered from their hashes on every map of the
game (63-bit IW asset hash). Made by graywolf-tools scripts/composite_names.py from each map's
matlinks dump; detail: graywolf-tools docs/maps-export/layers.md.
