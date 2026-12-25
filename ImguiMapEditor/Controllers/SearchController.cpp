#include "Controllers/SearchController.h"

#include <algorithm>
#include <format>
#include <string_view>
#include <utility>

#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"

namespace MapEditor::Controllers {

using Domain::Search::SearchCategory;
using Domain::Search::SearchQuery;
using Domain::Search::SearchResultGroup;
using Domain::Search::SearchScope;

SearchController::SearchController(SearchControllerContext ctx)
    : session_resolver_(std::move(ctx.session_resolver)),
      client_data_(ctx.client_data), brush_registry_(ctx.brush_registry),
      on_search_started_(std::move(ctx.on_search_started)),
      on_search_completed_(std::move(ctx.on_search_completed)) {}

void SearchController::recycleScanner(
    Services::Search::MapSearchJob &&job) {
  if (!recycled_job_.has_value()) {
    recycled_job_.emplace(std::move(job));
  }
}

void SearchController::setClientContext(
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brush_registry) {
  if (client_data == nullptr) {
    cancelAllActiveScans();
    catalog_service_.invalidate();
  } else if (client_data_ != nullptr &&
             (client_data != client_data_ ||
              brush_registry != brush_registry_)) {
    cancelAllActiveScans();
    if (client_data != client_data_) {
      catalog_service_.invalidate();
    }
  }
  client_data_ = client_data;
  brush_registry_ = brush_registry;
}

bool SearchController::startQuery(SessionID session_id, SearchQuery query) {
  if (query.isEmpty() || !session_resolver_) {
    return false;
  }

  const SearchSessionBinding binding = session_resolver_(session_id);
  if (!binding.isValid()) {
    if (auto it = active_scans_.find(session_id); it != active_scans_.end()) {
      it->second.job.cancel();
      recycleScanner(std::move(it->second.job));
      active_scans_.erase(it);
    }
    return false;
  }

  cancelActiveSearch(session_id);

  if (query.title.empty()) {
    query.title = "Search";
  }

  auto [it, inserted] = active_scans_.try_emplace(session_id);
  (void)inserted;
  ActiveScan &scan = it->second;
  if (recycled_job_.has_value()) {
    scan.job = std::move(*recycled_job_);
    recycled_job_.reset();
  }
  scan.query = std::move(query);
  scan.map = binding.map;
  scan.started_mutation_epoch = binding.mutation_epoch;
  scan.first_frame = true;

  Services::Search::MapSearchJobContext job_ctx{
      .map = binding.map,
      .item_store = client_data_ != nullptr
                        ? &client_data_->getItemDefinitionStore()
                        : nullptr,
      .client_data = client_data_,
      .selection = binding.selection,
      .brush_registry = brush_registry_,
      .query = scan.query,
  };
  scan.job.start(job_ctx);
  binding.search_state->progress = scan.job.getProgress();

  if (on_search_started_) {
    on_search_started_(session_id);
  }
  return true;
}

bool SearchController::startCategorySearch(SessionID session_id,
                                           SearchCategory category,
                                           SearchScope scope) {
  if (category == SearchCategory::None) {
    return false;
  }

  SearchQuery query;
  query.scope = scope;
  query.categories = category;
  query.title = formatCategoryQueryTitle(category, scope);
  return startQuery(session_id, std::move(query));
}

bool SearchController::startItemSearch(SessionID session_id, uint32_t server_id,
                                       SearchScope scope) {
  if (server_id == 0) {
    return false;
  }

  std::string title;
  if (client_data_ != nullptr) {
    if (const Domain::ItemType *type =
            client_data_->getItemTypeByServerId(server_id);
        type != nullptr && !type->name.empty()) {
      title = std::format("Search: {}", type->name);
    }
  }
  if (title.empty()) {
    title = std::format("Search: #{}", server_id);
  }

  SearchQuery query;
  query.scope = scope;
  query.categories = SearchCategory::ItemId;
  query.title = std::move(title);
  query.target_item_ids.push_back(server_id);
  return startQuery(session_id, std::move(query));
}

bool SearchController::startCreatureSearch(SessionID session_id,
                                           std::string creature_name,
                                           SearchScope scope) {
  if (creature_name.empty()) {
    return false;
  }

  SearchQuery query;
  query.scope = scope;
  query.categories = SearchCategory::None;
  query.title = std::format("Search: {}", creature_name);
  query.target_creature_names.push_back(std::move(creature_name));
  return startQuery(session_id, std::move(query));
}

bool SearchController::refreshCurrentSearch(SessionID session_id) {
  if (!session_resolver_) {
    return false;
  }

  const SearchSessionBinding binding = session_resolver_(session_id);
  if (!binding.isValid() || !binding.search_state->canRefresh()) {
    return false;
  }

  SearchQuery query = binding.search_state->last_query;
  return startQuery(session_id, std::move(query));
}

void SearchController::cancelActiveSearch(SessionID session_id) {
  if (auto it = active_scans_.find(session_id); it != active_scans_.end()) {
    it->second.job.cancel();
    recycleScanner(std::move(it->second.job));
    active_scans_.erase(it);
  }

  if (session_resolver_) {
    const SearchSessionBinding binding = session_resolver_(session_id);
    if (binding.search_state != nullptr) {
      binding.search_state->progress.reset();
    }
  }
}

void SearchController::processFrame() {
  if (active_scans_.empty()) {
    return;
  }

  bool use_first_frame_burst = false;
  if (active_session_id_.has_value()) {
    if (const auto it = active_scans_.find(*active_session_id_);
        it != active_scans_.end()) {
      use_first_frame_burst = it->second.first_frame;
    }
  }
  if (!use_first_frame_burst) {
    for (const auto &[_, scan] : active_scans_) {
      if (scan.first_frame) {
        use_first_frame_burst = true;
        break;
      }
    }
  }

  const std::chrono::microseconds budget =
      use_first_frame_burst ? std::chrono::microseconds(kFirstFrameBudget)
                            : std::chrono::microseconds(kContinuationBudget);
  processFrame(budget);
}

void SearchController::processFrame(std::chrono::microseconds budget) {
  if (active_scans_.empty()) {
    return;
  }
  if (!session_resolver_) {
    cancelAllActiveScans();
    return;
  }

  buildScanOrder();
  completed_scratch_.clear();

  const auto frame_deadline = std::chrono::steady_clock::now() + budget;
  bool stepped_any = false;

  for (const SessionID session_id : scan_order_scratch_) {
    const auto it = active_scans_.find(session_id);
    if (it == active_scans_.end()) {
      continue;
    }

    const SearchSessionBinding binding = session_resolver_(session_id);
    if (!binding.isValid() || binding.map != it->second.map) {
      it->second.job.cancel();
      if (binding.search_state != nullptr) {
        binding.search_state->progress.reset();
      }
      recycleScanner(std::move(it->second.job));
      active_scans_.erase(it);
      continue;
    }

    const auto now = std::chrono::steady_clock::now();
    if (stepped_any && now >= frame_deadline) {
      break;
    }

    const auto remaining =
        (now < frame_deadline)
            ? std::chrono::duration_cast<std::chrono::microseconds>(
                  frame_deadline - now)
            : std::chrono::microseconds::zero();

    stepped_any = true;
    it->second.first_frame = false;
    const bool finished = it->second.job.step(remaining);
    if (!finished) {
      binding.search_state->progress = it->second.job.getProgress();
      continue;
    }

    std::vector<SearchResultGroup> groups;
    size_t total_matches = 0;
    it->second.job.takeResults(groups, total_matches);
    const uint64_t snapshot_epoch = it->second.started_mutation_epoch;
    binding.search_state->last_query = std::move(it->second.query);
    binding.search_state->applyResults(std::move(groups), snapshot_epoch);

    recycleScanner(std::move(it->second.job));
    active_scans_.erase(it);
    completed_scratch_.emplace_back(session_id, total_matches);
  }

  if (on_search_completed_ && !completed_scratch_.empty()) {
    // Move to a local copy so re-entrant callbacks cannot alias scratch state.
    auto completed = std::move(completed_scratch_);
    completed_scratch_.clear();
    for (const auto &[session_id, total_matches] : completed) {
      on_search_completed_(session_id, total_matches);
    }
  }
}

void SearchController::onSessionDestroyed(SessionID session_id) {
  if (auto it = active_scans_.find(session_id); it != active_scans_.end()) {
    it->second.job.cancel();
    recycleScanner(std::move(it->second.job));
    active_scans_.erase(it);
  }
  if (active_session_id_.has_value() && *active_session_id_ == session_id) {
    active_session_id_.reset();
  }
}

void SearchController::onClientDataUnloaded() {
  cancelAllActiveScans();
  recycled_job_.reset();
  active_session_id_.reset();
  client_data_ = nullptr;
  brush_registry_ = nullptr;
  catalog_service_.invalidate();
}

bool SearchController::hasActiveSearch(SessionID session_id) const noexcept {
  return active_scans_.contains(session_id);
}

std::string SearchController::formatCategoryQueryTitle(SearchCategory category,
                                                       SearchScope scope) {
  const std::string_view scope_label =
      (scope == SearchScope::Selection) ? "Selection" : "Map";

  std::string_view prefix = "Custom Search";
  switch (category) {
  case SearchCategory::UniqueId:
    prefix = "Find Unique ID";
    break;
  case SearchCategory::ActionId:
    prefix = "Find Action ID";
    break;
  case SearchCategory::Container:
    prefix = "Find Containers";
    break;
  case SearchCategory::Writeable:
    prefix = "Find Writeables";
    break;
  case SearchCategory::Teleport:
    prefix = "Find Teleports";
    break;
  case SearchCategory::Creature:
    prefix = "Find Creatures";
    break;
  case SearchCategory::Pickupable:
    prefix = "Find Pickupable";
    break;
  case SearchCategory::MissingGround:
    prefix = "Find Missing Grounds";
    break;
  case SearchCategory::Everything:
    prefix = "Find Everything";
    break;
  case SearchCategory::ItemId:
    prefix = "Find Item";
    break;
  case SearchCategory::None:
    prefix = "Search";
    break;
  default:
    prefix = "Custom Search";
    break;
  }
  return std::format("{} ({})", prefix, scope_label);
}

void SearchController::cancelAllActiveScans() {
  for (auto &[session_id, scan] : active_scans_) {
    scan.job.cancel();
    if (session_resolver_) {
      const SearchSessionBinding binding = session_resolver_(session_id);
      if (binding.search_state != nullptr) {
        binding.search_state->progress.reset();
      }
    }
    recycleScanner(std::move(scan.job));
  }
  active_scans_.clear();
}

void SearchController::buildScanOrder() {
  scan_order_scratch_.clear();
  scan_order_scratch_.reserve(active_scans_.size());

  const bool prioritize_active =
      active_session_id_.has_value() &&
      active_scans_.contains(*active_session_id_);
  if (prioritize_active) {
    scan_order_scratch_.push_back(*active_session_id_);
  }

  const size_t bg_begin = scan_order_scratch_.size();
  for (const auto &[session_id, _] : active_scans_) {
    if (!prioritize_active || session_id != *active_session_id_) {
      scan_order_scratch_.push_back(session_id);
    }
  }

  if (scan_order_scratch_.size() - bg_begin > 1u) {
    std::sort(scan_order_scratch_.begin() +
                  static_cast<std::ptrdiff_t>(bg_begin),
              scan_order_scratch_.end());
  }
}

} // namespace MapEditor::Controllers
