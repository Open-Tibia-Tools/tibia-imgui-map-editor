#include "IO/Otbm/OtbmIdConverter.h"

#include "Core/FlatHashMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/AtomicFile.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmFastMetaParser.h"
#include "IO/Otbm/OtbmIdNodeRewriter.h"
#include "IO/Zones/ZoneCodecRegistry.h"

#include <cstdint>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace MapEditor::IO {
namespace {

constexpr uint8_t kNodeStart = 0xFE;

} // namespace

OtbmConvertResult OtbmIdConverter::convert(
    const std::filesystem::path &input_path,
    const std::filesystem::path &output_path, ConversionDirection direction,
    const Domain::ItemDefinitionStore *client_data,
    const ZoneCodecRegistry *zone_codecs,
    const std::optional<Domain::EffectiveFormatRules> &rules,
    const std::optional<OtbmConvertTarget> &target) {
  OtbmConvertOptions options;
  options.zone_codecs = zone_codecs;
  options.rules = rules;
  options.target = target;
  return convert(input_path, output_path, direction, client_data, options);
}

OtbmConvertResult OtbmIdConverter::convert(
    const std::filesystem::path &input_path,
    const std::filesystem::path &output_path, ConversionDirection direction,
    const Domain::ItemDefinitionStore *client_data,
    const OtbmConvertOptions &options) {
  OtbmConvertResult result;
  if (!client_data) {
    result.error = "Client data required for conversion";
    return result;
  }

  auto isCancelled = [&]() noexcept {
    return options.is_cancelled && options.is_cancelled();
  };

  if (isCancelled()) {
    result.cancelled = true;
    result.error = "Conversion cancelled";
    return result;
  }

  if (options.progress) {
    options.progress(0, "Reading source OTBM...");
  }

  std::optional<ZoneCodecRegistry> default_codecs;
  const ZoneCodecRegistry &effective_codecs =
      resolveZoneCodecRegistry(options.zone_codecs, default_codecs);

  std::vector<uint8_t> raw_bytes;
  bool is_gzip = false;
  std::string load_err;
  OtbmProgressCallback load_progress;
  if (options.progress) {
    load_progress = [&options](int pct, const std::string &status) {
      options.progress(pct / 10, status);
    };
  }
  if (!OtbmFastDetail::loadRawOtbmBytes(input_path, raw_bytes, is_gzip,
                                        load_err, load_progress,
                                        options.is_cancelled)) {
    result.cancelled = isCancelled();
    result.error = result.cancelled ? "Conversion cancelled" : std::move(load_err);
    return result;
  }

  if (isCancelled()) {
    result.cancelled = true;
    result.error = "Conversion cancelled";
    return result;
  }

  const std::string magic(reinterpret_cast<const char *>(raw_bytes.data()), 4u);

  std::optional<Domain::EffectiveFormatRules> effective_target_rules =
      options.rules;
  if (!effective_target_rules.has_value() && options.target.has_value()) {
    effective_target_rules = Domain::resolveFormatRules(
        options.target->profile, nullptr, options.target->items_major,
        options.target->items_minor);
  }

  bool output_gzip = is_gzip;
  if (options.target.has_value()) {
    output_gzip = options.target->profile.compress_gzip;
  } else if (effective_target_rules.has_value() &&
             effective_target_rules->warns_on_gzip_compression) {
    output_gzip = false;
  }

  AtomicFileTransaction tx;
  std::string stage_err;
  const std::filesystem::path write_path = tx.stagePath(output_path, &stage_err);
  if (write_path.empty()) {
    result.error = stage_err.empty()
                       ? "Failed to stage OTBM conversion output"
                       : stage_err;
    return result;
  }
  tx.registerTarget(output_path, write_path);
  if (!options.crash_marker_path.empty()) {
    if (options.crash_marker_builder) {
      tx.setCrashMarkerBuilder(options.crash_marker_path,
                               options.crash_marker_builder);
    } else {
      tx.setCrashMarker(options.crash_marker_path);
    }
  }

  NodeFileWriteHandle writer(write_path, magic, output_gzip);
  if (!writer.isOk()) {
    tx.rollback();
    result.error = writer.getError().empty()
                       ? "Failed to open output file for writing"
                       : writer.getError();
    return result;
  }

  OtbmIdConvertContext ctx;
  ctx.direction = direction;
  ctx.client_data = client_data;
  ctx.zone_codecs = &effective_codecs;
  ctx.target_rules = effective_target_rules;
  ctx.target = options.target;
  ctx.input_is_gzip = is_gzip;
  ctx.scratch.reserve(512);
  ctx.stream_start = raw_bytes.data() + 4;
  ctx.stream_size = raw_bytes.size() > 4u ? (raw_bytes.size() - 4u) : 0u;
  ctx.progress = options.progress;
  ctx.is_cancelled = options.is_cancelled;

  if (direction == ConversionDirection::ClientToServer) {
    Core::FlatHashMap<uint32_t, uint32_t> seen_server_for_client;
    for (const auto &it : client_data->getItemTypes()) {
      if (it.client_id == 0u || it.server_id == 0u) {
        continue;
      }
      auto [slot, inserted] =
          seen_server_for_client.tryEmplace(it.client_id, it.server_id);
      if (!inserted && *slot != it.server_id) {
        ctx.ambiguous_client_ids.insert(it.client_id);
      }
    }
  }

  if (options.progress) {
    options.progress(10, "Converting item IDs...");
  }

  const uint8_t *cur = raw_bytes.data() + 4;
  const uint8_t *end = raw_bytes.data() + raw_bytes.size();
  if (cur >= end || *cur != kNodeStart) {
    ctx.error = "Failed to read root node";
  } else {
    rewriteOtbmNodeTree(cur, end, writer, ctx, 0);
  }
  writer.close();

  auto warnIf = [&](size_t count, const char *suffix) {
    if (count > 0u) {
      ctx.warnings.push_back(std::to_string(count) + suffix);
    }
  };
  warnIf(ctx.stripped_zone_nodes,
         " OTBM_TILE_ZONE (19) node(s) stripped (incompatible with target server family).");
  warnIf(ctx.stripped_tfs_zone_flags,
         " TFS zone flag (0x0040) tile entry(ies) stripped (incompatible with target server family).");
  warnIf(ctx.stripped_item_attrs,
         " item attribute(s) stripped (unsupported by target server family).");
  warnIf(ctx.stripped_tile_attrs,
         " unknown tile attribute(s) stripped (incompatible with target strict tile parser).");
  warnIf(ctx.dropped_unmapped_fluids,
         " fluid/splash subtype(s) had no equivalent in target fluid dialect and were reset to empty.");

  result.items_converted = ctx.items_converted;
  result.items_skipped = ctx.items_skipped;
  result.ambiguous_client_to_server_count =
      ctx.ambiguous_client_to_server_count;
  result.warnings = std::move(ctx.warnings);
  if (result.ambiguous_client_to_server_count > 0) {
    result.warnings.push_back(
        std::to_string(result.ambiguous_client_to_server_count) +
        " item(s) mapped from client IDs shared by multiple server IDs (first-wins resolution).");
  }

  if (ctx.cancelled || isCancelled()) {
    tx.rollback();
    result.cancelled = true;
    result.error = "Conversion cancelled";
    return result;
  }

  if (!ctx.error.empty()) {
    tx.rollback();
    result.error = std::move(ctx.error);
    return result;
  }

  if (!writer.isOk()) {
    tx.rollback();
    result.error = writer.getError().empty() ? "Error writing output file"
                                             : writer.getError();
    return result;
  }

  if (options.progress) {
    options.progress(96, "Finalizing output file...");
  }

  const AtomicWriteResult commit_res = tx.commit(/*keep_backups=*/false);
  if (!commit_res.ok) {
    result.error = commit_res.error.empty()
                       ? "Failed to commit converted OTBM output"
                       : commit_res.error;
    return result;
  }

  if (options.progress) {
    options.progress(100, "Conversion complete");
  }

  result.success = true;
  spdlog::info(
      "OTBM ID conversion complete: {} items converted, {} skipped, {} ambiguous",
      result.items_converted, result.items_skipped,
      result.ambiguous_client_to_server_count);
  return result;
}

} // namespace MapEditor::IO
