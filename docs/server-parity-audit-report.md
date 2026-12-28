# Audyt parzystości `tibia-imgui-map-editor-parity` (`refactor/server-format-parity`) vs 6 serwerów referencyjnych Tibii

> **Audytowany stan:** worktree `E:/Github/tibia-imgui-map-editor-parity/`, branch **`refactor/server-format-parity`**.
>
> **Status wdrożeń z tego raportu (`2026-12-28` — WSZYSTKIE 36 ZATWIERDZONYCH POZYCJI WDROŻONE I ZWERYFIKOWANE):**
> - **Wdrożone i zweryfikowane w kodzie C++ (36/36 zatwierdzonych pozycji + dedykowany pędzel `Place NPC Spawn`):**
>   1. **Architektura bazowa:** całkowite usunięcie `OTBM_ATTR_ATTRIBUTE_MAP = 128`, `OtbmVersion::V6` (`raw=5`), `GenericAttributeMap`, `PodiumData::look_type_ex` oraz zjednoczenie rodzin Protobuf w jedną rodzinę `ServerFamily::Canary` (ścisłe 9 natywnych atrybutów `{4,5,6,7,8,10,14,15,22}` + niezależna flaga per-mapa `compress_gzip` wykrywana z magii `1F 8B`).
>   2. **Pakiet Spawn / NPC (`P0-07`, `P0-09`, `P0-10`, `P1-04` + osobny pędzel `Place NPC Spawn`):** osobny pędzel `NpcSpawnBrush` (pomarańczowy `#FF9900`, GPU kafelek `"npc"` w slocie 12, całkowicie ukryty na mapach TFS Unified z auto-przełączeniem przy zmianie zakładki), pełna izolacja Monster/NPC w spawnach (`P0-07`), 2-slotowy `Domain::Tile` (`monster` + `npc`) + round-trip `alternatives` (`P0-09`), zniesienie sztucznego sufitu `radius=30` (`MAX_RADIUS=256` + pełna obsługa `radius=-1` z `FloorSpawnSummary`, `P0-10`) oraz ochrona przed underflow `weight==0` w Crystal + pole `Weight` w Properties i walidatorze (`P1-04`).
>   3. **Fala 1 (`P0-01`, `P0-02`, `P0-03`, `P0-04`, `P0-05`, `P1-01`, `P2-01`):** blokada `OTBM V2` w Canary + bezwarunkowy węzeł `OTBM_WAYPOINTS`, górny limit `max_items_major` dla TFS, walidacja/sanityzacja (z undo/redo) stringów `>= 8192 B` i `0xFD..0xFF`, docelowy profil `OtbmConvertTarget` + 2 poprawki parsera w `OtbmIdConverter`, naprawiony szablon `11.00` (`dataDirectory="1525-CrystalServer"` + blokada `items.otb` w Protobuf), auto-match 32/32 map Canary (`3.62`) + domyślny `SplitMonsterNpc` oraz naprawa `is_pre_810` (`8.0 3.3` i `8.10/8.11`).
>   4. **Fala 2 (`P0-06`, `P0-08`, `P1-02`, `P1-03`, `P2-08`):** priorytet `isStackable()` nad `charges` dla stackable run + normalizacja `ATTR_COUNT=0→1`, pełna obsługa `Save As` (`derive_fresh_sidecar_names`) i pustych sidecarów dla nowych map (`emit_empty_sidecars`), bramka `allow_tfs_zone_flag_0x0040` przy odczycie oraz zapis stref z `ZoneStore` dla kafli bez `Domain::Tile`.
>   5. **Fala 3 (`P1-05`, `P1-06`, `P1-07`, `P1-08`, `P1-09`, `P1-11`, `P1-12`, `P1-13`, `P2-09`, `P2-11`):** brak wymuszania `Rotatable` z XML `rotateTo`, czyszczenie legacy bitów OTB `FLAG_FLOORCHANGE*` w `TfsOtb`, `CanReadText`-only z `appearances.dat` dla Canary/Crystal, niezależny `ItemFlag::Podium`, zaktualizowana paczka `data/1525-CrystalServer/items/items.xml` (`39 593` ID), 19 poprawnych płynów TFS (bez `8/9/12` i `LIQUID_INK`), ścisły porządek `[Order1 | Order2 | Common | OnTop]` + `Tile::repositionItemIfTierChanged`, wyrównane `OtbmTileItemPlacement.h` (standalone ground-border + TFS consecutive complex ground), first-wins dla duplikatów `<item id>` oraz mapowanie `market.category==12 → Rune`.
>   6. **Fala 4 (`P1-10`, `P1-14`, `P1-15`, `P1-16`, `P2-02`, `P2-04`, `P2-06`, `P2-12`, `P2-13`, `P2-14`):** miękkie `Info` dla Podium/Tier na stockowym TFS 10.98, rozdzielenie wizualnego `elevationPixels()` i `visualHookSouth/East()` od flag gameplay OTB, dokładna tabela `resolveServerCreateItemRewrite()` dla 6 serwerów, spójny `ChunkedMap::getDescription()` (`front()`), case-sensitive `WaypointBrush` + last-wins w parserze, `direction=2` dla NPC TFS + relokacja `<monsters>` + profilowy clamp `spawntime` w UI, bramkowany `ClientDataService::resolveItemTypeByLookId()` w 9 miejscach, fallback `client_data_` w `TileRenderer`/`TileRendererDiagonal` oraz clamp `defaultStartPhase 254→253`.
> - **Celowo pominięte (7 pozycji `NIE — Edytor mądrzejszy`):** `P1-17`, `P1-18`, `P2-03`, `P2-05`, `P2-07`, `P2-10`, `P2-15` (plus świadomy brak `OTBM_ATTR_ATTRIBUTE_MAP = 128` i `OtbmVersion::V6`).
> - **Wynik końcowej weryfikacji (`refactor/server-format-parity`):**
>   - `python tools/check_arch.py` → **PASS (0 błędów)**; `python tools/generate_lookup_tables.py --check` → **PASS**.
>   - Kompilacja Release x64 (`/W3 /we4715`): `TibiaMapEditor.exe` + 130 testów → **0 błędów, 0 ostrzeżeń**.
>   - `ctest --test-dir build-ninja --output-on-failure -j 8` → **130/130 PASS (100%, w tym 12/12 testów GL + nowe `NpcSpawnAndSplitParityTests` i `ServerParityWavesRegressionTests`)**.
>   - `TME_REAL_SERVER_DIR=E:\Github\tibia-servers ServerParityMatrixTests.exe` → **6/6 realnych serwerów PASS** (`TFS-8.0`, `TFS-8.60`, `TFS-10.98`, `TFS-ZONES`, `Canary-15.25` 1,94M kafli, `Crystal-15.30` GZIP 19,49M kafli / 25,10M itemów / 56 220→56 220 spawnów / 90 021 stworzeń).
>
> **Metodologia:** audyt bazowy z 5 równoległych ścieżek (`item-defs`, `otbm-binary`, `zones-spawns`, `stack-order`, `render-parity`) z cross-checkiem na stykach domen przeciwko 6 serwerom referencyjnym z epoki TFS OTB (8.00–10.98) i Protobuf/Appearances (15.25–15.30) w `E:/Github/tibia-servers/`.

---

## 1. Podsumowanie wykonawcze

### Serwery referencyjne (ground truth)

| Skrót | Serwer (`E:/Github/tibia-servers/`) | Epoka / Protokół | Definicje itemów | Format OTBM i sidecary |
| :--- | :--- | :--- | :--- | :--- |
| **T80** | `TFS-1.5-Downgrades-8.0` | OTB / **8.00** | `items.otb` `2.7.2-8.0` + `items.xml` | OTBM v2 (loader v0–v2), `-house.xml`, `-spawn.xml` |
| **T86** | `TFS-1.5-Downgrades-8.60` | OTB / **8.60** | `items.otb` `3.20.20-8.60` + `items.xml` | OTBM v2, `-house.xml`, `-spawn.xml` |
| **T1098** | `forgottenserver-10.98-main` | OTB / **10.97–10.98** | `items.otb` `3.57.62-10.98` + `items.xml` | OTBM v2, `-house.xml`, `-spawn.xml` (`<monsters>`) |
| **TZ** | `TFS-ZONES-main` | OTB / **10.97–10.98** (TFS 1.4.2) | `items.otb` `3.57.62-10.98` + `items.xml` | OTBM v2, `OTBM_TILEFLAG_ZONE = 1<<6` + `u16[]\0`, brak `*-zones.xml` |
| **CAN** | `canary-main` | Protobuf / **15.25** (+ `11.00`/`8.60`) | `appearances.dat` (42 107 obj.) + `items.xml` | OTBM `<= 5` (`raw 0..4`, 32/32 realnych map `raw_ver=2, items=3.62`, bez GZIP), `OTBM_TILE_ZONE=19`, `-monster/-npc/-zones/-house.xml` *(tag `128` świadomie niewspierany przez edytor)* |
| **CRY** | `crystalserver-main` | Protobuf / **15.30** (+ `10x`/`11.00`) | `appearances.dat` (43 392 obj.) + dual `items.xml` | OTBM `<= 5` (**42/43 map bez GZIP**, 1/43 **GZIP `1F 8B`** w `data-global/world/world.otbm`, `raw_ver=2/4`, `items=4.4`), `OTBM_TILE_ZONE=19`, `-monster/-npc/-zones/-house.xml` |

