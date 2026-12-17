#pragma once
#include "IO/Loader/SourceFragments.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor {
namespace IO {

namespace OtbFlags {
    inline constexpr uint32_t Unpassable = 1u << 0;
    inline constexpr uint32_t BlockMissiles = 1u << 1;
    inline constexpr uint32_t BlockPathfinder = 1u << 2;
    inline constexpr uint32_t HasElevation = 1u << 3;
    inline constexpr uint32_t MultiUse = 1u << 4;
    inline constexpr uint32_t Pickupable = 1u << 5;
    inline constexpr uint32_t Movable = 1u << 6;
    inline constexpr uint32_t Stackable = 1u << 7;
    inline constexpr uint32_t FloorChangeDown = 1u << 8;
    inline constexpr uint32_t FloorChangeNorth = 1u << 9;
    inline constexpr uint32_t FloorChangeEast = 1u << 10;
    inline constexpr uint32_t FloorChangeSouth = 1u << 11;
    inline constexpr uint32_t FloorChangeWest = 1u << 12;
    inline constexpr uint32_t StackOrder = 1u << 13;
    inline constexpr uint32_t Readable = 1u << 14;
    inline constexpr uint32_t Rotatable = 1u << 15;
    inline constexpr uint32_t Hangable = 1u << 16;
    inline constexpr uint32_t HookEast = 1u << 17;
    inline constexpr uint32_t HookSouth = 1u << 18;
    inline constexpr uint32_t CanNotDecay = 1u << 19;
    inline constexpr uint32_t AllowDistanceRead = 1u << 20;
    inline constexpr uint32_t Unused = 1u << 21;
    inline constexpr uint32_t ClientCharges = 1u << 22;
    inline constexpr uint32_t IgnoreLook = 1u << 23;
    inline constexpr uint32_t IsAnimation = 1u << 24;
    inline constexpr uint32_t FullGround = 1u << 25;
    inline constexpr uint32_t ForceUse = 1u << 26;
    inline constexpr uint32_t LookThrough = 1u << 27;
} // namespace OtbFlags

/**
 * OTB (Open Tibia Binary) file version info
 */
struct OtbVersionInfo {
    uint32_t major_version = 0;
    uint32_t minor_version = 0;  // Corresponds to client version
    uint32_t build_number = 0;
    std::string csd_version;
    bool valid = false;
};

/**
 * Result of OTB parsing
 */
struct OtbResult {
    bool success = false;
    OtbVersionInfo version;
    std::vector<ServerItemFragment> items;
    std::string error;
};

/**
 * Reads items.otb files
 * Loads server-side item definitions with server ID -> client ID mapping
 */
class OtbReader {
public:
    /**
     * Read an items.otb file
     * @param path Path to items.otb
     * @return Result with items and version info
     */
    static OtbResult read(const std::filesystem::path& path);

    /**
     * Read only the version info (faster than full read)
     * @param path Path to items.otb
     * @return Version info
     */
    static OtbVersionInfo readVersionInfo(const std::filesystem::path& path);

private:
    enum class OtbAttribute : uint8_t {
        ServerId = 0x10,
        ClientId = 0x11,
        Name = 0x12,
        Description = 0x13,
        Speed = 0x14,
        MaxItems = 0x16,
        Weight = 0x17,
        RotateTo = 0x1E,
        Decay = 0x1F,
        SpriteHash = 0x20,
        MinimapColor = 0x21,
        MaxReadWriteChars = 0x22,
        MaxReadChars = 0x23,
        Light = 0x24,
        Decay2 = 0x25,
        Light2 = 0x2A,
        StackOrder = 0x2B,
        Writeable3 = 0x2C,
        TradeAs = 0x2D,
        Classification = 0x2E
    };

    enum class RootAttribute : uint8_t {
        Version = 0x01
    };
};

} // namespace IO
} // namespace MapEditor
