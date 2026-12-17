#include "ClientSignatureDetector.h"
#include <algorithm>
#include <fstream>
#include <system_error>
#include <tuple>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {
namespace {

uint32_t readU32FromCandidates(const std::filesystem::path &folder,
                               std::initializer_list<const char *> filenames) {
  std::error_code ec;
  for (const char *name : filenames) {
    const auto path = folder / name;
    if (!std::filesystem::is_regular_file(path, ec)) {
      continue;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      continue;
    }
    uint32_t signature = 0;
    file.read(reinterpret_cast<char *>(&signature), sizeof(signature));
    if (file) {
      return signature;
    }
  }
  return 0;
}

auto matchRankKey(const SignatureMatch &m) noexcept {
  const auto &cv = *m.client;
  const bool has_sig = m.matched_dat_signature || m.matched_spr_signature;
  const bool is_legacy = (cv.getDataSource() != Domain::ItemDataSource::Protobuf);
  return std::tuple<bool, bool, bool, bool, bool, bool, bool, uint32_t>(
      m.isExactPairMatch(),
      has_sig,
      m.matched_dat_signature,
      m.matched_otb_version,
      m.is_default,
      is_legacy,
      cv.hasValidPaths(),
      cv.getVersion());
}

} // namespace

std::vector<SignatureMatch> ClientSignatureDetector::rankMatches(
    uint32_t dat_signature,
    uint32_t spr_signature,
    const std::map<uint32_t, Domain::ClientVersion> &versions,
    uint32_t otb_minor,
    uint32_t otb_major,
    bool include_default_fallback) {
  std::vector<SignatureMatch> matches;
  matches.reserve(versions.size());

  for (const auto &[index, cv] : versions) {
    (void)index;
    const bool dat_ok = (dat_signature != 0 && cv.getDatSignature() == dat_signature);
    const bool spr_ok = (spr_signature != 0 && cv.getSprSignature() == spr_signature);
    const bool otb_ok =
        (otb_minor != 0 && cv.getOtbVersion() == otb_minor &&
         (otb_major == 0 || cv.getOtbMajor() == otb_major));
    const bool is_def = cv.isDefault();

    if (dat_ok || spr_ok || otb_ok || (include_default_fallback && is_def)) {
      matches.push_back(SignatureMatch{
          .client = &cv,
          .matched_dat_signature = dat_ok,
          .matched_spr_signature = spr_ok,
          .matched_otb_version = otb_ok,
          .is_default = is_def,
      });
    }
  }

  std::stable_sort(matches.begin(), matches.end(),
                   [](const SignatureMatch &a, const SignatureMatch &b) {
                     const auto ka = matchRankKey(a);
                     const auto kb = matchRankKey(b);
                     if (ka != kb) {
                       return ka > kb;
                     }
                     return a.client->getIndex() < b.client->getIndex();
                   });

  return matches;
}

const Domain::ClientVersion *ClientSignatureDetector::detectBestProfile(
    const std::filesystem::path &folder,
    const std::map<uint32_t, Domain::ClientVersion> &versions,
    uint32_t otb_minor,
    uint32_t otb_major,
    bool allow_default_fallback) {
  const uint32_t dat_sig = folder.empty() ? 0 : readDatSignature(folder);
  const uint32_t spr_sig = folder.empty() ? 0 : readSprSignature(folder);

  const auto matches = rankMatches(dat_sig, spr_sig, versions, otb_minor, otb_major,
                                   allow_default_fallback);
  if (matches.empty()) {
    return nullptr;
  }
  return matches.front().client;
}

uint32_t ClientSignatureDetector::detectFromFolder(
    const std::filesystem::path &folder,
    const std::map<uint32_t, Domain::ClientVersion> &versions) {
  const uint32_t dat_sig = readDatSignature(folder);
  const uint32_t spr_sig = readSprSignature(folder);

  if (dat_sig == 0 && spr_sig == 0) {
    return 0;
  }

  const auto matches = rankMatches(dat_sig, spr_sig, versions, 0, 0, false);
  if (matches.empty()) {
    spdlog::warn("No matching version for DAT: 0x{:08X}, SPR: 0x{:08X}",
                 dat_sig, spr_sig);
    return 0;
  }

  const auto &best = matches.front();
  spdlog::info("Auto-detected client version {} (exact={}, dat={}, spr={})",
               best.client->getVersion(), best.isExactPairMatch(),
               best.matched_dat_signature, best.matched_spr_signature);
  return best.client->getVersion();
}

uint32_t ClientSignatureDetector::readDatSignature(const std::filesystem::path &folder) {
  return readU32FromCandidates(folder, {"Tibia.dat", "tibia.dat"});
}

uint32_t ClientSignatureDetector::readSprSignature(const std::filesystem::path &folder) {
  return readU32FromCandidates(folder, {"Tibia.spr", "tibia.spr"});
}

} // namespace Services
} // namespace MapEditor