### Jak działa identyfikacja formatu po usunięciu tagu `128` i scaleniu `Canary`/`Crystal`

Edytor nie rozróżnia już „Canary vs Crystal” jako dwóch osobnych rodzin binarnych, ponieważ oba serwery używają identycznego formatu OTBM (ClientID z `appearances.dat`, ścisłe 9 natywnych atrybutów itemu `{4,5,6,7,8,10,14,15,22}`, split spawns `-monster.xml`/`-npc.xml`, `OTBM_TILE_ZONE=19` + `-zones.xml`). Jedyna różnica transportowa — **kompresja GZIP (`1F 8B`)** — jest **niezależną flagą per-mapa (`MapFormatProfile::compress_gzip`)**:
- Przy otwarciu pliku `.otbm` edytor sprawdza 2 bajty magii `1F 8B` (`GzipCodec::isGzipFile`) i ustawia `compress_gzip` na dokładny stan tej konkretnej mapy — przy zapisie mapa zachowuje kompresję 1:1 (chyba że użytkownik ręcznie zmieni checkbox GZIP w *Map Properties*). Otwarcie kolejnej karty nie dziedziczy flagi GZIP z poprzedniej (`isSecondMapCompatibleWith` dopuszcza jednoczesną edycję map GZIP i nieskompresowanych).
- Rozróżnienie **`Tfs` vs `Canary` (Canary/Crystal)** odbywa się w 3-warstwowym `MapFormatDetector::detect()`:
  1. **Warstwa 1 (twarde sygnały binarne w `.otbm`):** `1F 8B` (GZIP), `OTBM V5` (`raw == 4`), `items == 4.4`, `OTBM_ATTR_EXT_SPAWN_NPC_FILE (23)`, `OTBM_ATTR_EXT_ZONE_FILE (24)` lub węzły `OTBM_TILE_ZONE (19)` → **`ServerFamily::Canary`**. Flaga `OTBM_TILEFLAG_ZONE (0x0040)` lub sidecar `<spawns>` w OTBM `<= V3` bez atrybutów `23/24` → **`ServerFamily::Tfs`**.
  2. **Warstwa 2 (aktywny klient w sesji — dla neutralnych OTBM v3 bez sygnałów z Warstwy 1):** `ItemDataSource::Protobuf` → **`ServerFamily::Canary`**; `ItemDataSource::OTB` → **`ServerFamily::Tfs`** (z blokadą sondowania dysku pod kątem obcych plików Canary).
  3. **Warstwa 3 (tylko gdy brak klienta i sygnałów binarnych):** kanoniczne pliki sidecar obok `.otbm` (`*-monster.xml` / `*-npc.xml` / `*-zones.xml`).

### Podsumowanie statusu 43 pozycji z audytu

| Waga | Razem | `WDROŻONE` | `NIE — Edytor mądrzejszy` (pominięte celowo) |
| :--- | :---: | :---: | :---: |
| **P0 (Krytyczne)** | **10** | **10** | 0 |
| **P1 (Istotne)** | **18** | **16** | 2 (`P1-17`, `P1-18`) |
| **P2 (Drobne / Edge cases)** | **15** | **10** | 5 (`P2-03`, `P2-05`, `P2-07`, `P2-10`, `P2-15`) |
| **Razem** | **43** | **36** | **7** |

### Co na `refactor/server-format-parity` jest już w 100% POTWIERDZONE OK

1. **Jednolity, bezpieczny zapis Protobuf (`ServerFamily::Canary`) bez tagu `128` + niezależny GZIP per-mapa:** edytor nigdy nie emituje `OTBM_ATTR_ATTRIBUTE_MAP (128)` ani `OtbmVersion::V6` — wszystkie 43/43 mapy CrystalServer (42 nieskompresowane + 1 GZIP) i mapy Canary zapisują się wyłącznie ze ścisłym zestawem 9 natywnych atrybutów i zachowują własny stan GZIP (`1F 8B`) w round-tripie. Nieznany bajt `128` napotkany przy odczycie trafia do `opaque_attributes` z ostrzeżeniem i nigdy nie wycieka przy zapisie Canary.
2. **Izolacja OTB vs `Tibia.dat` (zero przecieku flag gameplay z DAT):** `Services/ItemDefinitionResolver.cpp:105-124,187-247` w trybie `TfsOtb` woła wyłącznie `applyDatVisualsOnly()`.
3. **Pikselowa identyczność `renderCached` == `renderDynamic` oraz poprawne warstwy renderu:** oba tory delegują do `TileRenderer::queueChunk` (`ChunkRenderingStrategy.cpp:365,397`) z identyczną separacją `Ground → OnBottom(order=1) → OnBottom(order!=1) → Common → Creature → OnTop`, zgodnymi shaderami `tile_batch`/`sprite_batch` i poprawnym `ReserveLocalPlayerSlot` w `IngamePreviewTileStack.h:42-50,171-188`.
4. **Kierunek `downItems` (A pod B → B na wierzchu) oraz kolejność FIFO w kontenerach i `alwaysOnTopOrder` (5/6 serwerów):** `Domain/Tile.cpp:342` + `ItemRenderer.h:335-343` + `OtbmWriter.cpp:166-180` odpowiadają 1:1 serwerowemu LIFO prepend + `GetTileDescription` na wszystkich 6 serwerach (poza `oldProtocol` 8.60 w Canary `P1-18` oraz bugiem `>=` w TFS 10.98 `P1-17`). **Nie odwracać `downItems`!**
5. **Auto-detekcja `FluidMapping` z `items.xml` i 12-slotowe arkusze 15.x:** `Domain/FluidColorMap.h:563-666` + `ClientDataService.cpp:259-292` poprawnie rozróżniają `Tfs` (w tym zamienione `2=lifefluid`/`10=blood` w TFS 8.60 XML) i `Canary` (1..20, w tym 12-slot `Ink/Chocolate/Candy`).
6. **Binarny rdzeń OTBM, `SinglePassStrict` kafli, brak wycieku `attr 23/24` na TFS, pusty `OTBM_WAYPOINTS` na V3–V5, niepusty `MapData`, transport GZIP i pomijanie domków 0-tile w `*-house.xml`:** zweryfikowane empirycznie na wszystkich 6 serwerach (w tym 19,49M kafli / 25,10M itemów z `crystalserver-main/data-global/world/world.otbm`).
7. **Protobuf wire codec (`appearances.dat` tagi `1..64`) + tie-break grup i `alwaysOnTopOrder` (`clip > top > bottom`):** 100% zgodne z `canary-main` (42 107 obj.) i `crystalserver-main` (43 392 obj.), łącznie z pomijaniem XML spoza `appearances.dat` (4 569 / 4 570 wpisów).
8. **Flagi bazowe (`PZ`/`NOPVP`/`NOLOGOUT`/`PVP`), domy (`OTBM_HOUSETILE`, `HOUSEDOORID`, 0-tile, `DropMovables`/`DropBed`/`DropTrashHolder`) i miasta `OTBM_TOWN` (w tym `(0,0,0)` temple, puste nazwy i last-wins):** w 100% spójne na wszystkich 6 serwerach.

---

## 2. Macierz parzystości (Obszar × 6 serwerów)

Legenda: **OK** — pełna parzystość | **Częściowe** — działa z ograniczeniami/defektami P1/P2 | **Błąd** — obecne krytyczne defekty P0 | **Nie dotyczy** — mechanizm nie istnieje w serwerze.

