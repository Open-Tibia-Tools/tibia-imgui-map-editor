#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Brushes {

struct DoodadSeedEntry {
  uint32_t nonce = 1337u;
  size_t variation = 0;
};

struct DoodadSeedHistory {
  static constexpr size_t kMaxEntries = 64;
  std::vector<DoodadSeedEntry> entries;
  size_t cursor = 0;

  void ensureInitialized(uint32_t nonce, size_t variation) {
    if (entries.empty()) {
      entries.push_back({.nonce = nonce, .variation = variation});
      cursor = 0;
    }
  }

  [[nodiscard]] const DoodadSeedEntry &current() const noexcept {
    return entries[cursor];
  }

  [[nodiscard]] bool canStepBack() const noexcept {
    return !entries.empty() && cursor > 0;
  }

  [[nodiscard]] bool canStepForward() const noexcept {
    return !entries.empty() && cursor + 1 < entries.size();
  }

  void push(DoodadSeedEntry entry) {
    if (!entries.empty() && cursor + 1 < entries.size()) {
      entries.erase(entries.begin() +
                        static_cast<std::ptrdiff_t>(cursor + 1),
                    entries.end());
    }
    if (!entries.empty() && entries.back().nonce == entry.nonce &&
        entries.back().variation == entry.variation) {
      cursor = entries.size() - 1;
      return;
    }
    entries.push_back(entry);
    if (entries.size() > kMaxEntries) {
      entries.erase(entries.begin());
    }
    cursor = entries.size() - 1;
  }

  void setCurrentVariation(size_t variation) {
    if (entries.empty()) {
      entries.push_back({.nonce = 1337u, .variation = variation});
      cursor = 0;
      return;
    }
    entries[cursor].variation = variation;
  }

  void prepend(DoodadSeedEntry entry) {
    entries.insert(entries.begin(), entry);
    if (entries.size() > kMaxEntries) {
      entries.pop_back();
    }
    cursor = 0;
  }

  [[nodiscard]] DoodadSeedEntry stepBack() noexcept {
    if (canStepBack()) {
      --cursor;
    }
    return entries[cursor];
  }

  [[nodiscard]] DoodadSeedEntry stepForward() noexcept {
    if (canStepForward()) {
      ++cursor;
    }
    return entries[cursor];
  }
};

} // namespace MapEditor::Brushes
