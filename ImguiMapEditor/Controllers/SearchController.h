#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Domain/Search/SearchSessionState.h"
#include "Domain/Search/SearchTypes.h"
#include "Services/Search/ItemCatalogService.h"
#include "Services/Search/MapSearchScanner.h"

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
namespace Selection {
class SelectionService;
} // namespace Selection
} // namespace MapEditor::Services

namespace MapEditor::Controllers {

using SessionID = uint64_t;

/**
 * Lightweight, non-owning snapshot of a session's search-relevant state,
 * returned by SessionResolver so SearchController remains decoupled from
 * MapTabManager / EditorSession / RenderingManager and headless-testable.
 */
struct SearchSessionBinding {
  const Domain::ChunkedMap *map = nullptr;
  Domain::Search::SearchSessionState *search_state = nullptr;
  const Services::Selection::SelectionService *selection = nullptr;
  uint64_t mutation_epoch = 0;

  [[nodiscard]] bool isValid() const noexcept {
    return map != nullptr && search_state != nullptr;
  }
};

using SessionResolver = std::function<SearchSessionBinding(SessionID)>;

/**
 * Designated-initializer construction context for SearchController.
 */
struct SearchControllerContext {
  SessionResolver session_resolver;
  const Services::ClientDataService *client_data = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  std::function<void(SessionID)> on_search_started;
  std::function<void(SessionID, size_t)> on_search_completed;
};

/**
 * Coordinates non-blocking, time-sliced map & selection searches across open
 * editor sessions and owns the shared ItemCatalogService cache.
 *
 * All operations run on the main thread (with bounded fork-join worker batches
 * inside MapSearchScanner::step()). Default processFrame() applies a 28 ms
 * first-frame burst so typical maps finish immediately, then a 12 ms
 * continuation budget so giant RL maps stay smooth and cancellable.
 */
class SearchController {
public:
  using SessionID = MapEditor::Controllers::SessionID;

  static constexpr std::chrono::milliseconds kFirstFrameBudget{28};
  static constexpr std::chrono::milliseconds kContinuationBudget{12};

  explicit SearchController(SearchControllerContext ctx = {});
  ~SearchController() = default;

  SearchController(const SearchController &) = delete;
  SearchController &operator=(const SearchController &) = delete;

  void setSessionResolver(SessionResolver resolver) {
    session_resolver_ = std::move(resolver);
  }
  void setOnSearchStarted(std::function<void(SessionID)> cb) {
    on_search_started_ = std::move(cb);
  }
  void setOnSearchCompleted(std::function<void(SessionID, size_t)> cb) {
    on_search_completed_ = std::move(cb);
  }

  void setClientContext(const Services::ClientDataService *client_data,
                        const Brushes::BrushRegistry *brush_registry);

  [[nodiscard]] Services::Search::ItemCatalogService &
  getCatalogService() noexcept {
    return catalog_service_;
  }
  [[nodiscard]] const Services::Search::ItemCatalogService &
  getCatalogService() const noexcept {
    return catalog_service_;
  }

  bool startQuery(SessionID session_id, Domain::Search::SearchQuery query);

  bool startCategorySearch(SessionID session_id,
                           Domain::Search::SearchCategory category,
                           Domain::Search::SearchScope scope);

  bool startItemSearch(SessionID session_id, uint32_t server_id,
                       Domain::Search::SearchScope scope);

  bool startCreatureSearch(SessionID session_id, std::string creature_name,
                           Domain::Search::SearchScope scope);

  bool refreshCurrentSearch(SessionID session_id);

  void cancelActiveSearch(SessionID session_id);

  /**
   * Advances active scans using kFirstFrameBudget (28 ms) when the prioritized
   * scan is on its first frame, or kContinuationBudget (12 ms) otherwise.
   */
  void processFrame();

  /**
   * Advances active scans strictly honoring the explicit budget (including 0us
   * single-step mode for deterministic headless tests).
   */
  void processFrame(std::chrono::microseconds budget);

  void setActiveSession(SessionID session_id) noexcept {
    active_session_id_ = session_id;
  }
  void clearActiveSession() noexcept { active_session_id_.reset(); }

  void onSessionDestroyed(SessionID session_id);
  void onClientDataUnloaded();

  [[nodiscard]] bool hasActiveSearch(SessionID session_id) const noexcept;
  [[nodiscard]] bool hasAnyActiveSearch() const noexcept {
    return !active_scans_.empty();
  }
  [[nodiscard]] std::optional<SessionID> getActiveSession() const noexcept {
    return active_session_id_;
  }

  [[nodiscard]] static std::string
  formatCategoryQueryTitle(Domain::Search::SearchCategory category,
                           Domain::Search::SearchScope scope);

private:
  struct ActiveScan {
    Services::Search::MapSearchJob job;
    Domain::Search::SearchQuery query;
    const Domain::ChunkedMap *map = nullptr;
    uint64_t started_mutation_epoch = 0;
    bool first_frame = true;
  };

  void recycleScanner(Services::Search::MapSearchJob &&job);
  void cancelAllActiveScans();
  void buildScanOrder();

  SessionResolver session_resolver_;
  const Services::ClientDataService *client_data_ = nullptr;
  const Brushes::BrushRegistry *brush_registry_ = nullptr;
  std::function<void(SessionID)> on_search_started_;
  std::function<void(SessionID, size_t)> on_search_completed_;

  Services::Search::ItemCatalogService catalog_service_;
  std::unordered_map<SessionID, ActiveScan> active_scans_;
  std::optional<Services::Search::MapSearchJob> recycled_job_;
  std::optional<SessionID> active_session_id_;

  std::vector<SessionID> scan_order_scratch_;
  std::vector<std::pair<SessionID, size_t>> completed_scratch_;
};

} // namespace MapEditor::Controllers
