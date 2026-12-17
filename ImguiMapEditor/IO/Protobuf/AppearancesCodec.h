#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::IO {

enum class PbPlayerAction : int32_t {
    None = 0,
    Look = 1,
    Use = 2,
    Open = 3,
    AutowalkHighlight = 4,
};

enum class PbItemCategory : int32_t {
    Armors = 1,
    Amulets = 2,
    Boots = 3,
    Containers = 4,
    Decoration = 5,
    Food = 6,
    HelmetsHats = 7,
    Legs = 8,
    Others = 9,
    Potions = 10,
    Rings = 11,
    Runes = 12,
    Shields = 13,
    Tools = 14,
    Valuables = 15,
    Ammunition = 16,
    Axes = 17,
    Clubs = 18,
    DistanceWeapons = 19,
    Swords = 20,
    WandsRods = 21,
    PremiumScrolls = 22,
    TibiaCoins = 23,
    CreatureProducts = 24,
    Quiver = 25,
    SoulCores = 26,
    FistWeapons = 27,
};

enum class PbPlayerProfession : int32_t {
    Any = -1,
    None = 0,
    Knight = 1,
    Paladin = 2,
    Sorcerer = 3,
    Druid = 4,
    Monk = 5,
    Promoted = 10,
};

enum class PbAnimationLoopType : int32_t {
    PingPong = -1,
    Infinite = 0,
    Counted = 1,
};

enum class PbHookType : int32_t {
    South = 1,
    East = 2,
};

enum class PbFixedFrameGroup : int32_t {
    OutfitIdle = 0,
    OutfitMoving = 1,
    ObjectInitial = 2,
};

enum class PbWeaponType : int32_t {
    NoWeapon = 0,
    Sword = 1,
    Axe = 2,
    Club = 3,
    Fist = 4,
    Bow = 5,
    Crossbow = 6,
    WandRod = 7,
    Throw = 8,
};

struct ProtobufSpritePhase {
    std::optional<uint32_t> durationMin;
    std::optional<uint32_t> durationMax;
    [[nodiscard]] bool operator==(const ProtobufSpritePhase&) const = default;
};

struct ProtobufSpriteAnimation {
    std::optional<uint32_t> defaultStartPhase;
    std::optional<bool> synchronized;
    std::optional<bool> randomStartPhase;
    std::optional<PbAnimationLoopType> loopType;
    std::optional<uint32_t> loopCount;
    std::vector<ProtobufSpritePhase> spritePhases;
    [[nodiscard]] bool operator==(const ProtobufSpriteAnimation&) const = default;
};

struct ProtobufBox {
    std::optional<uint32_t> x;
    std::optional<uint32_t> y;
    std::optional<uint32_t> width;
    std::optional<uint32_t> height;
    [[nodiscard]] bool operator==(const ProtobufBox&) const = default;
};

struct ProtobufSpriteInfo {
    std::optional<uint32_t> patternWidth;
    std::optional<uint32_t> patternHeight;
    std::optional<uint32_t> patternDepth;
    std::optional<uint32_t> layers;
    std::vector<uint32_t> spriteIds;
    std::optional<ProtobufSpriteAnimation> animation;
    std::optional<uint32_t> boundingSquare;
    std::optional<bool> isOpaque;
    std::vector<ProtobufBox> boundingBoxPerDirection;
    [[nodiscard]] bool operator==(const ProtobufSpriteInfo&) const = default;
};

struct ProtobufFrameGroup {
    std::optional<PbFixedFrameGroup> fixedFrameGroup;
    std::optional<uint32_t> id;
    std::optional<ProtobufSpriteInfo> spriteInfo;
    [[nodiscard]] bool operator==(const ProtobufFrameGroup&) const = default;
};

struct ProtobufBank {
    std::optional<uint32_t> waypoints;
    [[nodiscard]] bool operator==(const ProtobufBank&) const = default;
};

struct ProtobufWrite {
    std::optional<uint32_t> maxTextLength;
    [[nodiscard]] bool operator==(const ProtobufWrite&) const = default;
};

struct ProtobufWriteOnce {
    std::optional<uint32_t> maxTextLengthOnce;
    [[nodiscard]] bool operator==(const ProtobufWriteOnce&) const = default;
};

struct ProtobufHook {
    std::optional<PbHookType> direction;
    [[nodiscard]] bool operator==(const ProtobufHook&) const = default;
};

