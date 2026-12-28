# Plan architektury i refaktoryzacji: 3-osiowy system formatu map (`ServerFamily` × `ClientVersion` × `MapFormatProfile`)

> **Status**: Zaktualizowany projekt architektoniczny (model 3-osiowy, bez profili per wersja klienta / per fork; gotowy do wdrożenia w 5 falach `/swarm`).  
> **Rodziny silników (wyłącznie 3 ogólne rodziny)**: **`TFS`**, **`Canary`**, **`SRV`**.  
> **Aktywnie weryfikowane serwery**: `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`, `Canary 15.25`, `Crystal 15.30` — wszystkie obsługiwane naturalną kompozycją `ServerFamily` + bramki z `ClientVersion` + przełączniki per mapa (bez tworzenia 60 profili serwerowych!).  
> **Przyszłe rozszerzenia (reguła 3 miesięcy)**: niestandardowe forki (np. `TVP` w późniejszej fazie), `OTBM v7`, custom flagi kafelków, custom atrybuty przedmiotów i custom spawny — wpinane lokalnie bez rozcinania pętli bazowych.  
> **Podstawa audytowa**: 100% pokrycia wszystkich nie-TVP rozbieżności P0/P1/P2 z [`docs/server-parity-audit-report.md`](server-parity-audit-report.md) (65/65 wpisów rozliczonych jawnie).

---

## 1. Cel i zasady projektowe

Audyt względem 7 serwerów referencyjnych wykazał, że obecne wiązanie reguł serializacji, sidecarów, płynów i walidacji bezpośrednio z samym `OtbmVersion` (`V1..V5`) prowadzi do poważnych błędów P0/P1. Jednocześnie tworzenie osobnego „profilu serwera” dla każdej wersji klienta i forka (`tfs-8.0`, `tfs-8.60`, `tfs-10.98`, `tfs-zones-10.98`, `canary-15.25`, `crystal-15.30`) nie skaluje się — serwery współdzielą prawie wszystko i różnią się tylko:
1. **rodziną silnika** (`TFS` vs `Canary` vs `SRV`),
2. **bramkami wersyjnymi** zależnymi od wybranego klienta (`ClientVersion` — dokładnie tak, jak działają same serwery!),
3. **kilkoma kompozycyjnymi opcjami formatu na mapie** (`GZIP`, `AttributeMap 128`, `ZoneSystem`, `SpawnCodec`, `FluidMapping`, `OtbmVersion`).

### 3 ortogonalne osie (zero eksplozji profili)

| Oś | Pliki w `Domain/` | Rola |
| --- | --- | --- |
| **1. `ServerFamily`** | `Domain/FormatRules.h` | Wyłącznie **3 ogólne rodziny silników**: `Tfs`, `Canary`, `Srv`. Określa bazowy kontrakt silnika (źródło prawdy itemów, parser atrybutów kafelka, domyślne sidecary, reguły domków/stref/spawnów, limity stringów). |
| **2. `ClientVersion`** *(już istnieje)* | `Domain/ClientVersion.{h,cpp}`, `Domain/ClientVersionTypes.h` | Zasoby klienta (`OTB` / `Protobuf` / `SRV` / `DAT`), automatyczny wybór domyślnej rodziny (`OTB -> Tfs`, `Protobuf -> Canary`, `SRV -> Srv`) oraz **bramkowanie cech wersyjnych** w ramach rodziny (np. w `TFS`: OTB v2 `< 810` vs v3 `>= 810`, `Charges (22)` `>= 800`, `Podium (40)`/`Tier (41)` i `transformDeEquipTo` `>= 1097`). |
| **3. `MapFormatProfile`** *(na `ChunkedMap`)* | `Domain/MapFormatProfile.h`, `Domain/OtbmVersion.h` | Konkretna, per-mapa kompozycja przełączników i pluggable kodeków: `server_family`, `otbm_version` (`V1..V6`), `compress_gzip`, `use_attribute_map`, `zone_system_id`, `spawn_mode` + `spawn_codec_id`, `fluid_mapping`. |

Wszystkie warstwy (`IO/`, `Services/`, `Rendering/`, `UI/`) konsumują wynik **jednej czystej, bezstanowej funkcji** w `Domain/FormatRules.{h,cpp}`:
```cpp
Domain::EffectiveFormatRules resolveFormatRules(
    const Domain::MapFormatProfile &map_profile,
    const Domain::ClientVersion *client = nullptr,
    uint32_t map_items_major = 0,
    uint32_t map_items_minor = 0) noexcept;
```
Zero rejestrów profili per wersja, zero singletonów, zero `if (canary)` rozsianych po kodzie, zero naruszeń warstw `AGENTS.md` / `tools/check_arch.py`!

### Czystość warstw i kontrola limitu 750 linii (`AGENTS.md`)

- `Domain/` ma **zero** zależności zewnętrznych (`ClientVersion` i `ClientTemplate` żyją już w `Domain/`).
- `IO/` nigdy nie importuje `Services/` — otrzymuje `Domain::EffectiveFormatRules` (czysty POD/struct z `Domain/`) w opcjach `OtbmWriteOptions` / `OtbmReadOptions` / `SpawnWriteOptions`.
- `Rendering/` pozostaje w 100% wolne od `<imgui.h>` i nie zależy od `Services/SettingsRegistry` — konsumuje lekki POD `Domain::RenderParityFlags` wyliczony z `EffectiveFormatRules`.
- `UI/` nigdy nie importuje `Application/` ani `Presentation/` — widoki operują na DTO i czystych funkcjach z `Domain/FormatRules.h`.
- **Kontrola gorących plików (limit 750 linii)**: `ItemDefinitionResolver.cpp` (598), `TileActionService.cpp` (567), `SpawnXmlReader.cpp` (535), `IngamePreviewTilePass.cpp` (531), `ItemXmlReader.cpp` (501), `ClientDataService.cpp` (501), `OtbmIdConverter.cpp` (498), `NewMapPanel.cpp` (464). Wydzielamy wyspecjalizowanych współpracowników: `IO/Otbm/OtbmItemAttrCodec.{h,cpp}`, `IO/Spawns/{UnifiedTfsSpawnCodec,SplitCanarySpawnCodec}.{h,cpp}`, `Services/ItemXmlOverrideApplier.{h,cpp}`, `Services/Map/MapParityValidator.{h,cpp}` oraz współdzielony `UI/Widgets/MapFormatOptionsWidget.{h,cpp}`.

---

## 2. Kluczowe decyzje architektoniczne (ADRs & YAGNI Cuts)

### 2.1. Odrzucony over-engineering (YAGNI Cuts)

| Rozważany element | Decyzja | Uzasadnienie techniczne |
| --- | --- | --- |
| Rejestr profili per wersja/fork (`tfs-8.0`, `tfs-8.60`, `canary-15.25`, `crystal-15.30`) | **ODRZUCONE** -> model 3-osiowy (`ServerFamily` × `ClientVersion` × `MapFormatProfile`) | Eliminuje eksplozję 60+ niemal identycznych profili i usuwa cały boilerplate `ServerProfileRegistry` / `SettingsRegistry` / `UIFactoryContext`. Różnice między `TFS 8.0`/`8.60`/`10.98` wynikają z `ClientVersion`; różnice między `TFS` a `TFS-ZONES` to opcja `zone_system_id`; różnice między `Canary` a `Crystal` to dwa checkboxy (`compress_gzip`, `use_attribute_map`). |
| Nazewnictwo `"CipSoft"` | **ODRZUCONE** -> wyłącznie **`TFS`**, **`Canary`**, **`SRV`** | Spójna terminologia ekosystemu OpenTibia we wszystkich enumach (`ServerFamily`, `FluidMapping`, `ItemDefPrecedence`) i etykietach UI. |
| Wirtualne `IO::ICustomItemAttrCodec` + osobne `KnownOpaqueAttrSpec` | **ODRZUCONE** -> jedna `constexpr` tablica `Domain::CustomItemAttrRule` | Obsługuje dwukierunkowo zarówno TFS `17..21`, jak i przyszłe natywne bajty (np. `23..28` lub własny bajt `42`) z zapisem w `Item::generic_attributes` (lub `opaque_attributes`), zero vtable i zero wzrostu `sizeof(Item)`. |
| `IO::ITileFlagCodec` + `TileFlagCodecRegistry` | **ODRZUCONE** -> symetryczne rozszerzenie istniejącego `IO::IZoneCodec` | `IO/Zones/IZoneCodec.h` ma już `tileFlagMaskFor()` i `writeOtbmTileFlagTrailingBytes()`. Dodanie pary odczytu `handledTileFlagMask()` + `readOtbmTileFlagTrailingBytes()` likwiduje twardą obsługę `0x0040` w `OtbmFastTileParser.cpp:337-360` bez dublowania rejestru. |
| `IO::IHouseCodec` | **ODRZUCONE** | Jeden schemat `*-house.xml` we wszystkich rodzinach OTBM; wystarczy `HouseWriteOptions { bool omit_zero_tile_houses; }`. |
| `IO::ISpawnCodec` + lekki `SpawnCodecRegistry` | **PRZYJĘTE (wyłącznie w `IO/`)** | Rozbija 535-liniowy `SpawnXmlReader.cpp` na czyste `UnifiedTfsSpawnCodec` i `SplitCanarySpawnCodec` (`< 350` linii każdy) oraz daje czysty punkt wpięcia pod niestandardowe formaty spawnów. |
| Osobny skaner `MapProfileMigrationAnalyzer` | **ODRZUCONE** -> scalone z `Services/Map/MapParityValidator` | Jeden skaner z per-chunk cache (`ChunkParitySummary`) obsługuje zarówno `analyzeFormatChange(...)` w `MapPropertiesDialog`, jak i pre-save gate oraz `MapParityValidatorDialog`. |

### 2.2. Tabela ujednoliconych decyzji (ADRs)

