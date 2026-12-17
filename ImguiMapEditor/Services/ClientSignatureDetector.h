#pragma once
#include "Domain/ClientVersion.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <vector>

namespace MapEditor {
namespace Services {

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
