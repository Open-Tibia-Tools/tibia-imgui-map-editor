#pragma once
#include "Domain/ClientVersion.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace MapEditor {
namespace Services {

struct SignatureProbeFlags {
  std::optional<bool> extended;
  std::optional<bool> frame_durations;
  std::optional<bool> frame_groups;
};

struct SignatureCandidate {
  uint32_t version = 0;
  uint32_t dat_signature = 0;
  uint32_t spr_signature = 0;
  uint32_t otb_minor = 0;
  uint32_t otb_major = 0;
  Domain::ItemDataSource source = Domain::ItemDataSource::OTB;
  bool extended = false;
  bool frame_durations = false;
  bool frame_groups = false;
  bool is_default = false;
  bool has_paths_or_data_dir = false;
  bool is_saved_profile = true;
};

struct SignatureMatch {
  const Domain::ClientVersion *client = nullptr;
  bool matched_dat_signature = false;
  bool matched_spr_signature = false;
  bool matched_otb_version = false;
  bool is_default = false;

  [[nodiscard]] bool isExactPairMatch() const noexcept {
    return matched_dat_signature && matched_spr_signature;
  }

  [[nodiscard]] bool isSingleSignatureMatch() const noexcept {
    return matched_dat_signature != matched_spr_signature;
  }
};

class ClientSignatureDetector {
public:
  [[nodiscard]] static std::optional<uint32_t> readSignatureFromFile(
      const std::filesystem::path &path,
      std::string *error_out = nullptr);

  [[nodiscard]] static std::optional<size_t> selectBestCandidateIndex(
      uint32_t dat_signature,
      uint32_t spr_signature,
      uint32_t otb_minor,
      uint32_t otb_major,
      std::span<const SignatureCandidate> candidates,
      const SignatureProbeFlags &probe_flags = {},
      bool exclude_protobuf = false,
      bool include_default_fallback = false);

  static std::vector<SignatureMatch> rankMatches(
      uint32_t dat_signature,
      uint32_t spr_signature,
      const std::map<uint32_t, Domain::ClientVersion> &versions,
      uint32_t otb_minor = 0,
      uint32_t otb_major = 0,
      bool include_default_fallback = true);

  static const Domain::ClientVersion *detectBestProfile(
      const std::filesystem::path &folder,
      const std::map<uint32_t, Domain::ClientVersion> &versions,
      uint32_t otb_minor = 0,
      uint32_t otb_major = 0,
      bool allow_default_fallback = false);

  static uint32_t detectFromFolder(
      const std::filesystem::path &folder,
      const std::map<uint32_t, Domain::ClientVersion> &versions);

  static uint32_t readDatSignature(const std::filesystem::path &folder);

  static uint32_t readSprSignature(const std::filesystem::path &folder);
};

} // namespace Services
} // namespace MapEditor