| ADR | Obszar | Kanoniczna decyzja |
| --- | --- | --- |
| **ADR-01** | Przekazanie reguł do `Rendering/` | **`Domain::RenderParityFlags`** (lekki POD budowany przez `EffectiveFormatRules::toRenderParityFlags()`). `Rendering/` nie zna `Services/SettingsRegistry` ani reguł domków. |
| **ADR-02** | Światło itemów (`P1-30`) | **`ItemType::light_level` / `light_color`** przechowują prawdę wizualną klienta (DAT/appearances; fallback do OTB wyłącznie gdy brak DAT). Światło OTB trafia do `ItemType::otb_light_level` / `otb_light_color` dla inspektora. |
| **ADR-03** | Kontrakt opcji `IO/Otbm` (`P1-10`) | `IO::OtbmWriteOptions` przyjmuje `Domain::EffectiveFormatRules rules` (lekka, czysto kopiowalna struktura bez alokacji sterty!), `std::filesystem::path logical_output_path` oraz `OtbmSidecarOverrides sidecars`. Zero zależności `IO -> Services`. |
| **ADR-04** | Single source of truth na `ChunkedMap` + Undo | `Domain::MapFormatProfile` jest jedynym źródłem prawdy dla `server_family`, `otbm_version` (`Domain::OtbmVersion`), `compress_gzip`, `use_attribute_map`, `spawn_mode`/`spawn_codec_id`, `zone_system_id`, `fluid_mapping`. Usuwamy pole `ChunkedMap::is_compressed_` (akcesory delegują do `format_profile_`). Rozszerzamy **`Domain::History::MapPropertiesSnapshot`** (`MapMetadataDeltas.h:75`, `HistoryManager.cpp:87`, `HistoryEntry.cpp:122`) o `format_profile` oraz `items_major_version`/`items_minor_version`. |
| **ADR-05** | Multi-tab workspace locking | `ClientVersionManager` blokuje między kartami wyłącznie `spawn_mode` i `zone_system_id` (`isSecondMapCompatibleWith`), **nigdy** `compress_gzip` ani `use_attribute_map`. Karta Canary (nieskompresowana + `AttributeMap 128`) i karta Crystal (GZIP, bez `128`) współistnieją pod jednym klientem Protobuf. Przejście `OTB <-> Protobuf` wymaga **Save Converted Copy...**. |
| **ADR-06** | Domyślne kierunki `PodiumData` (`P0-05`) i `Creature` (`P1-13`) | `PodiumData`: `rules.item_attrs.default_podium_direction` (`2` South dla `Canary`, `0` North dla `TFS`) inicjalizuje nowe podium oraz brakujące `"LookDirection"` w `AttributeMap 128`, zachowując jawne `0` z attr `40`. `Creature`: `CreatureBrush` zachowuje `2` (South, parzystość RME), natomiast `SpawnXmlReader` dla pominiętego `direction` w XML przyjmuje `0` (North, spójnie z serwerami). |
| **ADR-07** | Uniwersalne węzły OTBM (`P0-01`, `P0-02`) | Pusty `OTBM_WAYPOINTS` dla `V3+` oraz niepusty `OTBM_MAP_DATA` (fallback `01 00 00` przy 0 atrybutach) są bezpieczne na wszystkich serwerach `TFS` i `Canary` — włączone uniwersalnie dla wszystkich map OTBM. |
| **ADR-08** | Diagnostyka zapisu i rozdział Undo | Dodajemy `IO::OtbmWriteDiagnostics` na `OtbmWriteResult` / `MapSaveResult` oraz `ambiguous_client_to_server_count` na `OtbmIdConverter::ConvertResult` (`P1-26`). `MapCleanupService` pozostaje **non-undoable** (`MapCleanupService.h:30`); 1-click naprawy w `MapParityValidator` idą wyłącznie przez `HistoryManager` (współdzieląc tylko czyste predykaty). |

### 2.3. Inwarianty pamięciowe, hot-path i `TileSnapshot`

1. **`sizeof(Domain::Item) <= 48 B` (`static_assert` w `Domain/Item.cpp`)**: `PodiumData::look_type_ex` oraz `generic_attributes` żyją w leniwie alokowanym `ExtendedAttributes` -> **+0 B na `Item`**.
2. **`sizeof(Domain::Tile) <= 120 B` (`static_assert` w `Domain/Tile.cpp`)**: poszerzenie `TileFlag` z `uint16_t` do `uint32_t` wymaga przestawienia pól w `Domain/Tile.h` (wypełnia istniejącą lukę 2 B paddingu, unikając skoku do 128 B i +32–64 MB RAM na dużej mapie):
   ```cpp
   Position position_;                 // 0..12
   TileFlag flags_ = TileFlag::None;   // 12..16 (uint32_t)
   uint32_t house_id_ = 0;             // 16..20
   uint16_t cached_podium_count_ = 0;  // 20..22
   bool optional_border_ = false;      // 22..23
   bool has_ground_ = false;           // 23..24
   uint64_t next_entity_token_ = 1;    // 24..32 -> łącznie nadal 120 B (+0 B!)
   ```
3. **Synchronizacja `Domain/History/TileSnapshot.cpp` (obowiązkowa w Fali 1)**:
   - Linie `244, 346`: poszerzyć serializację `TileFlag` z `uint16_t` na **`uint32_t`**.
   - Linie `118, 205`: dodać `podium->look_type_ex` (`uint16_t`).
   - Linie `289-297, 405-417`: serializować `Creature::weight` i `CreatureAlternative::weight` jako `[uint8_t has_weight]` + opcjonalny `uint32_t`.
4. **Zero alokacji w pętli renderującej (`P1-03`)**: nie używać `std::stable_partition` w `TileRendererDiagonal.cpp` i `IngamePreviewTilePass.cpp` (alokacja `get_temporary_buffer` na MSVC); zastosować dwuprzebiegową pętlę (`order == 1`, potem `order != 1`).

---

## 3. Model Domeny i Wyliczanie Reguł (`Domain/`)

### 3.1. `Domain/OtbmVersion.h` (wyłącznie kontener binarny)

```cpp
#pragma once
#include <cstdint>

namespace MapEditor::Domain {

enum class OtbmVersion : uint32_t {
  V1 = 0,
  V2 = 1,
  V3 = 2,
  V4 = 3,
  V5 = 4,
  V6 = 5, // Canary OTBM v6 (raw_version = 5, P0-04)
};

inline constexpr uint32_t kOtbmVersionMin = static_cast<uint32_t>(OtbmVersion::V1);
inline constexpr uint32_t kOtbmVersionMax = static_cast<uint32_t>(OtbmVersion::V6);

[[nodiscard]] constexpr uint32_t toRawOtbmVersion(OtbmVersion v) noexcept {
  return static_cast<uint32_t>(v);
}
[[nodiscard]] constexpr uint32_t toDisplayOtbmVersion(OtbmVersion v) noexcept {
  return toRawOtbmVersion(v) + 1u;
}
[[nodiscard]] constexpr uint16_t otbmVersionBit(OtbmVersion v) noexcept {
  const uint32_t raw = toRawOtbmVersion(v);
  return raw < 16u ? static_cast<uint16_t>(1u << raw) : uint16_t{0};
}
[[nodiscard]] constexpr bool isOtbmVersion(uint32_t raw, OtbmVersion v) noexcept {
  return raw == toRawOtbmVersion(v);
}
[[nodiscard]] constexpr bool otbmSupportsInlineWaypoints(OtbmVersion v) noexcept {
  return toRawOtbmVersion(v) >= toRawOtbmVersion(OtbmVersion::V3);
}

} // namespace MapEditor::Domain
```
*(Usunięte po migracji w Fali 2: `otbmSupportsNativeTier`, `otbmSupportsAttributeMap`, `otbmOmitsPodiumOutfit`, `otbmSupportsClassificationTiers`.)*

### 3.2. `Domain/FluidColorMap.h` (3 dialekty: `Tfs`, `Canary`, `Srv` + detekcja `P0-07`)

```cpp
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace MapEditor::Domain {

enum class FluidMapping : uint8_t {
  Tfs    = 0, // TFS 8.0..10.98 (bit-packed 0..43, fluid & 7)
  Canary = 1, // Canary / Crystal 12.x..15.x (sekwencyjne 0..20)
  Srv    = 2, // SRV / klasyczne 7.x (sekwencyjne 0..12, >=13 -> 0)
};

struct FluidXmlEntry {
  uint16_t id = 0;
  std::string_view name;
};

[[nodiscard]] constexpr uint8_t serverFluidToSpritePattern(
    uint16_t server_fluid, FluidMapping mapping) noexcept;
[[nodiscard]] constexpr std::span<const FluidTypeInfo>
validFluidTypesForMapping(FluidMapping mapping) noexcept;
[[nodiscard]] constexpr std::string_view
fluidIdToName(uint16_t fluid_id, FluidMapping mapping) noexcept;
[[nodiscard]] constexpr uint16_t
translateFluidId(uint16_t fluid_id, FluidMapping from, FluidMapping to) noexcept;
[[nodiscard]] std::optional<FluidMapping>
detectFluidMapping(std::span<const FluidXmlEntry> entries) noexcept;

} // namespace MapEditor::Domain
```
*(W Fali 1 domyślny parametr `= FluidMapping::Tfs` pozwala utrzymać zielony build; w Fali 4 usuwamy wartość domyślną, by kompilator wymusił 100% jawnego przekazania.)*

### 3.3. `Domain/MapFormatProfile.h` i `Domain/FormatRules.h`

```cpp
// Domain/MapFormatProfile.h
#pragma once
#include "Domain/FluidColorMap.h"
#include "Domain/OtbmVersion.h"
#include <cstdint>
#include <string>

namespace MapEditor::Domain {

enum class ServerFamily : uint8_t {
  Tfs    = 0, // Cała rodzina TFS / OTB (7.x - 10.98+, w tym TFS-ZONES)
  Canary = 1, // Cała rodzina Canary / Protobuf (Canary, Crystal, OTServBR)
  Srv    = 2, // Rodzina SRV / .sec (items.srv + sektory)
};

enum class FormatDetectionSource : uint8_t {
  ExplicitUser,       // Jawnie ustawione w New Map / Map Properties
  DetectedFromFile,   // Wykryte z nagłówka/bajtów otwieranej mapy
  InferredFromClient, // Wywnioskowane z aktywnego ClientVersion
};

struct MapFormatProfile {
  ServerFamily server_family = ServerFamily::Tfs;
  FormatDetectionSource source = FormatDetectionSource::InferredFromClient;
  MapContainerFormat container_format = MapContainerFormat::Otbm;
  OtbmVersion otbm_version = OtbmVersion::V3;
  bool compress_gzip = false;
  bool use_attribute_map = false; // Canary: true (attr 128 podium/desc/tier/custom) vs false (strict 9-attr Crystal)
  SpawnStorageMode spawn_mode = SpawnStorageMode::Unified;
  std::string spawn_codec_id = "tfs-unified";
  ZoneSystemId zone_system_id;    // "" | "tfs" | "canary" | custom
  FluidMapping fluid_mapping = FluidMapping::Tfs;

  [[nodiscard]] bool hasZones() const noexcept { return !zone_system_id.empty(); }
  [[nodiscard]] bool usesSplitSpawns() const noexcept {
    return spawn_mode == SpawnStorageMode::SplitMonsterNpc;
  }
  [[nodiscard]] bool isSecondMapCompatibleWith(
      const MapFormatProfile &workspace_intent) const noexcept;
  bool operator==(const MapFormatProfile &) const = default;
};

} // namespace MapEditor::Domain
```

