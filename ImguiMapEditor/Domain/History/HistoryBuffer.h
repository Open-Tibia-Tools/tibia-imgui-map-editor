#pragma once
#include "HistoryEntry.h"
#include "HistoryConfig.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace MapEditor::Domain::History {

/**
 * Circular buffer wrapper for history entries.
 * Uses Boost.CircularBuffer for efficient fixed-size undo/redo storage.
 */
class HistoryBuffer {
public:
    explicit HistoryBuffer(const HistoryConfig& config = HistoryConfig{});
    ~HistoryBuffer();

    HistoryBuffer(const HistoryBuffer&) = delete;
    HistoryBuffer& operator=(const HistoryBuffer&) = delete;
    HistoryBuffer(HistoryBuffer&&) noexcept;
    HistoryBuffer& operator=(HistoryBuffer&&) noexcept;
    
    /**
     * Push a new entry. Clears any redo entries ahead of current position.
     */
    void push(std::unique_ptr<HistoryEntry> entry);
    
    /**
     * Move back (undo navigation).
     * @return Entry that was undone, or nullptr if can't undo
     */
    HistoryEntry* moveBack();
    
    /**
     * Move forward (redo navigation).
     * @return Entry that was redone, or nullptr if can't redo
     */
    HistoryEntry* moveForward();
    
    /**
     * Check if can undo.
     */
    bool canUndo() const { return current_index_ > 0; }
    
    /**
     * Check if can redo.
     */
    bool canRedo() const;
    
    /**
     * Get description of next undo action.
     */
    std::string getUndoDescription() const;

    /**
     * Get ActionType of next undo action, if any.
     */
    [[nodiscard]] std::optional<ActionType> getUndoActionType() const noexcept;
    
    /**
     * Get description of next redo action.
     */
    std::string getRedoDescription() const;
    
    /**
     * Get total memory usage.
     */
    size_t totalMemory() const { return current_memory_; }
    
    /**
     * Get number of entries.
     */
    size_t size() const;
    
    /**
     * Clear all history.
     */
    void clear();

    /**
     * Monotonic revision ID of the current undo/redo position.
     */
    [[nodiscard]] uint64_t currentRevisionId() const noexcept;

    /**
     * Next revision ID that will be assigned on a non-empty push().
     */
    [[nodiscard]] uint64_t nextRevisionId() const noexcept {
        return next_revision_id_;
    }

    /**
     * Mark the current undo/redo revision as matching the saved disk state.
     */
    void markSavePoint() noexcept;

    /**
     * True iff the current undo/redo position matches an intact save-point.
     */
    [[nodiscard]] bool isAtSavePoint() const noexcept;

    /**
     * Invalidate the tracked save-point (e.g. after history truncation/eviction).
     */
    void invalidateSavePoint() noexcept;
    
private:
    void evictOldestEntry();
    void trimToMemoryLimit();
    
    struct Impl;
    std::unique_ptr<Impl> impl_;
    size_t current_index_ = 0;  // Points to next redo position
    
    HistoryConfig config_;
    size_t current_memory_ = 0;

    uint64_t next_revision_id_ = 1u;
    uint64_t base_revision_id_ = 0u;  // Revision immediately preceding entries_[0]
    std::optional<uint64_t> saved_revision_id_{0u};
};

} // namespace MapEditor::Domain::History
