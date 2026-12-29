#include "ClientSignatureDetector.h"
#include "IO/ClientAssetProbe.h"
#include <algorithm>
#include <initializer_list>
#include <system_error>
#include <tuple>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {
namespace {

struct EvaluatedCandidate {
  bool matched_dat = false;
  bool matched_spr = false;
  bool matched_otb = false;

  [[nodiscard]] bool hasAnyMatch() const noexcept {
    return matched_dat || matched_spr || matched_otb;
  }
};

using RankKey = std::tuple<bool, bool, bool, bool, int, bool, bool, bool, bool, uint32_t>;

[[nodiscard]] EvaluatedCandidate evaluateCandidate(uint32_t dat_sig,
                                                   uint32_t spr_sig,
                                                   uint32_t otb_minor,
                                                   uint32_t otb_major,
                                                   const SignatureCandidate &cand) noexcept {
  const bool dat_ok = (dat_sig != 0u && cand.dat_signature == dat_sig);
  const bool spr_ok = (spr_sig != 0u && cand.spr_signature == spr_sig);
  const bool otb_ok =
      (otb_minor != 0u && cand.otb_minor == otb_minor &&
       (otb_major == 0u || cand.otb_major == 0u || cand.otb_major == otb_major));
  return EvaluatedCandidate{dat_ok, spr_ok, otb_ok};
}

[[nodiscard]] int computeFlagScore(const SignatureCandidate &cand,
                                   const SignatureProbeFlags &probe_flags) noexcept {
  int score = 0;
  if (probe_flags.extended) {
    score += (*probe_flags.extended == cand.extended) ? 1 : -1;
  }
  if (probe_flags.frame_durations) {
    score += (*probe_flags.frame_durations == cand.frame_durations) ? 1 : -1;
  }
  if (probe_flags.frame_groups) {
    score += (*probe_flags.frame_groups == cand.frame_groups) ? 1 : -1;
  }
  return score;
}

[[nodiscard]] RankKey buildRankKey(const SignatureCandidate &cand,
                                   const EvaluatedCandidate &eval,
                                   const SignatureProbeFlags &probe_flags) noexcept {
  const bool exact_pair = eval.matched_dat && eval.matched_spr;
  const bool has_sig = eval.matched_dat || eval.matched_spr;
  const bool is_legacy = (cand.source != Domain::ItemDataSource::Protobuf);
  return RankKey{
      exact_pair,
      has_sig,
      eval.matched_dat,
      eval.matched_otb,
      computeFlagScore(cand, probe_flags),
      cand.is_default,
      is_legacy,
      cand.has_paths_or_data_dir,
      cand.is_saved_profile,
      cand.version,
  };
}

[[nodiscard]] SignatureCandidate makeCandidateFromClient(const Domain::ClientVersion &cv) {
  return SignatureCandidate{
      .version = cv.getVersion(),
      .dat_signature = cv.getDatSignature(),
      .spr_signature = cv.getSprSignature(),
      .otb_minor = cv.getOtbVersion(),
      .otb_major = cv.getOtbMajor(),
      .source = cv.getDataSource(),
      .extended = cv.supportsExtendedSprites(),
      .frame_durations = cv.supportsFrameDurations(),
      .frame_groups = cv.supportsFrameGroups(),
      .is_default = cv.isDefault(),
      .has_paths_or_data_dir = cv.hasValidPaths(),
      .is_saved_profile = true,
  };
}

uint32_t readU32FromCandidates(const std::filesystem::path &folder,
                               std::initializer_list<const char *> filenames) {
  std::error_code ec;
  for (const char *name : filenames) {
    const auto path = folder / name;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
      ec.clear();
      continue;
    }
    if (const auto sig = ClientSignatureDetector::readSignatureFromFile(path)) {
      return *sig;
    }
  }
  return 0;
}

} // namespace

std::optional<uint32_t> ClientSignatureDetector::readSignatureFromFile(
    const std::filesystem::path &path,
    std::string *error_out) {
  return IO::readU32Header(path, error_out);
}

std::optional<size_t> ClientSignatureDetector::selectBestCandidateIndex(
    uint32_t dat_signature,
    uint32_t spr_signature,
    uint32_t otb_minor,
    uint32_t otb_major,
    std::span<const SignatureCandidate> candidates,
    const SignatureProbeFlags &probe_flags,
    bool exclude_protobuf,
    bool include_default_fallback) {
  std::optional<size_t> best_index;
  RankKey best_key{};

  for (size_t i = 0; i < candidates.size(); ++i) {
    const auto &cand = candidates[i];
    if (exclude_protobuf && cand.source == Domain::ItemDataSource::Protobuf) {
      continue;
    }
    const auto eval = evaluateCandidate(dat_signature, spr_signature, otb_minor, otb_major, cand);
    if (!eval.hasAnyMatch() && !(include_default_fallback && cand.is_default)) {
      continue;
    }
    const RankKey key = buildRankKey(cand, eval, probe_flags);
    if (!best_index || key > best_key) {
      best_index = i;
      best_key = key;
    }
  }
  return best_index;
}

std::vector<SignatureMatch> ClientSignatureDetector::rankMatches(
    uint32_t dat_signature,
    uint32_t spr_signature,
    const std::map<uint32_t, Domain::ClientVersion> &versions,
    uint32_t otb_minor,
    uint32_t otb_major,
    bool include_default_fallback) {
  struct RankedEntry {
    SignatureMatch match;
    RankKey key;
  };
  std::vector<RankedEntry> ranked;
  ranked.reserve(versions.size());

  const SignatureProbeFlags no_probe_flags{};
  for (const auto &[index, cv] : versions) {
    (void)index;
    const SignatureCandidate cand = makeCandidateFromClient(cv);
    const auto eval = evaluateCandidate(dat_signature, spr_signature, otb_minor, otb_major, cand);

    if (eval.hasAnyMatch() || (include_default_fallback && cand.is_default)) {
      ranked.push_back(RankedEntry{
          .match = SignatureMatch{
              .client = &cv,
              .matched_dat_signature = eval.matched_dat,
              .matched_spr_signature = eval.matched_spr,
              .matched_otb_version = eval.matched_otb,
              .is_default = cand.is_default,
          },
          .key = buildRankKey(cand, eval, no_probe_flags),
      });
    }
  }

  std::stable_sort(ranked.begin(), ranked.end(),
                   [](const RankedEntry &a, const RankedEntry &b) {
                     if (a.key != b.key) {
                       return a.key > b.key;
                     }
                     return a.match.client->getIndex() < b.match.client->getIndex();
                   });

  std::vector<SignatureMatch> matches;
  matches.reserve(ranked.size());
  for (auto &entry : ranked) {
    matches.push_back(std::move(entry.match));
  }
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