```cpp
// Domain/FormatRules.h
#pragma once
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/MapFormatProfile.h"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor::Domain {

enum class ItemDefPrecedence : uint8_t {
  TfsOtb,         // OTB + XML: flagi gameplay/wire; DAT: wyłącznie wizualia (P0-12)
  CanaryProtobuf, // appearances.dat + XML: flagi + wareId/wrapkit/proficiency (P0-16)
  Srv,            // items.srv + DAT wizualny
  DatOnly,        // Fallback gdy brak OTB/Protobuf/SRV
};

enum class TileAttrParserMode : uint8_t {
  Loop,             // TFS: pętla atrybutów (opaque zapisywane PO OTBM_ATTR_ITEM)
  SinglePassStrict, // Canary: max 1 TILE_FLAGS + max 1 inline ITEM, zero opaque (P0-06)
};

enum class PodiumWireEncoding : uint8_t {
  None,                  // TFS < 10.97 lub Canary przy use_attribute_map == false (Crystal)
  OtbmAttr40,            // TFS >= 10.97 (15 B attr 40)
  CanaryAttributeMap128, // Canary przy use_attribute_map == true (P0-05)
};

enum class ItemAttrMask : uint32_t {
  None              = 0,
  ActionId          = 1u << 0,  // 4
  UniqueId          = 1u << 1,  // 5
  Text              = 1u << 2,  // 6
  Desc              = 1u << 3,  // 7 (natywny; Canary przy use_attribute_map używa "desc" w 128)
  TeleportDest      = 1u << 4,  // 8
  DepotId           = 1u << 5,  // 10
  RuneCharges       = 1u << 6,  // 12
  HouseDoorId       = 1u << 7,  // 14
  Count             = 1u << 8,  // 15
  Duration          = 1u << 9,  // 16
  RuntimeState17_21 = 1u << 10, // 17..21 (DecayingState..SleepStart)
  Charges           = 1u << 11, // 22 (u16)
  PodiumOutfit      = 1u << 12, // 40 (15 B)
  Tier              = 1u << 13, // 41 (1 B)
  AttributeMap      = 1u << 14, // 128 (Key-Value map)
  OpaqueUnknown     = 1u << 15, // Re-emisja nieznanych bajtów itemu (false dla Canary)
  kCore             = ActionId | UniqueId | Text | TeleportDest | DepotId | HouseDoorId | Count | Charges,
};

enum class CustomAttrWireFormat : uint8_t { U8, U16, U32, StringU16 };

struct CustomItemAttrRule {
  uint8_t wire_id = 0;
  CustomAttrWireFormat format = CustomAttrWireFormat::U16;
  std::string_view generic_key; // Pusty => opaque_attributes; niepusty => Item::generic_attributes
};

enum class HouseTilePolicy : uint8_t {
  None                    = 0,
  DisallowZeroTileHouses  = 1u << 0, // P0-09: TFS & Canary
  DropMovables            = 1u << 1, // P0-14: TFS & Canary
  DropBedsAndTrashHolders = 1u << 2, // P0-14: Canary
  DropFlagOnlyTiles       = 1u << 3, // P1-29: Canary (tile.isEmpty(true))
};

enum class StackOrderQuirks : uint8_t {
  None                    = 0,
  LifoEqualTopOrderHint   = 1u << 0, // P1-01: opcjonalny podgląd quirk'a TFS 10.98 (>=)
  LastGroundWinsAlways    = 1u << 1, // P1-04: Canary (vs TFS house/non-null first-wins)
  ClampEmptySplashToWater = 1u << 2, // P1-06: Canary strict/Crystal (splash 0 -> 1)
  LastDuplicateTileWins   = 1u << 3, // P2-16: TFS & Canary
  ReserveLocalPlayerSlot  = 1u << 4, // P0-18: Canary rezerwuje 10. slot dla gracza
};

struct RenderParityFlags {
  FluidMapping fluid_mapping = FluidMapping::Tfs;
  uint8_t default_podium_direction = 0;   // 2 (South) dla Canary
  uint8_t max_tile_visible_things = 10;   // P0-18
  StackOrderQuirks stack_quirks = StackOrderQuirks::None;
  bool disallow_deprecated_items = false; // P0-15 (TFS)
  bool skip_zero_client_id = false;       // P1-28 (Canary strict)
  bool remap_tantugly_podium_ex = false;  // P0-05 (Canary attr 128)
  bool operator==(const RenderParityFlags &) const noexcept = default;
};

struct EffectiveFormatRules {
  ServerFamily server_family = ServerFamily::Tfs;
  ItemDefPrecedence item_def_precedence = ItemDefPrecedence::TfsOtb;
  FluidMapping fluid_mapping = FluidMapping::Tfs;

  // OTBM kontener i nagłówek
  uint16_t supported_otbm_versions_mask = 0;
  OtbmVersion default_otbm_version = OtbmVersion::V3;
  uint32_t min_items_major = 3;
  uint32_t min_items_minor = 8;
  uint32_t default_items_major = 3;
  uint32_t default_items_minor = 57;
  bool warn_items_major_below_3 = false; // Canary odrzuca 0.0 (P0-17); 4.4 działa wszędzie
  bool require_non_empty_map_data = true;       // P0-02
  bool require_waypoints_node_on_v3_plus = true; // P0-01
  bool supports_gzip_warning_on_tfs = true;     // GZIP ostrzega na TFS; dozwolone w Canary (z info o toggleCompressedMap)
  bool supports_v1_inline_count = false;        // P1-06
  bool supports_charges_u16 = true;             // P1-06 / P1-07
  uint32_t max_string_bytes = 65535;            // 8192 dla Canary (P2-10)
  bool warns_on_non_utf8_0xfd = false;          // true dla Canary (P2-10)

  // Atrybuty itemów i podium
  ItemAttrMask allowed_item_attrs = ItemAttrMask::kCore | ItemAttrMask::Desc;
  PodiumWireEncoding podium_encoding = PodiumWireEncoding::None;
  bool encode_desc_in_attribute_map = false; // true dla Canary z use_attribute_map (P0-04)
  bool encode_tier_in_attribute_map = false;
  bool supports_classification_tiers = false;
  bool podium_supports_look_type_ex = false; // true dla Canary z use_attribute_map (P0-05)
  bool remap_tantugly_podium_ex = false;
  uint8_t default_podium_direction = 0;      // 2 (South) dla Canary
  std::span<const CustomItemAttrRule> custom_native_attrs{};

  // Kafelki, flagi, strefy, spawny, domki
  TileAttrParserMode tile_attr_mode = TileAttrParserMode::Loop;
  uint32_t supported_tile_flags_mask = 0x001Fu; // Bity 0..4 (bit 5 Refresh obsługiwany round-trip / pod przyszłe rozszerzenia)
  bool mutually_exclusive_pvp_flags = true;     // P1-11
  uint8_t max_tile_visible_things = 10;         // P0-18

  bool allow_ext_spawn_npc_23 = false;          // true dla Canary (P0-08)
  int32_t min_spawn_time_sec = 10;              // 10 TFS, 1 Canary (P0-11)
  uint8_t default_spawn_direction = 0;          // 0 (North) przy braku w XML (P1-13)
  bool disallow_duplicate_monster_per_tile = false; // true dla Canary (P1-15)

  bool allow_ext_zone_file_24 = false;          // true dla Canary (P0-08)
  bool allow_canary_tile_zone_19 = false;       // true dla Canary (P1-12)
  bool allow_tfs_zone_flag_0x0040 = false;      // true dla TFS
  bool rejects_default_zone_name = false;       // true dla Canary (P1-12)
  bool case_sensitive_zone_names = true;        // P1-12

  HouseTilePolicy house_policy =
      HouseTilePolicy::DisallowZeroTileHouses | HouseTilePolicy::DropMovables;
  StackOrderQuirks stack_quirks = StackOrderQuirks::LastDuplicateTileWins;
  bool warns_on_deprecated_items = true;        // P0-15 (TFS)
  bool warns_on_deequip_transforms = false;     // P1-28 (TFS >= 1097 & Canary)
  bool hides_zero_client_id_items = false;      // P1-28 (Canary strict)

  [[nodiscard]] bool supportsOtbmVersion(OtbmVersion v) const noexcept;
  [[nodiscard]] bool allowsItemAttr(ItemAttrMask bit) const noexcept;
  [[nodiscard]] bool validateHeaderItems(uint32_t major, uint32_t minor, OtbmVersion v,
                                         std::string *out_reason = nullptr) const;
  [[nodiscard]] RenderParityFlags toRenderParityFlags() const noexcept;
};

// Czyste funkcje domenowe (zero singletonów, zero rejestru 60 profili!)
[[nodiscard]] ServerFamily inferServerFamily(ItemDataSource source) noexcept;
[[nodiscard]] std::string_view serverFamilyDisplayName(ServerFamily family) noexcept; // "TFS" | "Canary" | "SRV"

[[nodiscard]] MapFormatProfile resolveDefaultMapFormatProfile(const ClientVersion &client) noexcept;
[[nodiscard]] MapFormatProfile resolveDefaultMapFormatProfile(const ClientTemplate &tpl) noexcept;

[[nodiscard]] EffectiveFormatRules resolveFormatRules(
    const MapFormatProfile &map_profile,
    const ClientVersion *client = nullptr,
    uint32_t map_items_major = 0,
    uint32_t map_items_minor = 0) noexcept;

} // namespace MapEditor::Domain
```

### 3.4. Jak 3 osie pokrywają wszystkie 6 aktywnych serwerów (bez profili per wersja)

| Rzeczywisty serwer | `ServerFamily` | Bramki z `ClientVersion` | Różnice w `MapFormatProfile` | Efektywne reguły (`resolveFormatRules`) |
| --- | :---: | --- | --- | --- |
| **TFS 8.0** | `Tfs` | `800` (`< 810`: OTB `>= 2.3`, bez `40`/`41`; `>= 800`: `Charges 22`) | domyślne (`Unified`, brak stref, `Tfs` płyny) | `OTBM V2/V3`, `Loop`, `{4..22, Opaque}`, `min_spawn=10s`, `TfsOtb` |
| **TFS 8.60** | `Tfs` | `860` (`>= 810`: OTB `>= 3.8`, bez `40`/`41`) | domyślne | `OTBM V2/V3`, `Loop`, `{4..22, Opaque}`, `min_spawn=10s`, `TfsOtb` |
| **TFS 10.98** | `Tfs` | `1098` (`>= 1097`: dozwolone `40`/`41`, `warns_deequip=true`) | domyślne | `OTBM V2/V3`, `Loop`, `{4..22, 40, 41, Opaque}`, `Podium=Attr40`, `min_spawn=10s` |
| **TFS-ZONES 10.98** | `Tfs` | `1098` | **`zone_system_id = "tfs"`** | jw. + flaga `0x0040` (`TfsZoneCodec`) |
| **Canary 15.25** | `Canary` | `1525` (`Protobuf`, `items 4.4`) | **`use_attribute_map = true`**, `compress_gzip = false`, `Split`, `"canary"` | `OTBM V2..V6`, `SinglePassStrict`, `{4,5,6,8,10,14,15,22,128}`, `Podium=AttrMap128 (South, LookTypeEx)`, `"desc"` w `128`, `min_spawn=1s`, `max_str=8192`, `Canary` płyny |
| **Crystal 15.30** | `Canary` | `1530` (`Protobuf`, `items 4.4`) | **`use_attribute_map = false`**, **`compress_gzip = true`** *(auto z pliku)*, `Split`, `"canary"` | `OTBM V2..V5`, `SinglePassStrict`, ścisłe 9 atrybutów `{4..8,10,14,15,22}` (bez `128`!), `Podium=None`, `min_spawn=1s`, `max_str=8192`, `Canary` płyny |

*(Uwaga na nagłówek `items = 4.4`: zarówno Canary `>= 3`, jak i Crystal akceptują `4.4` bez zastrzeżeń, więc jedno wspólne `4.4` dla rodziny `Canary` eliminuje konflikty nagłówka między forkami!)*

---

## 4. Architektura I/O, Resolvera i Kolejności Stosu

### 4.1. Sterowany regułami pipeline OTBM i `IO/Otbm/OtbmItemAttrCodec.{h,cpp}`

- **Opcje I/O bez zależności od `Services/`**:
  - `IO::OtbmWriteOptions`: `{ Domain::EffectiveFormatRules rules; std::filesystem::path logical_output_path; OtbmSidecarOverrides sidecars; bool use_otb_magic = false; bool compress_gzip = false; const ZoneCodecRegistry *zone_codecs = nullptr; std::function<bool()> is_cancelled; }`.
  - `IO::OtbmReadOptions`: `{ const Domain::ItemDefinitionStore *client_data = nullptr; Domain::EffectiveFormatRules rules; const ZoneCodecRegistry *zone_codecs = nullptr; OtbmProgressCallback progress; }`.
