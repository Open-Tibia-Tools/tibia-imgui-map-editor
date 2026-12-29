#pragma once
#include "Brushes/Core/IPreviewSession.h"
#include <memory>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
class IBrushSettings;
}

namespace MapEditor::Domain {
class ChunkedMap;
class IClientDataProvider;
}

namespace MapEditor::Services::Preview {

class IPreviewProvider;

/**
 * Factory that creates preview providers based on brush type.
 */
class BrushPreviewFactory : public ::MapEditor::Brushes::IBrushPreviewFactory {
public:
  bool installPreview(
      ::MapEditor::Brushes::IPreviewSession &session,
      const ::MapEditor::Brushes::BrushPreviewRequest &request) override;
  /**
   * Create appropriate preview provider for the given brush.
   * @param brush The brush to create a provider for
   * @param settings Brush settings for size/shape
   * @return Provider, or nullptr if brush has no preview support
   */
  std::unique_ptr<IPreviewProvider>
  createProvider(const ::MapEditor::Brushes::IBrush *brush,
                 const ::MapEditor::Brushes::IBrushSettings *settings,
                 const ::MapEditor::Domain::ChunkedMap *map = nullptr,
                 const ::MapEditor::Brushes::BrushRegistry *registry = nullptr,
                 const Domain::IClientDataProvider *clientData = nullptr);
};

} // namespace MapEditor::Services::Preview