| Obszar / Podobszar | TFS 8.0 | TFS 8.60 | TFS 10.98 | TFS-ZONES | Canary (15.25) | Crystal (15.30) | Powiązane ID |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| **1. Definicje itemów** | | | | | | | |
| 1a. OTB / DAT flagi i izolacja (`ItemDefinitionResolver`) | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | Nie dotyczy | Nie dotyczy | `P1-06`, `P1-14`, `P1-15`, `P2-10` |
| 1b. Protobuf `appearances.dat` / `.proto` | Nie dotyczy | Nie dotyczy | Nie dotyczy | Nie dotyczy | **Częściowe** | **Częściowe** | `P1-07`, `P1-08`, `P2-11` |
| 1c. `items.xml` parsowanie i precedencja | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-05`, `P1-09`, `P2-09`, `P2-11` |
| 1d. Przestrzeń ID, szablony klientów i `OtbmIdConverter` | **Błąd** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | `P0-04`, `P0-05`, `P1-01`, `P1-09` |
| **2. Format binarny OTBM** | | | | | | | |
| 2a. Magia 4B, escape `FD/FE/FF`, `MapData` attrs `1,11,13,23,24` | **OK** | **OK** | **OK** | **OK** | **OK** | **OK** | — |
| 2b. Nagłówek (`version`, `items maj.min`) | **Częściowe** | **Błąd** | **Błąd** | **Błąd** | **Częściowe** | **Częściowe** | `P0-02`, `P0-04`, `P1-01`, `P1-09`, `P2-01` |
| 2c. Kompresja GZIP (`1F 8B`) i detekcja `Tfs`/`Canary` | **OK** | **OK** | **OK** | **OK** | **OK** | **OK** | `P2-13` |
| 2d. Węzły (`TileArea`, `Tile`/`HouseTile`, `Towns`, `Waypoints`) | **OK** | **OK** | **OK** | **OK** | **Błąd** (V2) | **Błąd** (V2) | `P0-01`, `P2-03`, `P2-04` |
| 2e. Atrybuty itemów (`4..22,40,41`) i `FileStream::getString` | **OK** | **OK** | **Częściowe** | **Częściowe** | **Błąd** | **Błąd** | `P0-03`, `P1-10` |
| **3. Strefy, domki, spawny, miasta, waypointy** | | | | | | | |
| 3a. Flagi bazowe (`PZ`/`NOPVP`/`NOLOGOUT`/`PVP`) | **OK** | **OK** | **OK** | **OK** | **OK** | **OK** | — |
| 3b. Custom Zones (`TFS-ZONES` & `Canary/Crystal`) | **OK** | **OK** | **OK** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-02`, `P2-07` |
| 3c. Domki (`OTBM_HOUSETILE`, `HOUSEDOORID`, 0-tile, `HOUSETILE` policy) | **OK** | **OK** | **OK** | **OK** | **OK** | **OK** | `P2-08` |
| 3d. Spawny (assign Monster/NPC, sloty, `radius>30`, `weight`) | **Błąd** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | `P0-07`, `P0-09`, `P0-10`, `P1-01`, `P1-04`, `P2-06` |
| 3e. Sidecary (`Save As`, nowe mapy, ścieżki) | **Błąd** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | `P0-08`, `P1-03` |
| 3f. Miasta i Waypointy | **OK** | **OK** | **OK** | **OK** | **Błąd** (V2) | **Błąd** (V2) | `P0-01`, `P2-04`, `P2-05` |
| **4. Kolejność stosu i podtypy** | | | | | | | |
| 4a. Kierunek `downItems` i kolejność w kontenerach | **OK** | **OK** | **OK** | **OK** | **OK*** | **OK** | `P1-18` (*8.60 multiprotocol) |
| 4b. `alwaysOnTopOrder` 1/2/3, `addStackedItem` i mutacje in-place | **Częściowe** | **Częściowe** | **Błąd*** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-12`, `P1-17` (*bug TFS 10.98) |
| 4c. `OTBM_ATTR_ITEM` vs `OTBM_ITEM` (2 groundy / ground-border) | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-13`, `P2-03`, `P2-08` |
| 4d. Stackable `count` i stackable runy (`isStackable && charges>0`) | **OK** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | **Błąd** | `P0-06`, `P2-08` |
| 4e. Płyny i splash (`FluidColorMap` + `ClampEmptySplashToWater`) | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-11`, `P2-13` |
| **5. Renderowanie i walidator vs serwer** | | | | | | | |
| 5a. `renderCached` == `renderDynamic` i `SubtypePattern` | **OK** | **OK** | **OK** | **OK** | **OK** | **OK** | `P2-13` |
| 5b. `Hangable`/hooki i `Elevation` vs `hasHeight` | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-14`, `P1-15`, `P2-15` |
| 5c. `Podium`, `CreatureRenderer` i animacje | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-10`, `P1-18`, `P2-12`, `P2-13`, `P2-14` |
| 5d. `MapParityValidator` (`CreateItem`, limit 10, `ZeroClientId`) | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | **Częściowe** | `P1-16`, `P2-11` |

---

## 3. Lista rozbieżności — P0 (Krytyczne)

### `P0-01` — Canary & Crystal odrzucają zapisany przez edytor `OTBM v2` (`raw=1`) przez brak węzła `OTBM_WAYPOINTS (15)`
- **Dotyczy:** Canary (15.25), Crystal (15.30).
- **Edytor:** `Domain/FormatRules.cpp:146-150` (włącza `OtbmVersion::V2` w `supported_otbm_versions_mask` dla Protobuf; `UI/Widgets/MapFormatOptionsWidget.cpp` pozwala wybrać V2), `IO/Otbm/OtbmWriterEntry.cpp:372-415` (emituje `OTBM_WAYPOINTS` dopiero dla `version >= OtbmVersion::V3`).
- **Serwery:** `canary-main/src/io/iomap.cpp:69, 85-88, 285-293` i `crystalserver-main/src/io/iomap.cpp:150, 161-165, 379-388` bezwarunkowo wywołują `parseWaypoints()` dla każdego `version <= 5` → `IOMapException("Could not read waypoints node.")`.
- **Repro:** Zapisz mapę Canary/Crystal z ustawieniem `OTBM v2` (walidator zwraca 0 błędów) → serwer odmawia startu.

### `P0-02` — Brak górnego limitu `max_items_major` dla TFS w `EffectiveFormatRules::validateHeaderItems`
- **Dotyczy:** TFS 8.60, TFS 10.98, TFS-ZONES (oraz TFS 8.0 przy niezgodnym nagłówku).
- **Edytor:** `Domain/FormatRules.cpp:274-294` sprawdza wyłącznie `major < min_items_major`; `MapParityValidator.cpp` i `MapFormatOptionsWidget.cpp` przepuszczają np. `items = 4.4` w profilu TFS bez błędu.
- **Serwery:** `T86:iomap.cpp:106-109`, `T1098:86-89`, `TZ:91-94` twardo odrzucają `majorVersionItems > Item::items.majorVersion` (`> 3`) komunikatem `"an upgraded items.otb is required"`.

### `P0-03` — `OtbmWriter` tylko ostrzega, lecz zapisuje w Canary/Crystal stringi `>= 8192 B` i bajty `0xFD..0xFF` → desync w `FileStream::getString()`
- **Dotyczy:** Canary (15.25), Crystal (15.30).
- **Edytor:** `IO/Otbm/OtbmItemAttrCodec.cpp`, `IO/Otbm/OtbmWriterEntry.cpp:54-71`, `IO/Otbm/OtbmWriterItems.cpp:27-41` inkrementują licznik/logują ostrzeżenie, ale dalej zapisują pełny string przez `writeString` (który escape'uje `0xFD..0xFF`).
- **Serwery:** `canary-main/src/io/filestream.cpp:44-57`, `crystalserver-main/src/io/filestream.cpp:115-128` — przy `len >= 8192` nie przesuwają `m_pos`, a dla `0xFD..0xFF` nie zdejmują bajtów escape → natychmiastowy desync i `IOMapException`.

### `P0-04` — `OtbmIdConverter` przepisuje ID, lecz kopiuje niezgodny nagłówek OTBM/GZIP/strefy, cicho robi no-op w Protobuf i zawiera 2 błędy parsera
- **Dotyczy:** Wszystkie 6 serwerów.
- **Edytor:** `IO/Otbm/OtbmIdConverter.cpp:84-149, 240-265` (kopiuje 1:1 `raw_version`, `items_major`, `items_minor`, `is_gzip`, `attr 23/24`, `TileZone 19`; w `processItemNode` nie pomija V1 inline count; `forwardTileFlagCodecTrailingBytes` nie sprawdza `allow_tfs_zone_flag_0x0040`); `Application/MapConversionHandler.cpp:69-89` (używa bieżącego `ClientDataService`, więc przy aktywnym Protobuf zwraca `"Success"` bez konwersji i nie przekazuje `zone_codecs`/`rules`).
- **Serwery:** Konwersja `T80` (`2.7`) → ClientID zostawia `major=2` (odrzucane przez `canary:iomap.cpp:71-73`); konwersja Canary/Crystal (`V5/4.4/GZIP/23/24/19`) → ServerID odrzucana przez wszystkie 4 TFS (`T80:102`, `T86:99,104,109`, `T1098:79,84,89`, `TZ:83,88,93`).

### `P0-05` — Szablon `11.00` w `clients_templates.toml` łączy `configType = "protobuf"` (ClientID) z `dataDirectory = "1281"` (ServerID!)
- **Dotyczy:** Canary (`11.00`), Crystal (`11.00`).
- **Edytor:** `clients_templates.toml:2668-2684` (`configType = "protobuf"`, `dataDirectory = "1281"`, `otbmVersions = [3]`, `otbId = 0`, `otbMajor = 0`), `Services/ClientDataService.cpp:273-335`, `Services/ItemXmlOverrideApplier.cpp:17-20, 91-255`.
- **Serwery:** `canary-main/src/items/items.cpp:173,356` i `crystalserver-main/src/items/items.cpp:170,472` (w `11.00` obowiązuje `ClientID == ItemID`).
- **Repro:** `data/1281/items/items.xml` jest indeksowany OTB ServerID. Na profilu `11.00` ClientID `2853` (bag) dostaje `"slain ghoul"`, `3031` (gold coin) → `"slain bonebeast"`, `3043` (crystal coin) → `"dead badger"`, **501** itemów (np. dachy `1209`, deski `1212`) dostaje `type="door"` + `locked_door=true`, **247** dostaje błędne `floorchange`, a pędzle/tilesety z `data/1281/` stawiają na mapie błędne ID.

### `P0-06` — Stackable runy (`isStackable && charges > 0`): podwójna emisja `ATTR_COUNT` + `ATTR_CHARGES` niszczy liczność stosu na 5/6 serwerach
- **Dotyczy:** TFS 8.60 (**33** runy), TFS 10.98 (**36**), TFS-ZONES (**36**), Canary (**36**), Crystal (**36**).
- **Edytor:** `Domain/ItemType.h:354-357` (`hasCharges()` zwraca `true` mimo `isStackable()`), `Services/ItemFactory.cpp:13-58` (tworzy `count=1, charges=3`), `IO/Otbm/OtbmWriterItems.cpp:43-68, 212-220` (emituje oba: `ATTR_COUNT=1` i `ATTR_CHARGES=3`), `IO/Otbm/OtbmFastItemParser.cpp:73-95`, `Services/Properties/PropertyCapabilityResolver.cpp`, `UI/Widgets/Properties/ItemPropertySections.cpp`, `Services/Properties/PropertyPlanner.cpp`.
- **Serwery:** `T86:item.cpp:150,360,445`, `T1098:133,344,430`, `TZ:136,352,437`, `CAN:mapcache.cpp:589,258 + item.cpp:704,922`, `CRY:mapcache.cpp:421,107 + item.cpp:331,539` — `ATTR_CHARGES` nadpisuje `ATTR_COUNT` (`setSubType → setItemCount`).
- **Repro:** (1) Postawienie SD runy (`2268`/`3155`) renderuje 1 runę, a na wszystkich 5 serwerach daje stos **3** run. (2) Wczytanie mapy ze stosem 50 SD (`ATTR_COUNT=50`) wyświetla w Properties `Charges: 0` zamiast `Count: 50`; zapis przy niezerowym `charges` nadpisuje 50 na 3.

### `P0-07` — Krzyżowe podkradanie stworzeń między spawnami Monster i NPC w `assignCreaturesToSpawns()` korumpuje `*-npc.xml` i `*-monster.xml`
- **Dotyczy:** Canary (15.25), Crystal (15.30).
- **Edytor:** `IO/Spawns/SpawnXmlWriteUtils.h:176-218` (`assignCreaturesToSpawns` iteruje wszystkie spawny bez sprawdzenia `hasNpcs()`/`hasMonsters()`), `IO/Spawns/SpawnXmlModelUtils.h:17-27` (`effectiveSpawnRadius` robi fallback między `radius` i `npc_radius`), `IO/Spawns/SplitCanarySpawnCodec.cpp:166-222`.
- **Serwery:** `canary-main/src/creatures/monsters/spawns/spawn_{monster,npc}.cpp`, `crystalserver-main/src/creatures/monsters/spawns/spawn_{monster,npc}.cpp` (niezależne listy `spawnMonsterList` / `spawnNpcList`).
- **Repro (empirycznie):** W `canary-main/data-otservbr-global/world/` **55 NPC**, w `crystalserver-main/data-global/world/` **67 NPC** (np. `Klaus` na `(31981,32826,2)` wewnątrz spawna potworów `r=3`; `Augustin` wewnątrz `r=13`) i w `data-crystal/world/` **2 NPC** (`Lara`, `Carpetman`) leżą w zasięgu spawna potworów o mniejszym `(y, x)` → po Open → Save spawn potworów kradnie NPC (zmieniając `masterPos`/`radius`!), a oryginalny spawn NPC ginie.

### `P0-08` — `File -> Save As` ignoruje `is_save_as` i nadpisuje sidecary źródłowej mapy na dysku
- **Dotyczy:** Wszystkie 6 serwerów.
- **Edytor:** `Application/MapOperationHandler.cpp:283, 404-432` przekazuje `is_save_as=true` do `performSave`, które nie przekazuje go dalej do `saving_service.save(...)`; `Services/Map/MapSavingService.cpp:305-352` używa domyślnego `derive_fresh_sidecar_names = false`, zachowując stare nazwy sidecarów źródłowej mapy (podczas gdy `saveConvertedCopy` w L461 ustawia `true`).
- **Repro:** Otwórz `world.otbm`, edytuj domy/spawny/zony, wybierz `Save As → world_copy.otbm` w tym samym katalogu → edytor nadpisuje `world-house.xml`, `world-spawn.xml`/`-monster.xml`/`-npc.xml`, `world-zones.xml` oryginalnej mapy.

### `P0-09` — Pojedynczy slot `Tile::creature` powoduje cichą utratę stworzeń (Monster+NPC, 2 NPC na kaflu, 2 `<monster>` w TFS unified)
- **Dotyczy:** Wszystkie 6 serwerów.
- **Edytor:** `Domain/Tile.h:258` (pojedyncze `std::unique_ptr<Creature> creature`), `IO/Spawns/SpawnXmlWriteUtils.h:95-120` (odrzuca Monster+NPC i 2 NPC na jednym kaflu), `IO/Spawns/UnifiedTfsSpawnCodec.cpp:306-311` (pomija `alternatives` przy zapisie TFS unified), `Brushes/Types/CreatureBrush.cpp:79`.
- **Serwery:** Wszystkie 6 serwerów wspierają osobne listy NPC i potworów (`CAN map.cpp:173-196`, `CRY:69-90`, `T80:spawn.cpp:419-443`, `T1098:379-400`); oficjalna `crystalserver-main/data-global/world/world-npc.xml` zawiera 2 wpisy `Lieutenant Harlan` na `(33850,32193,6)`.

### `P0-10` — `radius > 30` i `radius == -1` są przycinane w Properties, `CreatureBrush`, `SpawnQueries` i `SpawnTintPass` → utrata potworów po edycji
- **Dotyczy:** Crystal (15.30 — potwierdzone na oficjalnej mapie), Canary (15.25), TFS 8.0–ZONES.
- **Edytor:** `Core/Config.h:107` (`MAX_RADIUS = 30`), `UI/Widgets/Properties/CreatureSpawnSections.cpp:295,332`, `Services/Properties/PropertyPlanner.cpp`, `PropertyValidator.cpp`, `Brushes/Types/CreatureBrush.cpp:35,85`, `Domain/SpawnQueries.h:19-40`, `Domain/Spawn.h:69-74`, `Rendering/Passes/SpawnTintPass.cpp:86`.
- **Serwery:** `CAN spawn_monster.cpp:54-60`, `CRY spawn_monster.cpp:62-68` (brak górnego limitu, `-1` = nieskończony); `crystalserver-main/data-crystal/world/world-monster.xml` ma **5 spawnów `r > 30`** aż do `radius="100"` (103 potwory, max offset 100); TFS jedynie loguje warning.
- **Repro:** Otwarcie Properties na spawnie `r=100` i zatwierdzenie dowolnej zmiany przycina `radius` do `30` → przy zapisie giną wszystkie potwory w offsetach `31..100`.

---

## 4. Lista rozbieżności — P1 (Istotne niezgodności parzystości)

| ID | Dotyczy | Opis, dowody `plik:linia` i reprodukcja |
| :--- | :--- | :--- |
| **`P1-01`** | CAN, CRY | **Auto-match 32/32 map Canary (`ver=2, items=3.62`) i zapis `Unified` na 3 sub-mapach bez `attr 23/24`:** `StartupController.cpp`, `MapLoadingService.cpp`, `MapOperationCreateAndSec.cpp` uznają za Protobuf wyłącznie `V5+ && (0.0 \|\| 4.4)` → wszystkie 32 realne mapy Canary wybierają OTB `12.86` i psują multi-tab pod `15.25`. Ponadto na 3 sub-mapach (`habitats.otbm`, `nightmare_isle/{ankrahmun,darashia}-north.otbm`) bez `attr 23/24` nawet z ręcznym klientem `15.25` `MapFormatDetector.cpp:114-139` wybiera `SpawnStorageMode::Unified` (zapis `<spawns>`, w 100% ignorowany przez Canary/Crystal!). |
| **`P1-02`** | TZ, CAN, CRY | **Brak sprawdzenia `allow_tfs_zone_flag_0x0040` przy odczycie + utrata zon na pustych kaflach:** `OtbmFastTileParser.cpp` i `OtbmIdConverter.cpp:108-149` dekodują ogon `u16[]\0` przy bicie `0x0040` nawet w `SinglePassStrict` (Canary/Crystal). Dodatkowo `OtbmWriterEntry.cpp` zapisuje zony wyłącznie dla istniejących `Domain::Tile` (gubiąc pozycje w `ZoneStore` bez `Tile`, choć Canary/Crystal ładują `OTBM_TILE_ZONE` przed `isEmpty(true)`), a w mapach mieszanych (`OtbmFastReader.cpp`) zony TFS są odrzucane. |
| **`P1-03`** | Wszystkie 6 | **Nowe / puste mapy nie zapisują `EXT_HOUSE`/`EXT_SPAWN*` ani pustych XML:** `MapLoadingNewMap.cpp` + `MapSavingService.cpp` pomijają sidecary przy 0 domach/spawnach → wszystkie 6 serwerów wpada w zepsuty fallback `MAP_NAME + "-*.xml"` w CWD bez `data/world/` (`T80/T86:iomap.h:117-136`, `T1098:96-115`, `TZ:101-120`, `CAN:iomap.hpp:33-86`, `CRY:41-94`). |
| **`P1-04`** | CAN, CRY | **`weight` i `alternatives` bez UI + `weight="0"` psuje `uniform_random(0, totalWeight - 1)` w Crystal:** `SpawnXmlParseUtils.h:189` akceptuje `weight=0` (Crystal `spawn_monster.cpp:575` robi underflow `UINT32_MAX` na `totalWeight==0`!), a `PropertyPlanner.cpp`, `CreatureSpawnSections.cpp`, `SpawnCreaturesPanel.cpp` i `SpawnValidatorService.cpp` pomijają `weight`/`alternatives`. |
| **`P1-05`** | Wszystkie 6 | **XML `rotateto` wymusza `ItemFlag::Rotatable = true`, wbrew 6/6 serwerom:** `ItemXmlOverrideApplier.cpp:128-131` + `ItemDefinitionResolver.cpp:407-409` ustawiają `Rotatable` nawet bez binarnej flagi (`T86`: 3, `T1098/TZ`: 9, `CAN`: 182, `CRY`: 194 itemy). |
| **`P1-06`** | T80 | **TFS 8.0: nieczyszczone legacy bity OTB `FLAG_FLOORCHANGE*` (8..12) dają sprzeczne kierunki na 12 schodach/rampach:** `OtbReader.cpp:43-47` czyta bity 8..12 (ignorowane przez wszystkie 4 serwery TFS OTB), a `ItemXmlOverrideApplier.cpp:59-74` nie zeruje poprzednich kierunków (`1388`: OTB=`south`, XML=`east`; `1555`: `north+south` vs `east`). |
| **`P1-07`** | CAN, CRY | **Canary/Crystal: `CanWriteText` i `maxTextLen` brane z `appearances.dat` zamiast wyłącznie z `items.xml`:** `ItemDefinitionResolver.cpp:266,295-297` ustawia je z protobufa, podczas gdy `CAN items.cpp:248-249` i `CRY:245-246` biorą z protobufa wyłącznie `canReadText` (rozjazd dla `11442` oraz 29/28 itemów z niezerowym `maxTextLen`). |
| **`P1-08`** | CAN, CRY | **Canary/Crystal: brak domyślnego `wrapableTo = ITEM_DECORATION_KIT` (742/597 itemów) i nadpisywalne `isPodium()`:** `ItemType.h:336-338` wiąże `isPodium()` z `item_type` (nadpisywalne przez XML `type`), a `ItemDefinitionResolver.cpp:277-278` nie ustawia domyślnego `wrapableTo` (`CAN items.cpp:241-245,255`, `CRY:238-242,252`). |
| **`P1-09`** | CAN, CRY | **Nieaktualna paczka `data/1525-CrystalServer` (brak 6 388 ID Canary / 8 226 ID Crystal) + sztywny `min_items_major=3` na Crystal:** `clients_templates.toml` współdzieli stary katalog dla obu serwerów, a `FormatRules.cpp` zgłasza błąd `major < 3`, mimo że `crystalserver-main/src/io/iomap.cpp:142-150` nie wymusza `major >= 3` (w przeciwieństwie do Canary). |
| **`P1-10`** | T1098, TZ | **Brak ostrzeżeń `MapParityValidator` dla cichego ignorowania Podium (40) / Tier (41) w stockowym TFS 10.98/ZONES (`skip(15)`/`skip(1)`):** `FormatRules.cpp` + `MapParityRules.cpp:143-168` zwracają 0 ostrzeżeń dla TFS `>= 10.97`, choć `T1098/TZ item.cpp:585-623` tylko pomijają te bajty. *(W `ServerFamily::Canary` Podium i Tier są już pomijane i raportowane po usunięciu tagu `128`.)* |
| **`P1-11`** | T80, T86, T1098, TZ | **Nieistniejące ID płynów `8/9/12` w `FluidMapping::Tfs` (w tym czarny slot 8 dla `LIQUID_INK=8`):** `FluidColorMap.h:26-30,178-187,196-226` wystawia `8/9/12` w UI Properties (brak w TFS `const.h`/`items.xml`, a `fluidMap[8 & 7] == CLIENTFLUID_EMPTY`) i rysuje czarny slot 8 na arkuszach `>= 11`. |
| **`P1-12`** | Wszystkie 6 | **`Tile::addStackedItem` miesza `OnTop (order=3)` z `Common (order=0)` + mutacje ID in-place bez re-sortu `Tile::items_`:** `Domain/Tile.cpp:324-363` robi `push_back` dla obu (blokując swap `Common` w Browse Tile `TileActionService.cpp:58-68,166-225`), a `SelectionRotateAction.cpp:146-152`, `PropertyPlanner.cpp`/`PropertyApplier.cpp` i `TileActionService.cpp` nie przemieszczają itemu po zmianie `ItemStackTier`. |
| **`P1-13`** | Wszystkie 6 | **`OtbmTileItemPlacement.h`: błąd `tile_ground_is_complex` (2 groundy na TFS) oraz standalone ground-border (`border_base_ground_id == 0`) w `items_`:** `OtbmTileItemPlacement.h:61-66` kieruje ground-border bez bazowego groundu do `items_` (Canary/Crystal wstawiają go do `tile.ground`, a `MapParityRules.cpp` zgłasza `DuplicateGroundItem`); w L81-84 `tile_ground_is_complex` robi `DropDuplicateGround`, mimo że wszystkie 4 TFS nadpisują złożony `G1` przez `G2` dopóki `tile == nullptr` (`T80:325,381`, `T86:319,375`, `T1098:298,354`, `TZ:327,383`). |
| **`P1-14`** | Wszystkie 6 | **Odwrócona semantyka `HasElevation` vs `elevation > 0` między rendererem a `TileTraversalRules`:** `ItemRenderer.cpp:129` i `ItemType.h:392-393` (`elevationPixels()`, używane przez `PodiumRenderer.cpp:83`) bramkują wizualne przesunięcie pikselowe przez `hasElevation()` (`HasElevation`), choć `ItemDefinitionResolver.cpp:220-222` w trybie OTB kopiuje z DAT tylko `item.elevation` bez `HasElevation` (klient rysuje po `dat.elevation`). Z kolei `TileTraversalRules.cpp:192-233` (gameplay `hasHeight(3)`) sprawdza odwrotnie: `elevation > 0` zamiast `hasElevation()` (serwery liczą `CONST_PROP_HASHEIGHT`). |
| **`P1-15`** | T80, T86, T1098, TZ | **`applyDatVisualsOnly` nie kopiuje wizualnych flag `HookSouth`/`HookEast` z `.dat` w trybie OTB:** łamie kontrakt `Rendering/Tile/TileHookUtils.h:7-22`, ponieważ klient Tibia wybiera `pattern_x` (1=South, 2=East) wyłącznie z `Tibia.dat`, podczas gdy edytor zostawia flagi z `items.otb` (`ItemDefinitionResolver.cpp:187-248`). |
| **`P1-16`** | Wszystkie 6 | **`MapParityRules::DeEquipTransformItem` nie pasuje do `Item::CreateItem` na 6/6 serwerach:** `FormatRules.cpp:136,197` + `MapParityRules.cpp:81-93` sprawdzają jedynie `transform_de_equip_to != 0` dla TFS `>= 10.97` i Canary. Pomijają wszystkie **7 pól PvP/ścian** na wszystkich 6 serwerach (`*_PERSISTENT`), hardcoded ringi TFS 8.0/8.60 (`2202..2216`, `2640`, `6301`) oraz `ITEM_OLD_DIAMOND_ARROW` (CAN/CRY), a jednocześnie dają fałszywe alarmy na TFS 10.98/ZONES i Crystal (które w ogóle nie używają `transformDeEquipTo`!). |
| **`P1-17`** | **T1098** *(bug serwera)* | **`forgottenserver-10.98-main` odwraca kolejność `topItems` o równym `alwaysOnTopOrder` (`>=` LIFO):** `forgottenserver-10.98-main/src/tile.cpp:1381-1383` jako jedyny z 6 serwerów (nawet `TFS-ZONES` na 10.98 ma `>`) wstawia równe `alwaysOnTopOrder` w kolejności LIFO. |
| **`P1-18`** | **CAN (`8.60`/`11.00`)**, **CRY (`10x`/`11.00`)** *(multiprotocol)* | **Ograniczenia trybów `oldProtocol` / CipSoft `8.60` po stronie serwerów:** `canary-main/src/server/network/protocol/protocolgame.cpp:2199-2204` (`GetCipsoft860TileDescription`) iteruje `downItems` wstecz, a `oldProtocol` (`canary:795-811`, `crystal:556-571`) pomija podium (wczesny `return`) i wysyła surowe płyny `0..20`. |

---

## 5. Lista rozbieżności — P2 (Drobne / Edge cases)

1. **`P2-01` — `is_pre_810` w `FormatRules.cpp:60,71-72` i `OtbmFastReader` bez `options.rules`:** Szablony `8.10`/`8.11` (OTB major 2) dostają `min_items=3.8`, a `resolveFormatRules(profile, nullptr)` wymusza `3.8` (odrzucając poprawny nagłówek `3.3` w `TFS 8.0/data/world/world.otbm`); `OtbmFastReader.cpp` liczy `effective_rules` przed parsowaniem kafli przy wywołaniach bez `options.rules`.
2. **`P2-02` — Rozbieżny indeks `descriptions` w UI:** `Services/Properties/MapPropertyService.cpp:98` edytuje `descriptions_.front()` (stopkę RME), podczas gdy `Domain/ChunkedMap.cpp` i `StartupController.cpp` wyświetlają `descriptions_.back()`.
3. **`P2-03` — Duplikaty współrzędnych `OTBM_TILE`:** Edytor używa `LastDuplicateTileWins` (`FormatRules.cpp:133,192,257`, zgodne z Canary/Crystal), podczas gdy 4x TFS (`map.cpp:120-152`) scala itemy obu kafelków (nadpisując `ground` i zachowując flagi/dom pierwszego kafelka).
4. **`P2-04` — Waypointy (duplikaty, `(0,0,z)` / pusta nazwa, case-sensitivity):** 6/6 serwerów robi last-wins i akceptuje `(0,0,z)`/`""`, podczas gdy `OtbmFastMetaParser.cpp:89-105` robi first-wins i odrzuca `name.empty() || x==0 || y==0` (`OtbmWriterEntry.cpp:400`), a `WaypointBrush.cpp:72` porównuje case-insensitive.
5. **`P2-05` — `EditTownDialog` blokuje zapis miasta z `(0,0,0)` temple lub pustą nazwą:** `UI/Dialogs/EditTownDialog.cpp:187-193,396-399`, mimo pełnego wsparcia w `OtbmFastMetaParser`/`OtbmWriterEntry`.
6. **`P2-06` — Spawny P2 (detale XML i UI):** (a) domyślny `direction` NPC w 4x TFS to `2` (South, `creature.h:520-535`), edytor zapisuje `0` (North) w `SpawnXmlParseUtils.h:168-181`/`UnifiedTfsSpawnCodec.cpp:304`; (b) UI (`CreatureSpawnSections.cpp:250`, `SpawnCreaturesPanel.cpp:277`, `PropertyValidator.cpp:269`) dopuszcza `spawntime` `1..9s` na TFS (clamp dopiero przy zapisie) oraz brak górnego clampa `86400s`; (c) TFS `<monsters>` w `OpaqueSpawnXmlStore` (`UnifiedTfsSpawnCodec.cpp:212-267`) jest kruche przy przesuwaniu centrum spawna; (d) brak atrybutu `radius` w XML = `-1` na 6/6 serwerach vs `1` w `SpawnXmlParseUtils.h:105-108`.
7. **`P2-07` — Nazwa zony `"default"` case-insensitive:** `CanaryZoneStore.cpp:14` / `ZonesXmlReader.cpp:46` blokują także `"Default"`, podczas gdy Canary/Crystal odrzucają wyłącznie małe `"default"`.
8. **`P2-08` — Podtypy i puste `HOUSETILE`:** `OtbmFastItemParser.cpp:73-80` nie clampuje `OTBM_ATTR_COUNT=0` na stackable do `1` przy odczycie (6/6 serwerów normalizuje `0→1`); `Domain/Item.h:224` (`isComplex()`) dla patologicznego fluid/splash `count==1` w `ground_` zapisuje `OTBM_ATTR_ITEM` bez `ATTR_COUNT`; w Canary/Crystal inline `OTBM_ATTR_ITEM` na `HOUSETILE` filtruje `bed`/`movable`, ale nie `trashholder` (tylko child `OTBM_ITEM`), a `HOUSETILE` opróżniony po filtracji odpada w `isEmpty(true)` dopiero po rejestracji domu/strefy.
9. **`P2-09` — Duplikaty `<item id>` w `items.xml`:** Wszystkie 6 serwerów stosują **first-wins**, edytor **last-wins** (`Services/ClientDataService.cpp:273-312`).
10. **`P2-10` — `OtbReader` zasila `ItemType` z ignorowanych przez serwery pól OTB:** `0x22/0x23/0x2C` (`maxTextLen` na 11/21 itemach), `0x12` (`name`), `0x2E` (`classification`), bit 25 (`FullGround` na 1 632 itemach w 10.98/ZONES).
11. **`P2-11` — Pomniejsze edge case'y XML / Protobuf / custom assety:** customowe `pickupable="0"` w TFS 8.0/10.98/ZONES zeruje OTB `Pickupable` w `ItemXmlOverrideApplier.cpp:181-190` (serwery zapisują tam XML `pickupable` tylko do `allowPickupable`), `loottype` i `market.category → item_type` (34 runy bez XML `type="rune"`), ignorowane klucze XML (`transformonuse`, `forceserialize` w TFS-ZONES, `ignoreblocking` w TFS 8.60, `proficiency`, `stacksize`), `field` w Canary/Crystal, legacy XML `alwaysontop`/`toporder` (`ItemXmlOverrideApplier.cpp:22-56`), `clothes.slot`, `weapon_type` (tag 64), `proficiencyId` u16 vs u32, OTB `AlwaysOnBottom order==0 → 2` (`ItemDefinitionResolver.cpp:382-385` — 0 wystąpień w stockowych OTB), oraz praktycznie martwa ścieżka `ZeroClientIdItem` w trybie Protobuf (`id >= 100`, brakujące ID wpadają w `UnknownItemId`).
12. **`P2-12` — `CreatureRenderer` bez bramkowania protokołowego + 9 niebramkowanych fallbacków `getItemTypeByClientId`:** `CreatureRenderer.cpp:64-68,308-360,475-479` zawsze rysuje addons/mount/mountColors niezależnie od docelowego protokołu (brak mounta w 8.0/8.60, brak kolorów mounta w 10.98/ZONES i `oldProtocol`); ponadto 4 miejsca w `Rendering/` (`CreatureRenderer.cpp:64`, `CreatureSpriteHelper.cpp:40`, `SpriteGeometry.cpp:471`, `IngamePreviewTilePass.cpp:99`) i 5 w warstwach przyległych (`PixelPerfectHitTester.cpp:79`, `TilePartCollector.cpp:145`, `SearchTargetSilhouetteBuilder.cpp:205`, `OutfitOverlay.cpp:180`, `PreviewOcclusionCollector.cpp:388`) robią niebramkowany fallback `ServerId → ClientId` (bramkować przez `Protobuf || DAT`, jak w `PodiumRenderer.cpp`).
13. **`P2-13` — Drobne rozjazdy `SpriteGeometry`, `highlight_items`, `computeViewKey` oraz niuanse Canary vs Crystal:** `SpriteGeometry.cpp:354-366` nie stosuje `ClampEmptySplashToWater`; w zjednoczonej rodzinie `ServerFamily::Canary` włączono `ClampEmptySplashToWater` i `hides_zero_client_id_items` (zgodne z Crystal; Canary `15.25` nie clampuje pustego splasha `0→1` i nie ukrywa `id==0`); ręczne włączenie GZIP w *Map Properties* jest kompatybilne tylko z CrystalServer (`canary-main` nie obsługuje GZIP — auto-detekcja `1F 8B` pilnuje tego automatycznie); `TileRenderer.cpp:69-75` / `TileRendererDiagonal.cpp:150-157` sprawdzają `topmost->getType()->isBorder()` bez fallbacku `client_data_`; `ChunkRenderingStrategy.cpp:161` koduje do `view_key` pola używane tylko przez `IngamePreviewTileStack.h`.
14. **`P2-14` — Animacje (`defaultStartPhase` clamp `254` i `OLD_PROTOCOL`):** `ProtobufToDatConverter.cpp:125` clampuje `defaultStartPhase` do `254u`, co koliduje z sentinelem `254u` w `ItemAnimation.cpp:86` (0 kolizji na oficjalnych zasobach, fix: clamp do `253u`); `OLD_PROTOCOL` w Canary/Crystal wysyła `ANIMATION_DESYNC (0xFF)` dla animacji bez `random_start_phase`.
15. **`P2-15` — *[Defekt serwera]* Canary i Crystal zamieniają `isVertical`/`isHorizontal` przy ładowaniu hooków z `appearances.dat`:** `canary-main/src/items/items.cpp:250-251` i `crystalserver-main/src/items/items.cpp:247-248` mapują `HOOK_TYPE_SOUTH → isVertical` i `HOOK_TYPE_EAST → isHorizontal` odwrotnie niż `game.cpp` — wizualnie edytor i klient są w 100% poprawne (nie odwracać!).

---

## 6. Proponowany plan napraw w falach (wyłącznie dla pozycji z werdyktem `TAK` z Sekcji 7)

### Fala 1 — Krytyczne blokery OTBM, profili i szablonów (`P0-01`..`P0-05` + `P1-01`)
1. `P0-01`, `P0-02`: usunąć `V2` z maski Protobuf + wymusić `OTBM_WAYPOINTS`; dodać `max_items_major` dla TFS.
2. `P0-03`: pilnować limitu `< 8192 B` i zakazu `0xFD..0xFF` na wejściu UI + wyraźny błąd/auto-fix zamiast cichego ucinania.
3. `P0-04`, `P0-05`, `P1-01`: naprawić `OtbmIdConverter` (docelowy profil + blokada no-op w Protobuf + 2 fixy parsera), odpiąć OTB `dataDirectory="1281"` od szablonu `11.00`, naprawić auto-match 32 map Canary (`3.62` + `attr 23/24`) i domyślny `SplitMonsterNpc` dla `ServerFamily::Canary`.

### Fala 2 — Krytyczne naprawy utraty danych w runach, spawnach i `Save As` (`P0-06`..`P0-10` + `P1-02`, `P1-03`, `P1-04`)
1. `P0-06`: bezwzględny priorytet `isStackable()` nad `charges`.
2. `P0-07`, `P0-08`, `P1-03`: rozdzielić filtrowanie Monster/NPC w `assignCreaturesToSpawns()`, przekazać `is_save_as` do `derive_fresh_sidecar_names`, emitować puste sidecary XML dla nowych map.
3. `P0-09`, `P0-10`, `P1-02`, `P1-04`: 2-slotowy `Tile` (`monster` + `npc`) + emisja `alternatives` w TFS unified; rozdzielić limit pędzla (`30`) od limitu modelu/Properties (`radius > 30` i `-1`); bramka `allow_tfs_zone_flag_0x0040` + zapis zon bez `Tile`; clamp/guard `weight >= 1` (ochrona przed underflow w Crystal) + pole `Weight` w Properties.

### Fala 3 — Definicje itemów, kolejność stosu i płyny (`P1-05`..`P1-13`)
1. `P1-05`, `P1-06`, `P1-07`, `P1-08` (tylko `ItemFlag::Podium`), `P1-09` (aktualizacja paczek XML `15.25`/`15.30`).
2. `P1-11`, `P1-12`, `P1-13`: odfiltrować `8/9/12` z `FluidMapping::Tfs`; utrzymać `[Order1 | Order2 | Common | OnTop]` + re-sort po mutacjach in-place; naprawić `tile_ground_is_complex` i standalone ground-border w `OtbmTileItemPlacement.h`.

### Fala 4 — Renderowanie, walidator i wybrane drobiazgi (`P1-10`, `P1-14`..`P1-16` + wybrane `P2`)
1. `P1-14`, `P1-15`, `P1-16`, `P1-10` (miękkie `Info`/`Warning` dla TFS 10.98 `40`/`41`).
2. Wybrane P2 o realnym zysku: `P2-01`, `P2-02`, `P2-04` (tylko `WaypointBrush` case-sensitive + last-wins w parserze), `P2-06` (UI spawntime + TFS NPC `direction=2` + `<monsters>` move), `P2-12` (9 fallbacków `getItemTypeByClientId`), `P2-13` (tylko `TileRenderer` null-type + `computeViewKey`).

---

## 7. Tabela decyzyjna — czy wdrażać, czy zostawić (edytor mądrzejszy od serwera) i JAK

Legenda rekomendacji:
- **`TAK — Wdrożyć`** — twardy bug edytora (crash serwera, utrata/korupcja danych albo jasna sprzeczność z 5–6 serwerami).
- **`TAK — Ale inaczej`** — prawdziwy problem, ale ślepe naśladowanie serwera pogorszyłoby UX lub bezpieczeństwo danych; kolumna *Jak to zrobić mądrze* opisuje docelowe rozwiązanie.
- **`OPCJONALNIE`** — mały edge case; robić tylko przy okazji, bez pilności.
- **`NIE — Edytor mądrzejszy`** — edytor celowo chroni użytkownika lub błąd/quirk leży po stronie serwera; **nie psuć edytora**.

| ID | Waga | Problem (skrót) | Rekomendacja | Dlaczego / Jak to zrobić mądrze |
| :--- | :---: | :--- | :--- | :--- |
| **`P0-01`** | P0 | Canary/Crystal odrzucają `OTBM v2` (brak `OTBM_WAYPOINTS`) | **`WDROŻONE`** | Usunięto `V2` z maski `ServerFamily::Canary` (`FormatRules.cpp`) i wymuszono emisję `OTBM_WAYPOINTS` przy każdym zapisie Canary (`OtbmWriterEntry.cpp`). |
| **`P0-02`** | P0 | TFS nie ma górnego limitu `max_items_major` (`4.4` przechodzi) | **`WDROŻONE`** | Dodano `max_items_major = std::max(3u, client_otb_major)` dla TFS w `EffectiveFormatRules` i naprawę nagłówka w `MapParityFixer`. |
| **`P0-03`** | P0 | Stringi `>= 8192 B` i bajty `0xFD..0xFF` desyncują Canary/Crystal | **`WDROŻONE`** | Bez cichego ucinania: walidacja wejścia `< 8192 B` / bez `0xFD..0xFF` w `PropertyValidator`, `UnsafeStringBytes` podniesione do `Error` + `can_auto_fix=true`, oraz transakcyjna sanityzacja (z undo/redo) w `MapParityFixer`. |
| **`P0-04`** | P0 | `OtbmIdConverter` kopiuje zły nagłówek/GZIP, no-op w Protobuf, 2 bugi | **`WDROŻONE`** | Dodano `OtbmConvertTarget` (docelowa wersja/items/GZIP + filtrowanie `attr 23/24`, `TileZone 19`, TFS `0x0040`), blokadę no-op w Protobuf (`MapConversionHandler`), fix V1 inline count i bramkę `allow_tfs_zone_flag_0x0040`. |
| **`P0-05`** | P0 | Szablon `11.00` łączy `protobuf` z OTB `dataDirectory="1281"` | **`WDROŻONE`** | Przepięto `11.00` w `clients_templates.toml` na `dataDirectory="1525-CrystalServer"` (`otbId=4, otbMajor=4`) i dodano blokadę sąsiadującego `items.otb` w `ClientDataService::loadItemData()` dla Protobuf. |
| **`P0-06`** | P0 | Stackable runy emitują `ATTR_COUNT` + `ATTR_CHARGES` (psuje stos) | **`WDROŻONE`** | `ItemType::hasCharges()` zwraca `false` dla `isStackable()`; `ItemFactory`, `OtbmWriterItems`, `OtbmFastItemParser` i `PropertyCapabilityResolver` dają bezwzględny priorytet `isStackable()`. |
| **`P0-07`** | P0 | `assignCreaturesToSpawns()` kradnie NPC między spawnami Monster/NPC | **`WDROŻONE`** | Ścisłe filtrowanie Monster/NPC bez krzyżowego fallbacku promienia w `Spawn::effectiveRadius`, `SpawnQueries`, `CreatureBrush`, `SpawnXmlWriteUtils`, `SplitCanarySpawnCodec` + osobny pędzel `NpcSpawnBrush`. |
| **`P0-08`** | P0 | `File -> Save As` nadpisuje sidecary źródłowej mapy | **`WDROŻONE`** | Przekazano `derive_fresh_sidecar_names = (is_save_as && stem_changed)` z `MapOperationHandler::performSave` do `MapSavingService::save()`. |
| **`P0-09`** | P0 | Pojedynczy slot `Tile::creature` gubi Monster+NPC / 2 NPC / 2 `<monster>` | **`WDROŻONE`** | **2-slotowy `Tile` (`monster` + `npc`)** z pełnym undo/redo w `TileSnapshot`, zachowanie `alternatives` NPC w `SplitCanarySpawnCodec` oraz emisja `alternatives` w `UnifiedTfsSpawnCodec`. |
| **`P0-10`** | P0 | Clamp `radius > 30` i brak obsługi `radius == -1` | **`WDROŻONE`** | `Config::Spawn::MAX_RADIUS = 256` (wspiera pędzle 100x100 i spawny `r=100`), pełna obsługa `radius == -1` (checkbox `Unlimited (-1)` w Properties) i dynamiczne `FloorSpawnSummary` O(1) w `SpawnQueries`/`SpawnTintPass`. |
| **`P1-01`** | P1 | Auto-match 32/32 map Canary (`3.62`) + `Unified` na 3 sub-mapach | **`WDROŻONE`** | Wspólne `MapFormatDetector::isHeaderProtobufMap()` + kanoniczne sidecary Tier-3 w `StartupController`/`MapLoadingService`/`MapOperationCreateAndSec` oraz domyślny `SplitMonsterNpc` dla `ServerFamily::Canary`. |
| **`P1-02`** | P1 | Brak bramki `allow_tfs_zone_flag_0x0040` przy odczycie + zony bez `Tile` | **`WDROŻONE`** | Dodano `codec->allowsTileFlagBy(rules)` w `OtbmFastTileParser` oraz `IZoneStore::collectOccupiedPositions` w `OtbmWriterEntry::writeTileAreas` dla stref na pustych pozycjach. |
| **`P1-03`** | P1 | Nowe/puste mapy nie emitują `EXT_*` ani pustych plików XML | **`WDROŻONE`** | Dodano `emit_empty_sidecars` w `SidecarPlanOptions`/`MapSavingService` i włączono dla nowych map oraz `Save As` (`MapOperationCreateAndSec`, `MapOperationHandler`). |
| **`P1-04`** | P1 | `weight="0"` psuje Crystal (`UINT32_MAX` underflow) + brak UI dla `weight` | **`WDROŻONE`** | Guard `weight == 0` w `SplitCanarySpawnCodec` (clamp primary do `1` + warning), `SpawnIssueType::InvalidWeight` w `SpawnValidatorService`, oraz pole `Weight` (z undo/redo) w Properties dla potworów na mapach split. |
| **`P1-05`** | P1 | XML `rotateto` wymusza `ItemFlag::Rotatable = true` | **`WDROŻONE`** | Usunięto wymuszanie `ItemFlag::Rotatable` z `rotateTo` w `ItemXmlOverrideApplier.cpp` i `ItemDefinitionResolver.cpp`. |
| **`P1-06`** | P1 | TFS 8.0: legacy bity OTB `FLAG_FLOORCHANGE*` (8..12) | **`WDROŻONE`** | Czyszczenie bitów `FloorChange*` OTB w `ItemDefinitionResolver::resolve` (`TfsOtb`) oraz reset poprzednich kierunków przed nadpisaniem XML w `ItemXmlOverrideApplier.cpp`. |
| **`P1-07`** | P1 | Canary/Crystal: `CanWriteText`/`maxTextLen` brane z `appearances.dat` | **`WDROŻONE`** | W trybie `CanaryProtobuf` z `appearances.dat` pobierane jest wyłącznie `CanReadText` (`CanWriteText`/`WriteOnce`/`maxTextLen` wyłącznie z `items.xml`). |
| **`P1-08`** | P1 | Canary/Crystal: nadpisywalne `isPodium()` i domyślne `wrapableTo` | **`WDROŻONE`** | Dodano niezależny `ItemFlag::Podium` w `ItemType.h` i `ItemDefinitionResolver.cpp` (niepodatny na nadpisanie XML `type`). |
| **`P1-09`** | P1 | Stara paczka `data/1525-CrystalServer` + `min_items_major=3` na Crystal | **`WDROŻONE`** | Zaktualizowano `data/1525-CrystalServer/items/items.xml` z CrystalServer 15.30 (`31 374 → 39 593` ID; `DataPacksXmlTests` PASS) i zachowano guard `min_items_major = 3`. |
| **`P1-10`** | P1 | TFS 10.98/ZONES cicho ignorują Podium `40` i Tier `41` (`skip`) | **`WDROŻONE`** | Dodano miękkie `ParitySeverity::Info` w `MapParityRules.cpp` dla TFS `>= 10.97` bez blokowania zapisu ani UI. |
| **`P1-11`** | P1 | Nieistniejące płyny `8/9/12` i `LIQUID_INK=8` w `FluidMapping::Tfs` | **`WDROŻONE`** | Usunięto `8/9/12` z `kValidFluidTypes` (`22 → 19`) oraz mapowanie `Tfs LIQUID_INK → 8u` w `Domain/FluidColorMap.h`. |
| **`P1-12`** | P1 | `Tile::addStackedItem` miesza `OnTop` z `Common` + brak re-sortu in-place | **`WDROŻONE`** | `Domain/Tile.cpp::addStackedItem` utrzymuje ścisłe `[Order1 \| Order2 \| Common \| OnTop]`, dodano `Tile::repositionItemIfTierChanged()` podpięte w `SelectionRotateAction` i `PropertyApplier`. |
| **`P1-13`** | P1 | `OtbmTileItemPlacement.h`: `tile_ground_is_complex` + standalone ground-border | **`WDROŻONE`** | Wyrównano `DecideOtbmTileItemPlacement`: standalone ground-border trafia do `ground_`, a na TFS kolejny ground nadpisuje także złożony `G1`. |
| **`P1-14`** | P1 | Odwrócona semantyka `HasElevation` vs `elevation > 0` (render vs gameplay) | **`WDROŻONE`** | `ItemType::elevationPixels()` zwraca `elevation` (używane przez `ItemRenderer`/`PodiumRenderer`), a `TileTraversalRules` sprawdza `hasElevation()` (`CONST_PROP_HASHEIGHT`). |
| **`P1-15`** | P1 | `applyDatVisualsOnly` nie kopiuje wizualnych `HookSouth`/`HookEast` z `.dat` | **`WDROŻONE`** | Dodano dedykowane flagi wizualne `HasDatHooks`/`DatHookSouth`/`DatHookEast` i helpery `visualHookSouth()`/`visualHookEast()` w `TileHookUtils.h` bez przecieku do flag gameplay OTB. |
| **`P1-16`** | P1 | `MapParityRules::DeEquipTransformItem` nie pasuje do `Item::CreateItem` | **`WDROŻONE`** | Przepisano na `resolveServerCreateItemRewrite()` z dokładną tabelą 7 pól PvP, ringów/butów TFS, `ITEM_OLD_DIAMOND_ARROW` i `transform_de_equip_to` per rodzina (0 fałszywych alarmów na TFS 10.98/Crystal). |
| **`P1-17`** | P1 | `forgottenserver-10.98-main` ma bug `>=` (LIFO równego `topOrder`) | **`NIE — Edytor mądrzejszy`** | To pojedynczy bug w tym konkretnym forku TFS (pozostałe 5/6 serwerów ma FIFO `>`). **Nie psuć FIFO w edytorze** — poprawka należy do serwera. |
| **`P1-18`** | P1 | Canary/Crystal `oldProtocol` (8.60/11.00) odwraca `downItems` / pomija podium | **`NIE — Edytor mądrzejszy`** | Ograniczenie warstwy sieciowej starego klienta w serwerze; zapis `.otbm` jest poprawny. **Nic nie zmieniać w edytorze.** |
| **`P2-01`** | P2 | `is_pre_810` dla 8.10/8.11 + `OtbmFastReader` bez `options.rules` | **`WDROŻONE`** | Oparto `is_pre_810` na `otb_major <= 2` oraz akceptacji `3.3..3.7` przy `client == nullptr` (`TFS-8.0/world.otbm`). |
| **`P2-02`** | P2 | `MapPropertyService` edytuje `descriptions_.front()`, a UI pokazuje `back()` | **`WDROŻONE`** | `Domain/ChunkedMap.cpp::getDescription()` zwraca `descriptions_.front()`, spójnie z `MapPropertyService`. |
| **`P2-03`** | P2 | Duplikaty współrzędnych `OTBM_TILE` (`LastWins` vs TFS merge) | **`NIE — Edytor mądrzejszy`** | Zduplikowany `OTBM_TILE` na tych samych `(x,y,z)` to uszkodzony plik — edytor nigdy takich nie generuje, a `LastWins` jest czystsze i zgodne z Canary/Crystal. Zostawić (ew. logować warning). |
| **`P2-04`** | P2 | Waypointy: duplikaty, `(0,0,z)`/`""`, case-insensitive w `WaypointBrush` | **`WDROŻONE`** | `WaypointBrush` porównuje case-sensitive, `OtbmFastMetaParser` stosuje last-wins na duplikatach; celowo zachowano blokadę pustych/`(0,0,z)` waypointów w UI. |
| **`P2-05`** | P2 | `EditTownDialog` blokuje `(0,0,0)` temple i pustą nazwę miasta | **`NIE — Edytor mądrzejszy`** | I/O już zachowuje istniejące `(0,0,0)` w round-tripie, a dialog słusznie nie pozwala mapperowi przez pomyłkę utworzyć bezimiennego miasta na `(0,0,0)`. Zostawić. |
| **`P2-06`** | P2 | Spawny P2: TFS NPC `dir=2`, UI `spawntime` 10..86400, `<monsters>` move, brak `radius` | **`WDROŻONE`** | Domyślny `direction=2` (South) dla NPC TFS, relokacja `<monsters>` przy przesuwaniu centrum spawna, profilowy clamp `spawntime` w UI (`10..86400` TFS / `1..86400` Canary); zachowano bezpieczne domyślne `radius=1`. |
| **`P2-07`** | P2 | Blokowanie nazwy zony `"Default"` case-insensitive (serwer blokuje tylko `"default"`) | **`NIE — Edytor mądrzejszy`** | Tworzenie zony `"Default"` obok systemowej `"default"` to gwarantowane pomyłki w skryptach Lua. Zostawić blokadę case-insensitive w UI (ew. tylko w `ZonesXmlReader` przepuszczać istniejące `"Default"` z warningiem). |
| **`P2-08`** | P2 | `ATTR_COUNT=0 → 1` przy odczycie stackable + patologiczny fluid w `ground_` | **`WDROŻONE`** | Dodano normalizację `OTBM_ATTR_COUNT=0 → 1` dla stackable w `OtbmFastItemParser.cpp`. |
| **`P2-09`** | P2 | Duplikaty `<item id>` w `items.xml` (first-wins vs last-wins) | **`WDROŻONE`** | Zmieniono `ClientDataService::loadItemData()` na first-wins z ostrzeżeniem w logu dla duplikatów `<item id>`. |
| **`P2-10`** | P2 | Ignorowane przez serwery pola OTB (`0x12 name`, `classification`, `FullGround`) | **`NIE — Edytor mądrzejszy`** | Nazwa z OTB (`0x12`) ratuje czytelność w edytorze, gdy brak wpisu w `items.xml`, a reszta nie psuje zapisu ani renderu. **Nie usuwać** tych metadanych. |
| **`P2-11`** | P2 | Edge case'y XML/Protobuf (`pickupable="0"`, `market.category`, klucze gameplay) | **`WDROŻONE`** | Zmapowano Protobuf `market.category == Runes (12) → ItemTypeEnum::Rune` w `ItemDefinitionResolver.cpp`; zachowano Canary/Crystal `allowpickUpAble="0"` (reward chest `19202`/`19250`) i pominięto zbędne klucze gameplayowe. |
| **`P2-12`** | P2 | `CreatureRenderer` mounty/addony + 9 niebramkowanych fallbacków `ClientId` | **`WDROŻONE`** | Dodano `ClientDataService::resolveItemTypeByLookId()` (fallback `ClientId` wyłącznie dla `Protobuf \|\| DAT`) i podpięto wszystkie 9 miejsc w `Rendering/`, `Presentation/`, `Services/` i `Application/`. |
| **`P2-13`** | P2 | `SpriteGeometry` splash, `highlight_items`, `computeViewKey`, niuanse CAN vs CRY | **`WDROŻONE`** | Dodano fallback `client_data_->getItemTypeByServerId(...)` dla `nullptr` typu w `TileRenderer.cpp` i `TileRendererDiagonal.cpp` (z zachowaniem zjednoczonej rodziny `ServerFamily::Canary` i kontraktu `TileIndicatorTests`). |
| **`P2-14`** | P2 | `defaultStartPhase` clamp `254` vs sentinel `254` + `OLD_PROTOCOL` | **`WDROŻONE`** | Zmieniono clamp `defaultStartPhase` z `254u` na `253u` w `ProtobufToDatConverter.cpp:125`. |
| **`P2-15`** | P2 | Canary/Crystal zamieniają `isVertical`/`isHorizontal` przy hookach z `.dat` | **`NIE — Edytor mądrzejszy`** | Potwierdzony bug po stronie serwerów Canary i Crystal — edytor i klient Tibii działają w 100% poprawnie. **Absolutnie nie odwracać!** |