- **Wydzielony `IO/Otbm/OtbmItemAttrCodec.{h,cpp}`** (~350 linii; odchudza `OtbmWriterItems.cpp` i `OtbmFastItemParser.cpp` do `< 380` linii):
  - **Zapis `P0-03`/`P0-04`/`P0-05`**: sterowany wyłącznie przez `rules.allowsItemAttr(...)` i `rules.podium_encoding`:
    - `Canary` + `use_attribute_map == true`: natywnie `{4,5,6,8,10,14,15,22}` + `OTBM_ATTR_ATTRIBUTE_MAP (128)` na **wszystkich** wersjach `V3..V6` (nigdy nie ograniczane do `V4`), projektując `description -> "desc"`, `PodiumData -> {"PodiumVisible","LookType","LookTypeEx","LookHead..Addons","LookMount..Feet","LookDirection"}`, `tier`, `serverId > 65535`, przepełnione `aid`/`uid` i custom attrs — bez dublowania natywnych `aid`/`uid`/`text`/`charges`.
    - `Canary` + `use_attribute_map == false` (tryb ścisły / Crystal): wyłącznie 9 atrybutów `{4,5,6,7,8,10,14,15,22}` (zero `128`, `16`, `40`, `41`, opaque).
    - `TFS`: natywne `{4..22, Opaque}`, plus `40`/`41` wyłącznie gdy bramka `client >= 1097` je włączyła (nigdy `128`). Każdy pominięty atrybut zwiększa licznik w `IO::OtbmWriteDiagnostics`.
  - **Naprawa `P1-08` (drugi zapis przepełnień)**: w `resolvePreservedInt32()` warunek `if (overflows_native && typed_val == 0 && *v >= INT32_MIN && *v <= INT32_MAX) return static_cast<int32_t>(*v);`.
  - **Niestandardowe natywne atrybuty (`P2-14`)**: pętla po `rules.custom_native_attrs` (`Domain::CustomItemAttrRule`) czytająca/zapisująca dokładną szerokość (`U8`/`U16`/`U32`/`StringU16`) do/z `Item::generic_attributes` (lub `opaque_attributes` dla pustego `generic_key`).
- **Kanoniczny układ kafelka (`P0-06`) i symetryczny `IZoneCodec`**:
  1. `OTBM_ATTR_TILE_FLAGS (3)` + trailing bytes zarejestrowanych kodeków stref (rosnąco po bitach).
  2. Inline `OTBM_ATTR_ITEM (9)` (wyłącznie prosty grunt `<= 0xFFFF`).
  3. `opaque->opaqueAttributes` **ZAWSZE PO** `OTBM_ATTR_ITEM (9)` (naprawia samokorupcję na round-tripie wszystkich rodzin).
  4. Dzieci `OTBM_ITEM (6)`, przefiltrowane `opaqueChildNodes`, węzły stref (`TileZone 19`).
  - W trybie `SinglePassStrict` (`Canary`): maksymalnie jeden `OTBM_ATTR_ITEM (9)` (dodatkowe nierozwiązane `rawInlineBytes` zapisywane jako child `OTBM_ITEM` — naprawia też `P2-06`), pomijanie `opaqueAttributes`, `unknownMapFlags` i uszkodzonych `OTBM_TILE_ZONE` ze zliczonym ostrzeżeniem.
  - Rozszerzenie `IO::IZoneCodec` (`IO/Zones/IZoneCodec.h`) o `handledTileFlagMask()` i `readOtbmTileFlagTrailingBytes(...)` — usuwa twarde `0x0040` z `OtbmFastTileParser.cpp:337-360`.
  - Rozdzielenie `Tile::hasOtbmContent()` od `Tile::hasMapContent()` (`Domain/TileOps.cpp`), by spawn-only kafelki nie tworzyły pustych `OTBM_TILE` (`P2-08`).
- **Pozostałe poprawki OTBM**:
  - `P0-01`: zawsze emitować `OTBM_WAYPOINTS (15)` dla `V3+`.
  - `P0-02`: gdy `OTBM_MAP_DATA` ma 0 atrybutów, zapisać pusty `OTBM_ATTR_DESCRIPTION` (`01 00 00`).
  - `P0-04`: zachowywać `raw_version = 5` (`OtbmVersion::V6`) w `OtbmReaderHeader`, `OtbmFastReader`, `OtbmIdConverter`.
  - `P0-17`: domyślnie `4.4` w rodzinie `Canary` + walidacja/ostrzeżenie dla `items_major < 3`.
  - `P1-05`: domyślny `subtype = Domain::LIQUID_NONE (0)` dla `isFluidContainer() || isSplash()` bez `OTBM_ATTR_COUNT`.
  - `P1-06`/`P1-07`: `supports_charges_u16` z `EffectiveFormatRules` (w tym `items_major >= 4` i `TFS >= 800`); `OtbmFastReader::read()` ustawia `map.setVersion(...)` bezpośrednio.
  - `P2-10`/`P2-11`/`P2-13`/`P2-15`/`P2-16`: limit stringów `rules.max_string_bytes` (`8192` w `Canary`) + ostrzeżenie na bajty `0xFD..0xFF`; `OtbmFastMetaParser.cpp:48-68` — duplikaty `town_id` last-wins oraz akceptacja pustej nazwy/`(0,0,0)`; ostrzeżenie na `houseId == 0`; akceptacja `root_type == 0 || root_type == 1` (`OTBM_ROOTV1`); sprawdzenie `reader->isOk()` w `OtbmIdConverter::convert()` + raport `ambiguous_client_to_server_count` (`P1-26`); wyrównanie `OtbmReaderHeader` vs `OtbmFastReader`; polityka duplikatów kafelków `LastDuplicateTileWins` z uwzględnieniem stref (`P2-09`).

### 4.2. Sidecary: `ISpawnCodec`, `HouseXmlWriter`, `MapFormatDetector`, `MapSavingService`

- **Lean `IO/Spawns/ISpawnCodec.h` + `SpawnCodecRegistry`**:
  - `UnifiedTfsSpawnCodec` (`"tfs-unified"`): pełny round-trip bloków TFS `<monsters x=.. y=.. spawntime=..><monster name=.. chance=../></monsters>` (`P0-10`), emisja `z` na stworzeniach (`P2-11`), oraz bezstratne zachowanie nieznanych elementów (m.in. `<tvpspawn>`) jako `OpaqueXmlNode` z ostrzeżeniem.
  - `SplitCanarySpawnCodec` (`"canary-split"`): deduplikacja nazw potworów na kafelku z ostrzeżeniem (`P1-15`).
  - Wspólne reguły: `rules.min_spawn_time_sec` (`10s` `TFS` / `1s` `Canary` — `P0-11`), domyślny `direction = 0` (North) przy braku atrybutu (`P1-13`), wymuszanie piętra `spawnPos.z` + zachowanie `radius == -1` i `radius > 30` (skan po chunkach z `Chunk::hasCreatures()` — `P1-14`), `std::optional<uint32_t> weight` (`0` zapisywane jawnie, brak = `1` — `P1-15`), pomijanie pustych `<spawn>`/`<monster>`/`<npc>` (`P2-08`).
- **`IO/HouseXmlWriter` (`P0-09`)**: `HouseWriteOptions { bool omit_zero_tile_houses = true; }` pomija domki 0-kafelkowe z licznikiem w `OtbmWriteDiagnostics`.
- **Strefy i Waypointy (`P1-12`, `P1-16`)**: odrzucanie `"default"` w `CanaryZoneStore`, `ZonesXmlReader` i `CanaryZonePanelModals`; case-sensitive nazwy stref i waypointów; kanoniczne `*-zones.xml` i `zoneid=`; jasne ostrzeżenie przy próbie zapisu `OTBM_TILE_ZONE` w rodzinie `TFS`.
- **3-poziomowa detekcja w `IO/MapFormatDetector` (koniec `P0-08` i zero zgadywania Canary vs Crystal!)**:
  1. *Tier 1 (bajty OTBM)*:
     - `GZIP` → `ServerFamily::Canary`, `compress_gzip = true`, `use_attribute_map = has_attr_128` (dla Crystal `world.otbm` wykrywa dokładnie `GZIP + bez attr 128`!).
     - `OTBM V6 (raw=5)` lub obecność `AttributeMap (128)` → `ServerFamily::Canary`, `use_attribute_map = true`.
     - `TileZone (19)` / bezpieczny `ExtSpawnNpcFile (23)` / bezpieczny `ExtZoneFile (24)` / `V5` / `items 4.4` / `items 0.0` → `ServerFamily::Canary` (`use_attribute_map = !compress_gzip` domyślnie, korygowane jeśli skan wykrył `128`).
     - Bit `0x0040` → `ServerFamily::Tfs`, `zone_system_id = "tfs"`.
     - Bezpieczny `ExtSpawnFile (11)` z rootem `<spawns>` bez attr `23` → blokuje `ServerFamily::Tfs` + `Unified` i zakazuje sondowania `-npc.xml`/`-zones.xml`!
     - `has_ext_spawn_npc_file` / `has_ext_zone_file` ustawiane wyłącznie po przejściu `isSafeSidecarPath()`.
  2. *Tier 2 (`ClientVersion` + `items.xml` `id < 100`)*: jeśli klient używa `ItemDataSource::OTB` i Tier 1 nie znalazł żadnych dowodów `Canary` -> **zakaz** sondowania dysku pod `-npc.xml`/`-monster.xml`/`-zones.xml`. Sonda `id < 100` z `items.xml` ustawia `FluidMapping` (`Tfs` / `Canary` / `Srv`).
  3. *Tier 3 (dysk)*: wyłącznie kanoniczne `*-zones.xml` i tylko dla rodziny `Canary`.
- **`MapSavingService` (`P1-10`, `P2-11`)**: `planSidecars(logical_otbm_path, map, rules, ...)` wylicza nazwy sidecarów z `logical_otbm_path.stem()` (nigdy z pliku tymczasowego `.tmp.<pid>`!) i przekazuje je w `OtbmWriteOptions` dla obu przeciążeń (`ChunkedMap&` i `const ChunkedMap&`). W `OtbmWriterEntry` usunąć gałąź `else if (!map.getZoneFile().empty())` i bramkować atrybuty `23`/`24` przez `rules.allow_ext_spawn_npc_23` / `rules.allow_ext_zone_file_24`.

### 4.3. `ItemDefinitionResolver` i `ItemXmlReader`

- **Ścisły podział `ItemDefPrecedence` w `Services/ItemDefinitionResolver` (`P0-12`, `P0-16`, `P1-18`, `P1-19`, `P1-25`, `P1-26`, `P1-30`, `P2-04`, `P2-05`)**:
  1. `applyDatVisualsOnly(ItemType&, const DatItemFragment&)` (wszystkie tryby): sprite'y, wymiary, frame groups, animacje, `draw_offset`, piksele `elevation`, klientowe światło `light_level`/`light_color` (zachowując `otb_light_level`/`otb_light_color` — `P1-30`), fallback `minimap_color`, wyłącznie wizualne flagi (`DontHide`, `Translucent`, `LyingObject`, `NoMoveAnimation`, `TopEffect`, `LensHelp`). **Nigdy** nie OR-uje w trybie `TfsOtb` flag gameplay/wire (`Stackable`, `AlwaysOnBottom`, `OnTop`, `always_on_top_order`, `ClientCharges`, `Unpassable`, `Pickupable`, `HookEast/South`, `HasElevation`).
  2. `applyDatClassificationAndGameplay(...)` (tylko `CanaryProtobuf`/`DatOnly`):
     - Tie-breaki zgodne z Canary/Crystal (`P2-05`): `container > bank > liquidcontainer > liquidpool` oraz `clip (1) > top (3) > bottom (2)`.
     - `P0-16`: `item.wareId = dat.trade_as`.
     - `P1-25`: propagacja `wrapkit`, `dual_wielding`, `proficiency_id` przez `ProtobufToDatConverter -> DatItemFragment -> ItemType`; `clothes.slot` `11 -> StoreInbox`, `12 -> Purse`.
     - `P2-05`: w `ProtobufToDatConverter.cpp:118-127` rozróżnić `Counted(loopCount=0)` od `Infinite` i usunąć przycinanie `defaultStartPhase` do `127`.
     - `P1-18`: rozdzielić flagę logiczną `ItemFlag::HasElevation` (`hasElevation()`) od `elevationPixels()`.
