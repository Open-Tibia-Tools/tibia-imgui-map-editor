# Visual Similarity Cache

This directory stores automatically generated binary index files (`visual_index_*.bin`) used by the **Advanced Replace Tool** and **Find Similar Items** engine to accelerate sprite similarity lookups on startup.

- **Keyed by asset content hash**, not by client name: editing or swapping `.spr`, `.dat`, or Tibia 12+ `catalog-content.json` / sprite sheets automatically produces a new hash and rebuilds the cache cleanly.
- **Safe to delete at any time**: removing files in this directory never affects maps, client assets, or saved replace rules (`replace_rules.toml`). The editor will simply regenerate the index in the background on next use.