struct ProtobufLight {
    std::optional<uint32_t> brightness;
    std::optional<uint32_t> color;
    [[nodiscard]] bool operator==(const ProtobufLight&) const = default;
};

struct ProtobufShift {
    std::optional<int32_t> x;
    std::optional<int32_t> y;
    [[nodiscard]] bool operator==(const ProtobufShift&) const = default;
};

struct ProtobufHeight {
    std::optional<uint32_t> elevation;
    [[nodiscard]] bool operator==(const ProtobufHeight&) const = default;
};

struct ProtobufAutomap {
    std::optional<uint32_t> color;
    [[nodiscard]] bool operator==(const ProtobufAutomap&) const = default;
};

struct ProtobufLenshelp {
    std::optional<uint32_t> id;
    [[nodiscard]] bool operator==(const ProtobufLenshelp&) const = default;
};

struct ProtobufClothes {
    std::optional<uint32_t> slot;
    [[nodiscard]] bool operator==(const ProtobufClothes&) const = default;
};

struct ProtobufDefaultAction {
    std::optional<PbPlayerAction> action;
    [[nodiscard]] bool operator==(const ProtobufDefaultAction&) const = default;
};

struct ProtobufMarketData {
    std::optional<PbItemCategory> category;
    std::optional<uint32_t> tradeAsObjectId;
    std::optional<uint32_t> showAsObjectId;
    std::optional<std::string> name;
    std::vector<PbPlayerProfession> restrictToProfession;
    std::optional<uint32_t> minimumLevel;
    [[nodiscard]] bool operator==(const ProtobufMarketData&) const = default;
};

struct ProtobufNpcSaleEntry {
    std::optional<std::string> name;
    std::optional<std::string> location;
    std::optional<uint32_t> salePrice;
    std::optional<uint32_t> buyPrice;
    std::optional<uint32_t> currencyObjectTypeId;
    std::optional<std::string> currencyQuestFlagDisplayName;
    [[nodiscard]] bool operator==(const ProtobufNpcSaleEntry&) const = default;
};

struct ProtobufChangedToExpire {
    std::optional<uint32_t> formerObjectTypeId;
    [[nodiscard]] bool operator==(const ProtobufChangedToExpire&) const = default;
};

struct ProtobufCyclopedia {
    std::optional<uint32_t> cyclopediaType;
    [[nodiscard]] bool operator==(const ProtobufCyclopedia&) const = default;
};

struct ProtobufUpgradeClassification {
    std::optional<uint32_t> upgradeClassification;
    [[nodiscard]] bool operator==(const ProtobufUpgradeClassification&) const = default;
};

struct ProtobufSkillWheelGem {
    std::optional<uint32_t> gemQualityId;
    std::optional<uint32_t> vocationId;
    [[nodiscard]] bool operator==(const ProtobufSkillWheelGem&) const = default;
};

struct ProtobufImbueable {
    std::optional<uint32_t> slotCount;
    [[nodiscard]] bool operator==(const ProtobufImbueable&) const = default;
};

struct ProtobufProficiency {
    std::optional<uint32_t> proficiencyId;
    [[nodiscard]] bool operator==(const ProtobufProficiency&) const = default;
};

struct ProtobufTransparencyLevel {
    std::optional<uint32_t> level;
    [[nodiscard]] bool operator==(const ProtobufTransparencyLevel&) const = default;
};

struct ProtobufWingsOffset {
    std::optional<int32_t> northX;
    std::optional<int32_t> northY;
    std::optional<int32_t> eastX;
    std::optional<int32_t> eastY;
    std::optional<int32_t> southX;
    std::optional<int32_t> southY;
    std::optional<int32_t> westX;
    std::optional<int32_t> westY;
    [[nodiscard]] bool operator==(const ProtobufWingsOffset&) const = default;
};