- **Poprawki `ItemType` / OTB / DAT**: `ItemGroup::Changes -> Charges` + `hasCharges()` (`P1-19`); `ItemType::isDeprecated()` (`P0-15`); `ItemType::isContainer()` jako `group == ItemGroup::Container || item_type == ItemTypeEnum::Container` (`P2-04`); `OtbFlags::Ammo` (`P2-17`); `FlagWireEntry{0x16, DONT_HIDE}` w `FLAG_TABLE_GEN3` (`P1-17`); ścisły abort przy nieznanych flagach DAT (`P2-17`); re-aplikacja `applyDatVisualsOnly` po XML `clientid` także w trybie Protobuf (`P1-26`).
- **Parzystość `IO/ItemXmlReader.cpp`**: `movable`/`moveable` (`P0-13`), `speed` jako signed `speed_bonus` (`P1-20`), `allowpickupable` (`P1-21`), `writeable -> CanWriteText|CanReadText` bez zerowania dla `maxTextLen == 0` (`P1-22`), `field -> MagicField` (`P1-23`), brakujące `type`/`weapontype`/`slottype`/`wrap*`/`fluidsource` + `type="container" -> ItemGroup::Container` (`P1-24`), `transformdeequipto` (`P1-28`), serwerowy `parseBoolStr()` + `fromid > toid` no-op (`P2-17`), oraz zbieranie `<item id="1..99" name="..."/>` do `ItemXmlResult::fluid_entries` -> `ClientDataService::getDetectedFluidMapping()` (`P0-07`).

### 4.4. Inwarianty kolejności stosu i kafelków

1. **Jedna funkcja koszyka w `Domain/ItemType.h`**: `Domain::itemStackBucket(const ItemType*) -> int` (`1=Order1/Clip, 2=Order2/Wall, 3=Common/Order0, 4=OnTop/Order3`), zastępująca prywatne `itemStackTierRank` w `ReplaceTileHelpers.h`.
2. **`Tile::addBorderItem()` (`P1-02`)**: wstawiać bordery `isOnTop()` na początek koszyka `OnTop` (przed pierwszy `isOnTop()`), aby odwrócona pętla `GroundBorderUpdater` dawała `[low, high]`.
3. **`Tile::insertAfterMaintainingTier(anchor_idx, item)` (`P2-03`)**: chroni ciągły prefiks `isOnBottom()` w `WallDecorationBrush` i `WallBrushRebuild`.
4. **Browse Tile (`P1-03`)**: `TileActionService` blokuje swap/move między różnymi `itemStackBucket` (`blocked_by_stack_tier = true`).
5. **Flagi kafelka i blokowanie (`P1-11`, `P1-29`, `P2-07`)**: wzajemne wykluczanie `{ProtectionZone, NoPvp, PvpZone}` w `Tile::addFlag()`/`orMapFlags()`; `Tile::isBlocking()` zwraca `true` dla `!has_ground_`; `Refresh` w `HouseBrush` i `MapCleanupService::kSpecialMask`.
6. **OTBM Ground & Multi-Ground (`P1-04`, `P2-06`)**: osadzanie pierwszego gruntu mimo `has_items`; drugi grunt wg `LastGroundWinsAlways` (`ReplaceGround` w `Canary` vs `DropDuplicateGround` w `TFS` w `HOUSETILE`/po itemach) — drugi grunt nigdy nie trafia do `tile.items_`.

---

## 5. UX, Przepływy Użytkownika i Parzystość Wizualna

Wszystkie widoki stosują **Verdana** przez `Typography::ScopedFont` (`Small`/`Body`/`Title`), ASCII-safe separatory (`-`, `|`, `...`) oraz `cta-first-ui` (Pattern A dla modali, Pattern B dla Startup).

### 5.1. Wspólny widget `UI/Widgets/MapFormatOptionsWidget.{h,cpp}` i New Map

- **`MapFormatOptionsWidget`** (współdzielony przez `NewMapPanel` i `MapPropertiesPanel`, utrzymuje oba `< 450` linii): renderuje wyłącznie konkretne przełączniki z `MapFormatProfile` (bez żadnych list 60 serwerów!):
  - `OTBM Version` (`V1..V6`, filtrowane przez `rules.supported_otbm_versions_mask`; `V1` z ostrzeżeniem `P1-06`).
  - `Items Version` (`major.minor`, walidowane wg `rules.validateHeaderItems`, ostrzeżenie na `< 3` dla `Canary` `P0-17`).
  - `Compression (GZIP)` checkbox (`P1-09`, w rodzinie `Canary` z tooltipem `Requires server GZIP support, e.g. Crystal toggleCompressedMap = true`; w `TFS` ostrzeżenie o braku wsparcia).
  - `AttributeMap (128)` checkbox *(widoczny/aktywny w rodzinie `Canary` — przełącza między pełnym trybem Canary z podium/desc/tier/custom w attr 128 a trybem ścisłym 9-atrybutowym kompatybilnym z Crystal!)*.
  - `Zone System` (`None` / `TFS Zones` / `Canary Zones` — z `ZonePanelRegistry`).
  - `Spawn Format` (`Unified (-spawn.xml)` / `Split (-monster.xml / -npc.xml)`).
  - `Fluid Mapping` (`TFS` / `Canary` / `SRV` — auto z rodziny + `items.xml`, ręcznie nadpisywalne).
  - Bursztynowy znacznik `ICON_FA_TRIANGLE_EXCLAMATION` przy niestandardowym nadpisaniu + kwadratowy przycisk resetu `ICON_FA_ROTATE_LEFT`.
- **Zero-Friction `NewMapPanel` / `NewMapDialog`**:
  - *Tier 1 (zawsze widoczny)*: `Map Name`, `Client Version` (wybór klienta automatycznie wywołuje `Domain::resolveDefaultMapFormatProfile()`), `Server Family` (tylko 3 pozycje: **`TFS`**, **`Canary`**, **`SRV`** — auto-dobrane z klienta, z oznaczeniem `(Recommended)`), **1-liniowy pasek podsumowania** (`TFS (10.98) | OTBM v3 | Items 3.57 | Unified Spawns | No Zones | Uncompressed` lub `Canary (15.30) | OTBM v5 | Items 4.4 | Split Spawns | Canary Zones | AttrMap 128 | Uncompressed`), `Map Size` i `Description`.
  - *Tier 2 (zwinięty `ImGui::CollapsingHeader("Advanced Format Options")`)*: `MapFormatOptionsWidget`.
  - Stopka `NewMapDialog`: **Pattern A** `[Create Map] [Cancel]`.
  - `StartupDialog`: **Pattern B** (`[Exit]` | `[Status]` | `[Auto-Match] [ ] Force Load [Load Map]`); `SelectedMapPanel` pokazuje zwięzłą linię `Format: Canary | OTBM v5 | GZIP | Split Spawns`.

### 5.2. Map Properties i Zmiana Formatowania / Rodziny

- **`MapPropertiesDialog` / `MapPropertiesPanel` / `MapPropertiesController`**:
  - Lewa kolumna: metadane, kombo `Server Family` (`TFS` / `Canary` / `SRV`), główne przełączniki kontekstowe (**`GZIP Compression`** `P1-09` oraz dla `Canary` **`AttributeMap (128)`**), zwijane `Format Options` (`MapFormatOptionsWidget`), oraz sekcja sidecarów wygaszająca nieaktywne pola dla bieżącej konfiguracji (`P0-08`).
  - Prawa kolumna: `Description` oraz live **Pre-flight Compatibility Summary** z `MapParityValidator::analyzeFormatChange(...)`:
    1. *Auto-Adapted (Info)*: zmiana wersji OTBM, GZIP, upgrade `items 0.0 -> 4.4`, opcjonalny checkbox `[ ] Remap fluid subtypes on N items` (`P0-07`).
    2. *Omitted / Lossy on Save (Warning)*: np. wyłączenie `AttributeMap (128)` pokazuje dokładną liczbę itemów z `desc`/podium/custom attrs pominiętych na zapisie; wyłączenie `TFS Zones` pokazuje liczbę kafelków stref `0x0040`.
    3. *Requires Save Converted Copy (Error)*: zmiana przestrzeni ID (`TFS [OTB] <-> Canary [Protobuf]`, wraz z `ambiguous_client_to_server_count` `P1-26`) lub konflikt multi-tab `spawn_mode`/`zone_system_id` -> zmienia główny CTA na **`[Save Converted Copy...] [Cancel]`**.
  - Pełne **Undo/Redo** przez `MapPropertiesSnapshot` (bez niszczenia `generic_attributes`/`opaque_attributes` w pamięci).
  - Stopka `MapPropertiesDialog`: **Pattern A** **`[Apply] [Save] [Cancel]`**.

### 5.3. Open Map, Status Pill i `MapParityValidator`

- **Bez spamu modalami**: jednoznaczna detekcja z pliku (`TFS` vs `Canary` + `GZIP` + `AttributeMap 128` + `Zones` + `Spawns` + `FluidMapping`) bez pytania użytkownika „Canary czy Crystal?”.
- **Tab Status Pill (`Presentation/MainWindow.cpp`)**: `[ICON_FA_SERVER Canary | OTBM v5]` (klik otwiera `MapPropertiesDialog`), opcjonalny `[ICON_FA_FILE_ZIPPER GZIP]` / `[AttrMap]`, oraz `[ICON_FA_TRIANGLE_EXCLAMATION N]` (klik otwiera `MapParityValidatorDialog`).
- **Jednolity `Services/Map/MapParityValidator.{h,cpp}`** (inkrementalny cache `ChunkParitySummary` per `(chunk_key, content_version, format_rules_hash, catalog_epoch)` -> `< 1 ms` przy `Ctrl+S`):
  - Reguły + undoable 1-click naprawy przez `HistoryManager`: `P0-09` (0-tile houses), `P0-11` (`spawntime < min`), `P0-14` (`HOUSETILE` ruchome / Canary łóżka i śmietniki), `P0-15` (`Deprecated`), `P0-18` (`> 10` obiektów na kaflu), `P1-28` (`transformDeEquipTo` / `clientId == 0`), `P1-29` (`flag-only` w `Canary`), plus kontrole nagłówka/wire (`P0-03`, `P0-17`, `P1-04`, `P1-06`, `P1-09`, `P1-12`, `P2-08`, `P2-10`).
