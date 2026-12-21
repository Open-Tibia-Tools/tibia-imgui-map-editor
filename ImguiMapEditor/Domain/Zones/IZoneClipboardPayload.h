#pragma once

#include <memory>
#include <string_view>

namespace MapEditor::Domain {

class IZoneClipboardPayload {
public:
  virtual ~IZoneClipboardPayload() = default;

  [[nodiscard]] virtual std::string_view systemId() const noexcept = 0;
  [[nodiscard]] virtual std::unique_ptr<IZoneClipboardPayload> clone() const = 0;
  [[nodiscard]] virtual bool empty() const noexcept = 0;
};

} // namespace MapEditor::Domain
