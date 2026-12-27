#include "Item.h"
#include "ItemType.h"
#include "Position.h"
#include <utility>
namespace MapEditor {
namespace Domain {

static_assert(sizeof(Domain::Item) <= 48,
              "Domain::Item must remain <= 48 bytes to keep tiles compact");

ExtendedAttributes::ExtendedAttributes() = default;
ExtendedAttributes::~ExtendedAttributes() = default;

Item::Item(uint32_t server_id, uint16_t subtype)
    : server_id_(server_id)
{
    data_.count = subtype;
}

Item::Item(const Item& other)
    : server_id_(other.server_id_)
    , client_id_(other.client_id_)
    , type_(other.type_)
    , data_(other.data_)
    , owner_brush_id_(other.owner_brush_id_)
{
    copyExtendedFrom(other);
}

Item& Item::operator=(const Item& other) {
    if (this != &other) {
        server_id_ = other.server_id_;
        client_id_ = other.client_id_;
        instance_id_ = {}; // Copy-assigned items never alias source identity
        type_ = other.type_;
        data_ = other.data_;
        owner_brush_id_ = other.owner_brush_id_;
        copyExtendedFrom(other);
    }
    return *this;
}

void Item::copyExtendedFrom(const Item& other) {
    if (!other.hasNonEmptyExtendedAttributes()) {
        extended_.reset();
        return;
    }
    auto copy = std::make_unique<ExtendedAttributes>();
    copy->text = other.extended_->text;
    copy->description = other.extended_->description;
    copy->depot_id = other.extended_->depot_id;
    copy->door_id = other.extended_->door_id;
    copy->duration = other.extended_->duration;
    copy->podium_data = other.extended_->podium_data;
    copy->generic_attributes = other.extended_->generic_attributes;
    copy->invalid_otbm_data = other.extended_->invalid_otbm_data;
    copy->opaque_attributes = other.extended_->opaque_attributes;
    copy->teleport_dest = other.extended_->teleport_dest;
    copy->container_items.reserve(other.extended_->container_items.size());
    for (const auto& item : other.extended_->container_items) {
        if (item) {
            copy->container_items.push_back(item->clone());
        }
    }
    extended_ = std::move(copy);
}

void Item::ensureExtended() {
    if (!extended_) {
        extended_ = std::make_unique<ExtendedAttributes>();
    }
}

void Item::releaseExtendedIfEmpty() noexcept {
    if (extended_ && !hasNonEmptyExtendedAttributes()) {
        extended_.reset();
    }
}

// ========== Extended Attributes ==========

uint32_t Item::getDuration() const noexcept {
    return (extended_ && data_.has_duration) ? extended_->duration : 0u;
}

void Item::setDuration(uint32_t duration) {
    if (duration > 0u) {
        ensureExtended();
        data_.has_duration = 1;
        extended_->duration = duration;
    } else {
        data_.has_duration = 0;
        if (extended_) {
            extended_->duration = 0u;
            releaseExtendedIfEmpty();
        }
    }
}

const std::string& Item::getText() const {
    static const std::string empty_string;
    return (extended_ && data_.has_text) ? extended_->text : empty_string;
}

void Item::setText(const std::string& text) {
    if (!text.empty()) {
        ensureExtended();
        data_.has_text = 1;
        extended_->text = text;
    } else {
        data_.has_text = 0;
        if (extended_) {
            extended_->text.clear();
            releaseExtendedIfEmpty();
        }
    }
}

const std::string& Item::getDescription() const {
    static const std::string empty_string;
    return (extended_ && data_.has_description) ? extended_->description : empty_string;
}

void Item::setDescription(const std::string& desc) {
    if (!desc.empty()) {
        ensureExtended();
        data_.has_description = 1;
        extended_->description = desc;
    } else {
        data_.has_description = 0;
        if (extended_) {
            extended_->description.clear();
            releaseExtendedIfEmpty();
        }
    }
}

const Position* Item::getTeleportDestination() const {
    return (extended_ && data_.has_teleport && extended_->teleport_dest.has_value()) ? &(*extended_->teleport_dest) : nullptr;
}

void Item::setTeleportDestination(const Position& dest) {
    ensureExtended();
    data_.has_teleport = 1;
    extended_->teleport_dest = dest;
}

void Item::clearTeleportDestination() {
    data_.has_teleport = 0;
    if (extended_) {
        extended_->teleport_dest.reset();
        releaseExtendedIfEmpty();
    }
}

uint32_t Item::getDepotId() const {
    return (extended_ && data_.has_depot) ? extended_->depot_id : 0;
}

void Item::setDepotId(uint32_t id) {
    if (id > 0) {
        ensureExtended();
        data_.has_depot = 1;
        extended_->depot_id = id;
    } else {
        data_.has_depot = 0;
        if (extended_) {
            extended_->depot_id = 0;
            releaseExtendedIfEmpty();
        }
    }
}

uint32_t Item::getDoorId() const {
    return (extended_ && data_.has_door) ? extended_->door_id : 0;
}

void Item::setDoorId(uint32_t id) {
    if (id > 0) {
        ensureExtended();
        data_.has_door = 1;
        extended_->door_id = id;
    } else {
        data_.has_door = 0;
        if (extended_) {
            extended_->door_id = 0;
            releaseExtendedIfEmpty();
        }
    }
}

void Item::setGenericAttribute(std::string_view key, const ExtendedAttributes::AttributeValue& value) {
    ensureExtended();
    if (auto it = extended_->generic_attributes.find(key);
        it != extended_->generic_attributes.end()) {
        it->second = value;
    } else {
        extended_->generic_attributes.emplace(std::string(key), value);
    }
}

const ExtendedAttributes::AttributeValue* Item::getGenericAttribute(std::string_view key) const noexcept {
    if (!extended_ || extended_->generic_attributes.empty()) {
        return nullptr;
    }
    const auto it = extended_->generic_attributes.find(key);
    return (it != extended_->generic_attributes.end()) ? &it->second : nullptr;
}

bool Item::hasGenericAttribute(std::string_view key) const noexcept {
    if (!extended_ || extended_->generic_attributes.empty()) {
        return false;
    }
    return extended_->generic_attributes.contains(key);
}

void Item::eraseGenericAttribute(std::string_view key) {
    if (!extended_ || extended_->generic_attributes.empty()) {
        return;
    }
    if (const auto it = extended_->generic_attributes.find(key);
        it != extended_->generic_attributes.end()) {
        extended_->generic_attributes.erase(it);
        releaseExtendedIfEmpty();
    }
}

const PodiumData* Item::getPodiumData() const noexcept {
    return (extended_ && data_.has_podium && extended_->podium_data.has_value())
               ? &(*extended_->podium_data)
               : nullptr;
}

void Item::setPodiumData(const PodiumData& podium) {
    ensureExtended();
    data_.has_podium = 1;
    extended_->podium_data = podium;
}

void Item::clearPodiumData() noexcept {
    data_.has_podium = 0;
    if (extended_) {
        extended_->podium_data.reset();
        releaseExtendedIfEmpty();
    }
}

bool Item::hasPodiumOutfit() const noexcept {
    return data_.has_podium != 0 && extended_ && extended_->podium_data.has_value();
}

const ExtendedAttributes::GenericAttributeMap& Item::getGenericAttributes() const {
    static const ExtendedAttributes::GenericAttributeMap empty;
    return extended_ ? extended_->generic_attributes : empty;
}

const InvalidOtbmItemData* Item::getInvalidOtbmData() const noexcept {
    return (extended_ && extended_->invalid_otbm_data.has_value())
               ? &(*extended_->invalid_otbm_data)
               : nullptr;
}

void Item::setInvalidOtbmData(std::optional<InvalidOtbmItemData> data) {
    if (data.has_value()) {
        ensureExtended();
        extended_->invalid_otbm_data = std::move(data);
    } else if (extended_) {
        extended_->invalid_otbm_data.reset();
        releaseExtendedIfEmpty();
    }
}

const std::vector<OpaqueTileAttribute>& Item::getOpaqueAttributes() const {
    static const std::vector<OpaqueTileAttribute> empty;
    return extended_ ? extended_->opaque_attributes : empty;
}

void Item::addOpaqueAttribute(OpaqueTileAttribute attr) {
    ensureExtended();
    extended_->opaque_attributes.push_back(std::move(attr));
}

// ========== Container Support ==========

void Item::addContainerItem(std::unique_ptr<Item> item) {
    if (item) {
        ensureExtended();
        extended_->container_items.push_back(std::move(item));
    }
}

void Item::clearContainerItems() noexcept {
    if (!extended_) {
        return;
    }
    if (!extended_->container_items.empty()) {
        extended_->container_items.clear();
    }
    releaseExtendedIfEmpty();
}

const std::vector<std::unique_ptr<Item>>& Item::getContainerItems() const {
    static const std::vector<std::unique_ptr<Item>> empty;
    return extended_ ? extended_->container_items : empty;
}

std::vector<std::unique_ptr<Item>>& Item::mutableContainerItems() {
    ensureExtended();
    return extended_->container_items;
}

// ========== Utility ==========

std::unique_ptr<Item> Item::clone() const {
    return std::make_unique<Item>(*this);
}

bool Item::hasSameState(const Item* other) const {
    if (!other) return false;
    if (this == other) return true;

    if (server_id_ != other->server_id_ ||
        client_id_ != other->client_id_ ||
        owner_brush_id_ != other->owner_brush_id_) {
        return false;
    }

    if (data_.action_id != other->data_.action_id ||
        data_.unique_id != other->data_.unique_id ||
        data_.count != other->data_.count ||
        data_.charges != other->data_.charges ||
        data_.tier != other->data_.tier) {
        return false;
    }

    // Compare extended attributes flags
    if (data_.has_text != other->data_.has_text ||
        data_.has_description != other->data_.has_description ||
        data_.has_teleport != other->data_.has_teleport ||
        data_.has_depot != other->data_.has_depot ||
        data_.has_door != other->data_.has_door ||
        data_.has_duration != other->data_.has_duration ||
        data_.has_podium != other->data_.has_podium) {
        return false;
    }

    const bool has_ext1 = hasNonEmptyExtendedAttributes();
    const bool has_ext2 = other->hasNonEmptyExtendedAttributes();
    if (has_ext1 != has_ext2) {
        return false;
    }
    if (has_ext1) {
        if (extended_->text != other->extended_->text ||
            extended_->description != other->extended_->description ||
            extended_->depot_id != other->extended_->depot_id ||
            extended_->door_id != other->extended_->door_id ||
            extended_->duration != other->extended_->duration ||
            extended_->podium_data != other->extended_->podium_data ||
            extended_->teleport_dest != other->extended_->teleport_dest ||
            extended_->generic_attributes != other->extended_->generic_attributes ||
            extended_->invalid_otbm_data != other->extended_->invalid_otbm_data ||
            extended_->opaque_attributes != other->extended_->opaque_attributes) {
            return false;
        }
        const auto& c1 = extended_->container_items;
        const auto& c2 = other->extended_->container_items;
        if (c1.size() != c2.size()) {
            return false;
        }
        for (size_t i = 0; i < c1.size(); ++i) {
            if (!c1[i]->hasSameState(c2[i].get())) {
                return false;
            }
        }
    }

    return true;
}

} // namespace Domain
} // namespace MapEditor