- **Pre-Save Gate**: 0 błędów = natychmiastowy zapis; ostrzeżenia = zapis + toast; błędy krytyczne = modal **Pattern A** `[Review Issues] [Save Anyway] [Cancel]`.
- **`MapParityValidatorDialog` + `MapParityValidatorController` + `ParityWarningOverlay`** (wartości w `DialogContainer`, stopka **Pattern A** `[Fix All Safe (N)] [Rescan] [Close]`).

### 5.4. Parzystość wizualna (`Rendering/` + `Utils/`)

1. **`P0-07` (`FluidMapping`)**: `Utils::MapPatternContext` i `calculateUiPattern` przyjmują `Domain::FluidMapping`. `MapRenderer::render` przekazuje `RenderParityFlags` raz na klatkę do `TileRenderer`, `ItemRenderer`, `IngamePreviewTilePass`, haszując je w `ChunkRenderingStrategy::computeViewKey(...)`. `PropertyFormWidgets::inputFluidType()` używa aktywnego `FluidMapping`.
2. **`P0-05` (`PodiumRenderer`)**: obsługa `LookTypeEx` (w tym opcjonalny remap Tantugly `35105 -> 39003`), `show_platform`, domyślny kierunek South (`2`) w `Canary`; `PropertyCapabilityResolver` odblokowuje podium gdy `rules.podium_encoding != None`.
3. **`P0-15` (`Deprecated`)**: współdzielony `isItemRenderInvalid(item, type, flags.disallow_deprecated_items)` w `TileIndicatorEmitter.h` na obu ścieżkach (`renderCached` i `renderDynamic`), a `IngamePreviewTilePass` je pomija.
4. **`P0-18`, `P1-01`, `P1-03`, `P1-06`, `P1-27`..`P1-30`, `P2-01`, `P2-02`**:
   - `IngamePreviewTilePass`: limit 10 rzeczy (`ground -> topItems -> creatures -> górne downItems`, z rezerwacją 10. slotu w `Canary` oraz opcjonalnym przełącznikiem podglądu `LifoEqualTopOrderHint`), `skip_zero_client_id`, `ClampEmptySplashToWater`, zawsze `allow_wall_fallback = false` (`P1-27`).
   - Główny canvas (`ItemRenderer::queueAll`, `TileRendererDiagonal.cpp`, `IngamePreviewTilePass.cpp`): **dwuprzebiegowa pętla bez alokacji** (`order == 1`, potem `!= 1` — `P1-03`); `ViewSettings::use_wall_hook_fallback` haszowane w `computeViewKey`; `tileHasNonTechBlocking` obejmuje `!tile.hasGround() && tile.hasItems()` (`P1-29`).
   - `Rendering/Animation/ItemAnimation.cpp:54-60`: obsługa `start_frame == 255 / 254` deterministycznym hashem pozycji kafelka (`P1-30`).
   - `P2-01` & `P2-02`: zoom-gated `effective_animate_items`/`creatures` w `computeViewKey`; pętle `OnTop` przez `item_renderer_.queueResolvedItem(...)`; `ground_alpha` dla niegruntowych `isBlockingMultiTileCommon`; max `(pixel_w, pixel_h)` po wszystkich niezerowych `sprite_ids` w `TileOcclusionRules.h` i `TilePartCollector.cpp`.

---

## 6. Dowód rozszerzalności (Reguła 3 miesięcy)

| Przyszłe wymaganie | Liczba plików | Konkretne zmiany (ZERO zmian w pętlach bazowych) |
| --- | :---: | --- |
| **Nowa wersja klienta** (np. TFS 8.54, 10.77, Canary/Crystal 15.40) | **0 plików C++** *(1 wpis TOML)* | Tylko nowy blok w `clients_templates.toml`. Rodzina i bramki wersyjne działają automatycznie. |
| **Nowy fork z inną kombinacją cech** (np. Canary z GZIP + `AttributeMap 128`) | **0 plików** | Już obsługiwane przez kompozycję checkboxów w `MapFormatProfile` (`compress_gzip` + `use_attribute_map`). |
| **Dodanie niestandardowego forka jak `TVP 7.72`** (`<tvpspawn>`, `FluidMapping::Srv`, atrybuty `23..28`, `Refresh`) | **3 pliki** *(1 nowy + 2 edycje)* | 1. NOWY `IO/Spawns/TvpSpawnCodec.{h,cpp}` + 1 linia rejestracji w `SpawnCodecRegistry.cpp` (+ `CMakeLists.txt`).<br>2. 6 wierszy `CustomItemAttrRule` (`23..28` `U16`) w `Domain/FormatRules.cpp` (bramkowane wersją `< 780` lub flagą rozszerzenia).<br>*(Uwaga: `FluidMapping::Srv`, `FLAG_TABLE_GEN3 0x16 DONT_HIDE` i `Refresh` w `HouseBrush`/`MapCleanupService` są już gotowe!)* **0 edycji** w parserach/writerach OTBM, panelach UI, `MapParityValidator` i `Rendering/`. |
| **Dodanie `OTBM v7` (`raw = 6`)** | **2 pliki** | 1. `Domain/OtbmVersion.h` (`V7 = 6`, `kOtbmVersionMax = 6`).<br>2. `Domain/FormatRules.cpp` (dodanie bitu `otbmVersionBit(V7)` w rodzinie). **0 zmian w `IO/`**, jeśli framing binarny bez zmian. |
| **Dodanie Custom Tile Flag** | **2 pliki** *(sam bit)* / **3 pliki** *(z payloadem)* | - **Sam bit**: dodać bit w `Domain::TileFlag` (`uint32_t`) + włączyć bit w `supported_tile_flags_mask` (opcjonalnie kolor/pędzel). **0 zmian** w OTBM i `TileSnapshot.cpp`.<br>- **Bit + trailing payload**: nowy `IO/Zones/<Name>Codec.{h,cpp}` implementujący `IZoneCodec` (`handledTileFlagMask` + `read/writeOtbmTileFlagTrailingBytes`) + 1 linia w `ZoneCodecRegistry.cpp`. **0 zmian** w `OtbmFastTileParser` i `OtbmWriter`. |
| **Dodanie Custom Item Attribute** | **0 plików** *(AttrMap 128)* / **1 plik** *(natywny bajt)* | - **Przez `AttributeMap (128)`**: działa z **0 zmian w C++** przez `Item::generic_attributes`.<br>- **Natywny bajt binarny**: 1 wiersz `CustomItemAttrRule{wire_id, format, key}` w `Domain/FormatRules.cpp`. **0 zmian** w `OtbmFastItemParser`, `OtbmWriterItems`, `Item.h` i `TileSnapshot.cpp`. |

---

## 7. Kompletność pokrycia audytu (`docs/server-parity-audit-report.md` — 65/65, 0 luk)

