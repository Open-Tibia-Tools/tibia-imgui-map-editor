# Visual Similarity Cache

This directory stores automatically generated binary index files (`visual_index_<16-hex-fingerprint>.bin`) used by the **Advanced Replace Tool** and **Find Similar Items** engine to accelerate sprite similarity lookups on startup.

- **Keyed by asset content hash**, never by client name or version string: editing or swapping `.spr`, `.dat`, `.otb`/`.srv`, or Tibia 12+ `catalog-content.json` / sprite sheets automatically produces a new 64-bit fingerprint and rebuilds the cache cleanly.
- **Self-validating binary format**: each file carries a `TMEV` header, schema version, scorer flags, asset fingerprint, and a 64-bit FNV-1a payload checksum. Corrupt or incompatible files are ignored and rebuilt automatically.
- **Safe to delete at any time**: removing files in this directory never affects maps, client assets, or saved replace rules (`replace_rules.toml`). The editor will simply regenerate the index in the background on next use.