struct ProtobufAppearanceFlags {
    std::optional<ProtobufBank> bank;
    bool clip = false;
    bool bottom = false;
    bool top = false;
    bool container = false;
    bool cumulative = false;
    bool usable = false;
    bool forceuse = false;
    bool multiuse = false;
    std::optional<ProtobufWrite> write;
    std::optional<ProtobufWriteOnce> writeOnce;
    bool liquidpool = false;
    bool unpass = false;
    bool unmove = false;
    bool unsight = false;
    bool avoid = false;
    bool noMovementAnimation = false;
    bool take = false;
    bool liquidcontainer = false;
    bool hang = false;
    std::optional<ProtobufHook> hook;
    bool rotate = false;
    std::optional<ProtobufLight> light;
    bool dontHide = false;
    bool translucent = false;
    std::optional<ProtobufShift> shift;
    std::optional<ProtobufHeight> height;
    bool lyingObject = false;
    bool animateAlways = false;
    std::optional<ProtobufAutomap> automap;
    std::optional<ProtobufLenshelp> lenshelp;
    bool fullbank = false;
    bool ignoreLook = false;
    std::optional<ProtobufClothes> clothes;
    std::optional<ProtobufDefaultAction> defaultAction;
    std::optional<ProtobufMarketData> market;
    bool wrap = false;
    bool unwrap = false;
    bool topeffect = false;
    std::vector<ProtobufNpcSaleEntry> npcSaleData;
    std::optional<ProtobufChangedToExpire> changedToExpire;
    bool corpse = false;
    bool playerCorpse = false;
    std::optional<ProtobufCyclopedia> cyclopediaItem;
    bool ammo = false;
    bool showOffSocket = false;
    bool reportable = false;
    std::optional<ProtobufUpgradeClassification> upgradeClassification;
    bool reverseAddonsEast = false;
    bool reverseAddonsWest = false;
    bool reverseAddonsSouth = false;
    bool reverseAddonsNorth = false;
    bool wearout = false;
    bool clockexpire = false;
    bool expire = false;
    bool expirestop = false;
    bool decoItemKit = false;
    std::optional<ProtobufSkillWheelGem> skillwheelGem;
    bool dualWielding = false;
    std::optional<ProtobufImbueable> imbueable;
    std::optional<ProtobufProficiency> proficiency;
    std::vector<PbPlayerProfession> restrictToVocation;
    std::optional<uint32_t> minimumLevel;
    std::optional<PbWeaponType> weaponType;
    bool hookSouth = false;
    bool hookEast = false;
    std::optional<ProtobufTransparencyLevel> transparencyLevel;
    std::optional<ProtobufWingsOffset> wingsOffset;
    [[nodiscard]] bool operator==(const ProtobufAppearanceFlags&) const = default;
};

struct ProtobufAppearance {
    std::optional<uint32_t> id;
    std::vector<ProtobufFrameGroup> frameGroups;
    std::optional<ProtobufAppearanceFlags> flags;
    std::optional<std::string> name;
    std::optional<std::string> description;
    [[nodiscard]] bool operator==(const ProtobufAppearance&) const = default;
};

struct SpecialMeaningIds {
    std::optional<uint32_t> goldCoinId;
    std::optional<uint32_t> platinumCoinId;
    std::optional<uint32_t> crystalCoinId;
    std::optional<uint32_t> tibiaCoinId;
    std::optional<uint32_t> stampedLetterId;
    std::optional<uint32_t> supplyStashId;
    std::optional<uint32_t> standardRewardChestId;
    std::optional<uint32_t> blankImbuementScrollId;
    [[nodiscard]] bool operator==(const SpecialMeaningIds&) const = default;
};

struct ProtobufAppearancesDocument {
    std::vector<ProtobufAppearance> objects;
    std::vector<ProtobufAppearance> outfits;
    std::vector<ProtobufAppearance> effects;
    std::vector<ProtobufAppearance> missiles;
    std::optional<SpecialMeaningIds> specialMeaningAppearanceIds;
    [[nodiscard]] bool operator==(const ProtobufAppearancesDocument&) const = default;
};

class AppearancesCodec {
public:
    AppearancesCodec() = delete;

    [[nodiscard]] static bool loadFromBytes(std::span<const uint8_t> bytes,
                                            ProtobufAppearancesDocument& out,
                                            std::string& error);

    [[nodiscard]] static bool loadFromFile(const std::filesystem::path& path,
                                           ProtobufAppearancesDocument& out,
                                           std::string& error);
};

namespace detail {
[[nodiscard]] bool decodeAppearanceFlags(std::span<const uint8_t> bytes,
                                         ProtobufAppearanceFlags& out,
                                         std::string& error);
} // namespace detail

} // namespace MapEditor::IO