| ID | Skrót rozbieżności | Moduł docelowy | Fala |
| --- | --- | --- | :---: |
| `P0-01` | Pusty `OTBM_WAYPOINTS` dla `V3+` (uniwersalnie) | `OtbmWriterEntry`, `FormatRules` | W1, W2A |
| `P0-02` | Niepusty `OTBM_MAP_DATA` (fallback `01 00 00`, uniwersalnie) | `OtbmWriterEntry`, `FormatRules` | W1, W2A |
| `P0-03` | Białe listy atrybutów (`TFS` bramkowane wersją; `Canary` z/bez `128`) | `FormatRules`, `OtbmItemAttrCodec` | W1, W2A |
| `P0-04` | `AttributeMap 128` na `Canary` V3..V6 + `OtbmVersion::V6 = 5` | `OtbmVersion`, `OtbmItemAttrCodec`, `OtbmFastReader`/`Header`/`IdConverter` | W1, W2A |
| `P0-05` | Podium `AttributeMap 128`, `LookTypeEx`, South, `PodiumVisible` | `Item.h`, `TileSnapshot`, `OtbmItemAttrCodec`, `PodiumRenderer`, `PropertyCapabilityResolver` | W1, W2A, W2D, W3A |
| `P0-06` | Kolejność `opaqueAttributes` po `OTBM_ATTR_ITEM` + `SinglePassStrict` (`Canary`) | `OtbmWriter`, `OtbmFastTileParser` | W2A |
| `P0-07` | 3 dialekty płynów (`Tfs`, `Canary`, `Srv`) + detekcja `items.xml` `id < 100` | `FluidColorMap`, `ItemXmlReader`, `ClientDataService`, `PatternCalculator`, `PropertyFormWidgets` | W1, W2C, W3A, W4A |
| `P0-08` | Koniec fałszywych promocji `-npc.xml`/`-zones.xml` i atrybutów `23`/`24` na `TFS` | `MapFormatDetector`, `CanaryZoneCodec`, `OtbmFastMetaParser`, `OtbmWriterEntry` | W2A, W2B |
| `P0-09` | Pomijanie domków 0-kafelkowych w `*-house.xml` + naprawa | `HouseXmlWriter`, `MapCleanupService`, `MapParityValidator` | W2B, W2D, W3B |
| `P0-10` | TFS `<monsters>` (pełny round-trip) + zachowanie `<tvpspawn>` jako opaque | `UnifiedTfsSpawnCodec` (`IO/Spawns/`) | W2B |
| `P0-11` | `min_spawn_time_sec` z rodziny (`10s` `TFS` / `1s` `Canary`) | `FormatRules`, `SpawnXmlWriter`, `SpawnValidatorService`, `MapParityValidator` | W1, W2B, W3B |
| `P0-12` | Izolacja flag OTB od OR-owania z `Tibia.dat` (`ItemDefPrecedence::TfsOtb`) | `ItemDefinitionResolver` (`applyDatVisualsOnly`) | W2C |
| `P0-13` | `items.xml` `movable`/`moveable` | `ItemXmlReader`, `SourceFragments`, `ItemDefinitionResolver` | W2C |
| `P0-14` | Ostrzeganie/czyszczenie przedmiotów usuwanych na `HOUSETILE` | `HouseTilePolicy`, `MapParityValidator`, `MapCleanupService`, `ParityWarningOverlay` | W1, W2D, W3B |
| `P0-15` | `ItemGroup::Deprecated`: wskaźnik błędu + walidator/cleanup (`TFS`) | `ItemType`, `TileIndicatorEmitter`, `GroundRenderer`/`ItemRenderer`/`IngamePreviewTilePass`, `MapParityValidator` | W1, W2D, W3A, W3B |
| `P0-16` | `market.trade_as_object_id -> ItemType::wareId` (`CanaryProtobuf`) | `ItemDefinitionResolver` | W2C |
| `P0-17` | Domyślny nagłówek `4.4` w `Canary` + ostrzeżenie przy `items_major < 3` | `FormatRules`, `NewMapPanel`, `MapOperationCreateAndSec`, `MapParityValidator` | W1, W3B, W4A, W4C |
| `P0-18` | Limit 10 obiektów (`MAX_STACKPOS = 10`) w Ingame Preview + walidator | `RenderParityFlags`, `IngamePreviewTilePass`, `MapParityValidator`, `ParityWarningOverlay` | W1, W3A, W3B |
| `P1-01` | Opcjonalny quirk podglądu `LifoEqualTopOrderHint` dla TFS 10.98 | `StackOrderQuirks`, `IngamePreviewTilePass` | W1, W3A |
| `P1-02` | `Tile::addBorderItem()` prepend dla `isOnTop()` | `Domain/Tile.cpp` | W1 |
| `P1-03` | Guard `itemStackBucket()` w Browse Tile + 2-pass order 1/2 (zero alloc) | `ItemType`, `TileActionService`, `ItemRenderer`, `TileRendererDiagonal`, `IngamePreviewTilePass` | W1, W2D, W3A |
| `P1-04` | Wielokrotny grunt `[G1, G2]` wg `LastGroundWinsAlways` | `OtbmTileItemPlacement`, `MapParityValidator` | W2A, W3B |
| `P1-05` | Domyślny `subtype = 0` dla pustych płynów/splashy bez `OTBM_ATTR_COUNT` | `OtbmFastItemParser`, `OtbmFastTileParser` | W2A |
| `P1-06` | Ostrzeżenie V1, `supports_charges_u16`, `ClampEmptySplashToWater` | `FormatRules`, `OtbmItemAttrCodec`, `clients_templates.toml`, `IngamePreviewTilePass`, `MapParityValidator` | W1, W2A, W3A, W3B |
| `P1-07` | Wypełnianie `ChunkedMap::MapVersion` w `OtbmFastReader` + `4.4` charges | `OtbmFastReader`, `OtbmItemAttrCodec` | W2A |
| `P1-08` | Zachowanie przepełnionych `AttributeMap` (`aid`/`uid`/`tier`/`charges`) na 2. zapisie | `OtbmItemAttrCodec` (`resolvePreservedInt32`) | W2A |
| `P1-09` | Przełącznik `GZIP Compression` w UI i serwisach + undo | `MapFormatProfile`, `MapPropertiesSnapshot`, `MapFormatOptionsWidget`, `MapPropertiesDialog`, `NewMapPanel` | W1, W2D, W4A, W4B |
| `P1-10` | `logical_output_path` + `planSidecars()` (likwidacja `.tmp.<pid>-zones.xml`) | `OtbmWriteOptions`, `CanaryZoneCodec`, `MapSavingService` | W2A, W2B |
| `P1-11` | Wzajemne wykluczanie `PZ`/`NoPvp`/`PvpZone` | `Domain/Tile.{h,cpp}`, `FlagBrush`, `HouseBrush`, `TileActionService` | W1, W2D |
| `P1-12` | Strefy Canary: blokada `"default"`, case-sensitive, `-zones.xml`, jasne ostrzeżenie | `CanaryZoneStore`, `ZonesXmlReader`, `CanaryZoneCodec`, `OtbmFastOpaqueParser`, `OtbmWriter`, `CanaryZonePanelModals` | W2A, W2B, W4A |
| `P1-13` | Domyślny `direction = 0` (North) przy braku w XML | `FormatRules`, `UnifiedTfsSpawnCodec`, `SplitCanarySpawnCodec` | W1, W2B |
| `P1-14` | Spawny na `centerPos.z` + obsługa `radius == -1` i `> 30` | `Chunk::hasCreatures`, `UnifiedTfsSpawnCodec`, `SplitCanarySpawnCodec` | W1, W2B |
| `P1-15` | `std::optional<uint32_t> weight` + blokada duplikatów potworów na kafelku | `Creature.h`, `TileSnapshot.cpp`, `SplitCanarySpawnCodec` | W1, W2B |
| `P1-16` | Case-sensitive deduplikacja waypointów | `ChunkedMapEntities`, `OtbmFastMetaParser`, `WaypointXmlReader` | W2A, W2B |
| `P1-17` | `FLAG_TABLE_GEN3`: `0x16 -> DONT_HIDE` *(1 linia)* | `IO/Flags/CanonicalFlags.h` | W2C |
| `P1-18` | Rozdzielenie flagi `HasElevation` od `elevationPixels()` | `ItemType.h`, `ItemDefinitionResolver` | W1, W2C |
| `P1-19` | `ItemGroup::Changes -> Charges` + `hasCharges()` | `ItemType.h`, `OtbReader` | W1, W2C |
| `P1-20` | `items.xml` `speed` -> signed `speed_bonus` | `ItemType.h`, `ItemXmlReader`, `ItemDefinitionResolver` | W1, W2C |
| `P1-21` | `items.xml` `allowpickupable` -> `ItemFlag::AllowPickupable` | `ItemType.h`, `ItemXmlReader`, `ItemDefinitionResolver` | W1, W2C |
| `P1-22` | `items.xml` `writeable` -> `CanWriteText\|CanReadText`; brak zerowania dla `maxTextLen == 0` | `ItemDefinitionResolver` | W2C |
| `P1-23` | `items.xml` `field` -> `MagicField` | `ItemXmlReader`, `ItemDefinitionResolver` | W2C |
| `P1-24` | Brakujące atrybuty/typy XML + `type="container" -> ItemGroup::Container` | `ItemXmlReader`, `SourceFragments`, `ItemDefinitionResolver` | W2C |
| `P1-25` | Protobuf `wrapkit`/`dual_wielding`/`proficiency`, `clothes.slot` 11/12 | `ItemType.h`, `ProtobufToDatConverter`, `ItemDefinitionResolver` | W1, W2C |
| `P1-26` | XML `clientid` re-apply DAT w Protobuf + licznik niejednoznaczności `OtbmIdConverter` | `ClientDataService`, `OtbmIdConverter`, `MapParityValidator` | W2A, W2C, W3B |
| `P1-27` | Wyłączenie `wall_hook_fallback` w Ingame Preview + toggle w `ViewSettings` | `TileHookUtils.h`, `IngamePreviewTilePass`, `ViewSettings`, `ChunkRenderingStrategy` | W3A, W3B |
| `P1-28` | `transformDeEquipTo` + niewidoczne `clientId == 0` (`Canary` strict) | `ItemType.h`, `ItemXmlReader`, `ItemDefinitionResolver`, `IngamePreviewTilePass`, `MapParityValidator` | W1, W2C, W3A, W3B |
| `P1-29` | `Tile::isBlocking()` & `tileHasNonTechBlocking` dla `!hasGround()` + ostrzeganie `flag-only` | `Tile.cpp`, `TileIndicatorEmitter.h`, `MapParityValidator`, `ParityWarningOverlay` | W1, W3A, W3B |
| `P1-30` | Światło z DAT w `light_level`/`light_color` + `start_frame == 255/254` | `ItemType.h`, `ItemDefinitionResolver`, `ItemAnimation.cpp` | W1, W2C, W3A |
| `P2-01` | Zoom-gated `computeViewKey`, `OnTop` przez `queueResolvedItem`, `ground_alpha` | `TerrainPass`, `ChunkRenderingStrategy`, `TileRenderer`, `TileRendererDiagonal` | W3A |
| `P2-02` | Skan max wymiarów po wszystkich niezerowych `sprite_ids` | `TileOcclusionRules.h`, `TilePartCollector.cpp` | W3A |
| `P2-03` | `Tile::insertAfterMaintainingTier()` (ochrona prefiksu `isOnBottom()`) | `Tile.{h,cpp}`, `WallDecorationBrush`, `WallBrushRebuild` | W1, W2D |
| `P2-04` | `ItemType::isContainer()` obejmujące `ItemGroup::Container` (depozyty/rewardchest) | `ItemType.h`, `ItemDatabaseResolverTest` | W1, W5 |
| `P2-05` | Tie-breaki `clip > top > bottom`, `container > bank`, animacja `Counted(0)`/`defaultStartPhase` | `ProtobufToDatConverter`, `ItemDefinitionResolver` | W2C |
| `P2-06` | Pierwszy grunt mimo `has_items` + brak hoisting'u `rawInlineBytes` | `OtbmTileItemPlacement`, `OtbmWriter` | W2A |
| `P2-07` | `OTBM_TILEFLAG_REFRESH` w `HouseBrush` i `MapCleanupService::kSpecialMask` | `HouseBrush`, `MapCleanupService` | W2D |
| `P2-08` | Wykluczenie spawn-only z `hasOtbmContent()` + pomijanie pustych `<spawn>`/`<monster>` | `TileOps.cpp`, `OtbmWriter`, `IO/Spawns/` | W1, W2A, W2B |
| `P2-09` | Uwzględnienie stref przy duplikatach kafelków | `OtbmFastTileParser`, `OtbmFastMetaParser` | W2A |
| `P2-10` | Limit stringów `8192 B` + `0xFD..0xFF`, Towns last-wins/empty, `EditTownDialog` `uint32_t` | `OtbmWriterEntry`, `OtbmItemAttrCodec`, `OtbmFastMetaParser`, `EditTownDialog` | W2A, W4A |
| `P2-11` | `Ext*File` w `const` save, `z` w unified XML, ostrzeżenie `houseId == 0` | `MapSavingService`, `UnifiedTfsSpawnCodec`, `OtbmFastTileParser` | W2A, W2B |
| `P2-12` | `clients_templates.toml` (`7.60..7.92 -> [3]`, `15.30`) + usunięcie `1.1` z `createNew` | `clients_templates.toml`, `ClientVersionPersistence`, `ChunkedMap.cpp` | W1 |
| `P2-13` | Akceptacja `OTBM_ROOTV1 (1)` | `OtbmReaderHeader`, `OtbmFastReader`, `OtbmIdConverter` | W2A |
| `P2-14` | Tabela `CustomItemAttrRule` (gotowość pod przyszłe natywne atrybuty) | `FormatRules.h`, `OtbmItemAttrCodec` | W1, W2A |
| `P2-15` | Sprawdzenie `reader->isOk()` w `OtbmIdConverter::convert()` | `OtbmIdConverter.cpp` | W2A |
| `P2-16` | Wyrównanie `OtbmReaderHeader` vs `OtbmFastReader` + `LastDuplicateTileWins` | `OtbmReaderHeader`, `OtbmFastTileParser`, `OtbmFastMetaParser` | W2A |
| `P2-17` | `OtbFlags::Ammo`, serwerowy `parseBoolStr()`, `fromid > toid` no-op, czyszczenie DAT + strict abort | `OtbReader`, `ItemXmlReader`, `DatReaderBase` | W2C |

---

## 8. 5-falowy plan wdrożenia (Zero Big-Bang Breakage)

Po **każdej** fali wymagana jest zielona bramka:
```powershell
python tools/check_arch.py
.\tools\build.ps1 -AllTests -Test
.\tools\build.ps1 -App
```
*(Wszystkie nowe `.cpp` dodawane jawnie do odpowiednich list `*_SOURCES` w `ImguiMapEditor/CMakeLists.txt`; żaden plik nie przekracza 750 linii.)*

### Fala 1 — Fundamenty `Domain/` (`FormatRules`, `OtbmVersion V6`, `FluidMapping`, `Tile`/`Item`/`TileSnapshot`) *(1-2 workerów)*

- **Własność plików**:
  - `Domain/OtbmVersion.h` (`V6=5`, helpery bitmask; stare `otbmSupports*` tymczasowo `[[deprecated]]` do usunięcia w Fali 2),
  - NOWE `Domain/FormatRules.{h,cpp}` (`ServerFamily`, `EffectiveFormatRules`, `RenderParityFlags`, `resolveFormatRules`, `resolveDefaultMapFormatProfile`),
  - `Domain/FluidColorMap.h` (`FluidMapping::Tfs/Canary/Srv` + `detectFluidMapping` + tymczasowy parametr domyślny `= Tfs`),
  - `Domain/MapFormatProfile.h` (`server_family`, `otbm_version`, `compress_gzip`, `use_attribute_map`, `spawn_codec_id`, `fluid_mapping`),
  - `Domain/ChunkedMap.{h,cpp}` (usunięcie duplikatu `is_compressed_` i twardego `1.1` w `createNew`), `Domain/Chunk.h` (`hasCreatures()`),
  - `Domain/Tile.{h,cpp}` (przestawienie pól + `uint32_t TileFlag` + `static_assert(sizeof(Tile) <= 120)`, `P1-02`, `P1-11`, `P1-29`, `P2-03`), `Domain/TileOps.cpp` (`hasOtbmContent()` `P2-08`),
  - `Domain/Item.{h,cpp}` (`PodiumData::look_type_ex`, `static_assert(sizeof(Item) <= 48)`), `Domain/ItemType.h` (nowe pola/flagi/metody + `itemStackBucket()`), `Domain/Creature.h` (`std::optional<uint32_t> weight`),
  - `Domain/History/{MapMetadataDeltas.h,HistoryEntry.cpp,HistoryManager.cpp,TileSnapshot.cpp}` (sync `uint32_t` flags, `look_type_ex`, `optional<uint32_t> weight`, `MapPropertiesSnapshot`),
  - `Services/ClientVersionPersistence.cpp` (limit `kOtbmVersionMax + 1`), `Services/OtbmSettings.{h,cpp}`, `ImguiMapEditor/clients_templates.toml` (`15.30`, `7.60..7.92 -> [3]`).
- **Testy bramki Fali 1**: `resolveFormatRules` dla kombinacji `TFS` (8.0/8.60/10.98/ZONES) + `Canary` (AttrMap on/off, GZIP on/off) + `SRV`, `sizeof(Tile)`/`sizeof(Item)`, 3 dialekty `FluidColorMap`, wykluczanie `TileFlag`, round-trip `TileSnapshot`.

### Fala 2 — Kodeki I/O, Sidecary, Resolver i Kolejność Stosu *(4 równoległych workerów, rozłączne pliki)*

| Worker | Rozłączna własność plików | Uwagi |
| --- | --- | --- |
| **W2-A: OTBM Wire & Zone Extensions** | NOWE `IO/Otbm/OtbmItemAttrCodec.{h,cpp}`, `IO/Otbm/{OtbmWriter.{h,cpp},OtbmWriterEntry.cpp,OtbmWriterItems.cpp,OtbmFastReader.cpp,OtbmFastTileParser.cpp,OtbmFastItemParser.cpp,OtbmFastMetaParser.cpp,OtbmFastOpaqueParser.cpp,OtbmReaderHeader.cpp,OtbmIdConverter.cpp,OtbmTileItemPlacement.h}`, `IO/Zones/{IZoneCodec.h,TfsZoneCodec.{h,cpp},CanaryZoneCodec.{h,cpp}}`. | Po scaleniu W2-A i W2-D usunąć `[[deprecated]]` funkcje z `Domain/OtbmVersion.h`. |
| **W2-B: Spawns, Houses, Detection & Saving** | NOWE `IO/Spawns/{ISpawnCodec.h,SpawnCodecRegistry.{h,cpp},UnifiedTfsSpawnCodec.{h,cpp},SplitCanarySpawnCodec.{h,cpp}}`, `IO/{SpawnXmlReader.{h,cpp},SpawnXmlWriter.{h,cpp},HouseXmlWriter.{h,cpp},ZonesXmlReader.cpp,WaypointXmlReader.cpp,MapFormatDetector.{h,cpp}}`, `Domain/Zones/CanaryZoneStore.cpp`, `Domain/ChunkedMapEntities.cpp`, `Services/Map/{MapSavingService.{h,cpp},SpawnValidatorService.{h,cpp}}`. | Każdy kodek spawnu `< 350` linii. |
| **W2-C: Item Resolver, DAT/OTB/Protobuf/XML** | `IO/Flags/CanonicalFlags.h`, `IO/OtbReader.{h,cpp}`, `IO/Readers/DatReaderBase.cpp`, `IO/ItemXmlReader.cpp`, `IO/Loader/SourceFragments.h`, `IO/Protobuf/ProtobufToDatConverter.cpp`, `Services/ItemDefinitionResolver.{h,cpp}` + NOWE `Services/ItemXmlOverrideApplier.{h,cpp}`, `Services/ClientDataService.{h,cpp}`. | `ItemXmlOverrideApplier` utrzymuje `ItemDefinitionResolver.cpp` `< 550` linii. |
| **W2-D: Stack Order, Brushes & Properties Services** | `Brushes/Types/{WallDecorationBrush.cpp,WallBrushRebuild.cpp,HouseBrush.cpp,FlagBrush.cpp}`, `Services/Replace/ReplaceTileHelpers.h`, `Services/Properties/{TileActionService.{h,cpp},PropertyCapabilityResolver.{h,cpp},PropertyTypes.h,MapPropertyService.{h,cpp}}`, `Services/Map/MapCleanupService.{h,cpp}`. | `TileActionService.cpp` utrzymać `< 650` linii. |

### Fala 3 — Parzystość wizualna (`Rendering/`) i jednolity `MapParityValidator` *(2 równoległych workerów)*

| Worker | Rozłączna własność plików | Uwagi |
| --- | --- | --- |
| **W3-A: Visual Parity (`Rendering/` + `Utils/`)** | `Utils/PatternCalculator.h`, `Rendering/Map/{MapRenderer.{h,cpp},TileRenderer.{h,cpp},TileRendererDiagonal.cpp}`, `Rendering/Tile/{ItemRenderer.{h,cpp},GroundRenderer.cpp,PodiumRenderer.{h,cpp},ChunkRenderingStrategy.{h,cpp},TileHookUtils.h,TileIndicatorEmitter.h,TileOcclusionRules.h}`, `Rendering/Passes/{IngamePreviewTilePass.{h,cpp},TerrainPass.cpp}`, `Rendering/Animation/ItemAnimation.cpp`, `Application/Selection/TilePartCollector.cpp`. | Zero alokacji w hot-path (2-pass order 1/2). Pilnować `IngamePreviewTilePass.cpp` `< 650` linii. |
| **W3-B: `MapParityValidator` & `ParityWarningOverlay`** | NOWE `Services/Map/MapParityValidator.{h,cpp}`, NOWE `Presentation/Overlays/ParityWarningOverlay.{h,cpp}`, `Presentation/Overlays/OverlayManager.{h,cpp}`, `Services/ViewSettings.{h,cpp}`. | Inkrementalny per-chunk cache + `analyzeFormatChange(...)` + undoable 1-click naprawy. |

### Fala 4 — UX, Dialogi, Wspólny Widget i Spięcie `Application/` *(3 równoległych workerów)*

| Worker | Rozłączna własność plików | Uwagi |
| --- | --- | --- |
| **W4-A: `MapFormatOptionsWidget`, New Map, Startup & Properties Widgets** | NOWE `UI/Widgets/MapFormatOptionsWidget.{h,cpp}`, `UI/Panels/NewMapPanel.{h,cpp}`, `UI/Dialogs/NewMapDialog.{h,cpp}`, `UI/Dialogs/Startup/SelectedMapPanel.{h,cpp}`, `UI/DTOs/SelectedMapInfo.h`, `UI/Widgets/Properties/{PropertyFormWidgets.cpp,ItemPropertySections.cpp}`, `UI/Dialogs/EditTownDialog.cpp`, `UI/Panels/Zones/CanaryZonePanelModals.cpp`. | `MapFormatOptionsWidget` trzyma `NewMapPanel.cpp` i `MapPropertiesPanel.cpp` `< 450` linii. |
| **W4-B: Map Properties, Parity Validator Dialog & Status Pill** | `UI/Panels/MapPropertiesPanel.{h,cpp}`, `UI/Dialogs/Properties/MapPropertiesDialog.{h,cpp}`, `Presentation/Dialogs/MapPropertiesController.{h,cpp}`, NOWE `UI/Dialogs/MapParityValidatorDialog.{h,cpp}`, NOWE `Presentation/Dialogs/MapParityValidatorController.{h,cpp}`, `Presentation/MainWindow.{h,cpp}`. | `cta-first-ui` (Pattern A), Verdana przez `Typography::ScopedFont`. |
| **W4-C: Application Wiring & Strict Fluid Cleanup** | `Application/{DialogContainer.h,UIFactory.{h,cpp},CallbackMediator.cpp,MapLoadingService.cpp,MapLoadingNewMap.cpp,MapOperationCreateAndSec.cpp,MapOperationHandler.cpp}`, `Application/Frame/RenderOrchestrator.cpp`, `Controllers/StartupController.cpp`, usunięcie domyślnego parametru `FluidMapping` w `Domain/FluidColorMap.h`. | Multi-tab workspace intent wg ADR-05. |

### Fala 5 — Pełna suita regresyjna i ostateczna weryfikacja

- **Rozszerzane i nowe cele CTest (`ImguiMapEditor/Tests/`)**:
  1. `OtbmRoundTripTests`: `P0-01` (pusty `OTBM_WAYPOINTS` V3+), `P0-02` (niepusty `MapData`), `P0-03`/`P0-04`/`P0-05` (`Canary` z `use_attribute_map=true` na V3/V5/V6 vs `false` 9-attr Crystal; `TFS` `< 1097` bez `40`/`41` vs `>= 1097`; round-trip `PodiumData` + `LookTypeEx`), `P0-06` (`opaqueAttributes` po `OTBM_ATTR_ITEM` + `SinglePassStrict`), `P1-04`/`P2-06` (multi-ground), `P1-05` (pusta fiolka `0`), `P1-07`/`P1-08` (`MapVersion` w `OtbmFastReader`, 2. zapis przepełnień), `P1-10` (`save(path, const ChunkedMap&)` bez `.tmp.`), `P2-10` (Towns last-wins, limit 8192 B), `P2-13` (`OTBM_ROOTV1`), `P2-14` (`CustomItemAttrRule`), `P2-15` (ucięty plik w `OtbmIdConverter`).
  2. `ItemDatabaseResolverTest`: `P0-12` (`TfsOtb` prymat OTB nad DAT), `P0-13` (`movable`/`moveable`), `P0-15` (`Deprecated`), `P0-16` (`wareId`), `P0-07` (detekcja płynów `id < 100` + 3 dialekty `Tfs`/`Canary`/`Srv`), `P1-17` (`0x16 DONT_HIDE`), `P1-18..26`, `P1-28` (`transformDeEquipTo`), `P1-30` (światło DAT vs `otb_light`), `P2-04` (`isContainer` dla depozytów), `P2-05`, `P2-17`.
  3. `ChunkedMapTests` / `BrushSmoke` / `WallBrushSmoke`: `P0-08` (brak auto-promocji sąsiednimi plikami), `P0-09` (0-tile houses), `P0-10` (`<monsters>` + `<tvpspawn>` opaque), `P0-11` (`min_spawn_time_sec`), `P1-02`/`P1-03`/`P2-03` (stosy, Browse Tile guard, `WallDecorationBrush`), `P1-11..16`, `P1-29` (`Tile::isBlocking()` bez gruntu).
  4. NOWY `MapParityValidatorTests` + rozszerzenie `MapPropertiesAndContextUiTests`: inkrementalny cache chunków, `analyzeFormatChange` (`use_attribute_map` on/off, `GZIP`, `TFS <-> Canary`), undoable 1-click naprawy (`P0-09`, `P0-11`, `P0-14`, `P0-15`, `P1-28`, `P1-29`), `MapPropertiesSnapshot` Undo/Redo (`P1-09`).
- **Ostateczna bramka**: `python tools/check_arch.py` + `.\tools\build.ps1 -AllTests -Test` + `.\tools\build.ps1 -App`.
