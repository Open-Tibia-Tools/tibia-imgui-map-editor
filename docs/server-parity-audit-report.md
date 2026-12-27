# Raport audytu parzystości Tibia ImGui Map Editor względem 7 serwerów referencyjnych

> **Zakres audytu**: Niezależna weryfikacja pełnej parzystości formatu map, definicji przedmiotów, kolejności stosowania, stref/spawnów/domków oraz renderowania pomiędzy `ImguiMapEditor` (C++20 / OpenGL / Dear ImGui) a 7 serwerami referencyjnymi reprezentującymi dwie epoki protokołów Tibii:
> - **Era OTB / `Tibia.dat` (7.72–10.98)**: `TVP-main` (7.72), `TFS-1.5-Downgrades-8.0` (8.00), `TFS-1.5-Downgrades-8.60` (8.60), `forgottenserver-10.98-main` (10.98), `TFS-ZONES-main` (10.98 + TFS custom zones).
> - **Era Protobuf / `appearances.dat` (15.25–15.30)**: `canary-main` (15.25), `crystalserver-main` (15.30).
>
> **Materiał dowodowy**: Inspekcja źródeł C++ edytora i 7 serwerów, skany binarne wszystkich 79 plików `.otbm`, 5 plików `items.otb`, 7 plików `items.xml` oraz obu plików `appearances.dat`, zweryfikowane wzajemnie w pięciu ścieżkach audytowych (`render-parity`, `zones-spawns`, `stack-order`, `item-defs`, `otbm-binary`) i pięciu niezależnych przebiegach cross-check.

---

## 1. Podsumowanie wykonawcze (Executive Summary)

### Liczba zdeduplikowanych rozbieżności

| Priorytet | Liczba | Charakterystyka wpływu |
| --- | :---: | --- |
| **P0 (Krytyczne)** | **18** (`P0-01`..`P0-18`) | Błąd uruchomienia serwera / przerwanie ładowania mapy, cicha utrata danych lub korupcja mapy na zapisie, krytyczna rozbieżność wizualna (np. inne kolory płynów, usunięte wyposażenie domków, niewidoczne obiekty powyżej limitu stosu). |
| **P1 (Istotne)** | **30** (`P1-01`..`P1-30`) | Istotna niezgodność parzystości semantycznej, utrata metadanych na round-tripie, mylące podglądy edytora lub blokery workflow między dystrybucjami serwerów. |
| **P2 (Drobne / Edge cases)** | **17** (`P2-01`..`P2-17`) | Przypadki brzegowe dla niestandardowych assetów, różnice wewnętrzne między ścieżkami edytora, pomniejsze niespójności walidacji i konfiguracji domyślnej. |
| **Razem** | **65** | Wszystkie nakładające się znaleziska z 5 ścieżek zostały scalone do jednego kanonicznego ID z zachowaniem kompletu dowodów. |

### Najważniejsze ryzyka (Top Risks)

1. **Krytyczne błędy ładowania map po zapisie w edytorze**:
   - **Canary 15.25 / Crystal 15.30**: Pominięcie pustego węzła `OTBM_WAYPOINTS` na mapach OTBM V3/V4 (`P0-01` — dotyczy wszystkich 32 map Canary i 31 submap Crystal używających `raw_version=2`), zapis nieobsługiwanych/kolidujących atrybutów itemów (`Duration=16`, `PodiumOutfit=40`, `Tier=41`, `AttributeMap=128`, `opaque_attributes` — `P0-03`), jednoprzebiegowy parser atrybutów kafelka łamany przez `opaqueAttributes` przed `OTBM_ATTR_ITEM` (`P0-06`), oraz nagłówek Protobuf `0.0` odrzucany przez Canary (`P0-17`).
   - **TFS 8.0–10.98 / TVP 7.72**: Zapis zerobajtowego `OTBM_MAP_DATA` bez atrybutów (`P0-02`), przypadkowa promocja mapy TFS/TVP do emisji atrybutów Canary `23`/`24` przez sąsiednie pliki `-npc.xml`/`-zones.xml` lub pozostałość `zone_file` (`P0-08`), oraz renderowanie bez ostrzeżenia 734 itemów `ITEM_GROUP_DEPRECATED`, które przerywają ładowanie mapy na wszystkich 5 serwerach OTB (`P0-15`).
   - **Wszystkie 7 serwerów**: Zapis domków mających 0 kafelek do `*-house.xml` przerywa `Houses::loadHousesXML()` na każdym z 7 serwerów (`P0-09`).
2. **Cicha utrata danych na cyklu wczytaj → zapisz**:
   - Zapis mapy TVP 7.72 lub TFS z blokami `<tvpspawn>` / `<monsters>` bezpowrotnie kasuje spawny (`P0-10` — w TVP ginie 9 951/9 951 spawnów).
   - Zapis mapy Canary `ver=2`/`4`/`5` cicho porzuca `OTBM_ATTR_ATTRIBUTE_MAP (128)` (w tym opisy `desc`, podium i custom attributes) oraz degraduje OTBM v6 (`raw_version=5`) do `4` (`P0-04`, `P0-05`).
   - Puste fiolki/rozlania bez `OTBM_ATTR_COUNT` zamieniają się w wodę (`COUNT=1`) przy zapisie (`P1-05`).
3. **Poważna rozbieżność „mapper widzi X, gracz widzi Y / nic”**:
   - Trzy niezgodne dialekty ID płynów: `FluidColorMap.h` obsługuje wyłącznie TFS 8.0–10.98, zamieniając krew na wino, szlam na błoto itd. na TVP 7.72 i Canary/Crystal 15.x (`P0-07`).
   - Ciche usuwanie ruchomych przedmiotów (6/7 serwerów) oraz łóżek i śmietników (Canary/Crystal) z `HOUSETILE` (`P0-14`), pogłębione ignorowaniem `movable="0"` w `items.xml` (`P0-13`).
   - Limit 10 rzeczy na kafelek (`MAX_STACKPOS = 10`) w `ProtocolGame::GetTileDescription` na wszystkich 7 serwerach bez odzwierciedlenia w edytorze (`P0-18`).

### Werdykt przekrojowy dla dwóch epok serwerów

- **Era OTB (`TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`)**: Architektura bazowa edytora (kodowanie węzłów OTBM, stosowanie `downItems`, maski flag kafelków, obsługa `TFS-ZONES`, format binarny OTB i haki `HookEast`/`HookSouth`) jest bardzo dobrze wyrównana z TFS 8.60–10.98. Główne luki to zanieczyszczanie definicji OTB flagami z `Tibia.dat` (`P0-12`), brak obsługi specyficznych dialektów TVP (`<tvpspawn>`, dialekt płynów `0..12`, atrybuty `23..28`, `DONT_HIDE` w Gen 3) oraz brak profilowania docelowego serwera przy zapisie (atrybuty `16`/`40`/`41`/`128`, `23`/`24`, zerowy `OTBM_MAP_DATA`, `spawntime < 10s`).
- **Era Protobuf (`Canary 15.25`, `Crystal 15.30`)**: Odczyt schematu `appearances.dat`, kompresja GZIP i zapis `OTBM_TILE_ZONE` są solidnie zaimplementowane, ale **warstwa zapisu OTBM i semantyka obiektów zakłada model TFS/RME zamiast kontraktu `MapCache`/`BasicItem` Canary/Crystal**. Skutkuje to krytycznymi crashami na `ver=2` (brak `OTBM_WAYPOINTS`, `Duration`/`Tier`/`PodiumOutfit`/`opaque`, jednoprzebiegowy parser kafelka), utratą `AttributeMap (128)` i `wareId` (~5 000 itemów), niezgodnością płynów oraz brakiem przełącznika GZIP. Rozwiązanie wymaga wprowadzenia jawnego **profilu dialektu serwera (`ServerDialect` / rozszerzonego `MapFormatProfile`)** kontrolującego serializację, walidację, mapowanie płynów i wskazówki wizualne.

---

## 2. Macierz parzystości (Obszar × 7 serwerów)

Legenda statusów: `OK` (brak wykrytych rozbieżności) | `Częściowe` (wyłącznie P2) | `Błąd (P1)` (istotna rozbieżność, bez P0) | `Błąd (P0)` (krytyczna rozbieżność P0) | `Nie dotyczy`.

| Obszar audytu | TVP 7.72 | TFS 8.0 | TFS 8.60 | TFS 10.98 | TFS-ZONES 10.98 | Canary 15.25 | Crystal 15.30 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **Tibia.dat / OTB** | **Błąd (P0)** (`P0-12`, `P0-15`, `P1-17`, `P1-18`, `P1-26`, `P2-17`) | **Błąd (P0)** (`P0-12`, `P0-15`, `P1-18`, `P1-19`, `P1-26`, `P2-17`) | **Błąd (P0)** (`P0-12`, `P0-15`, `P1-18`, `P1-26`, `P2-17`) | **Błąd (P0)** (`P0-12`, `P0-15`, `P1-18`, `P1-26`, `P2-17`) | **Błąd (P0)** (`P0-12`, `P0-15`, `P1-18`, `P1-26`, `P2-17`) | Nie dotyczy | Nie dotyczy |
| **Protobuf / `appearances.dat`** | Nie dotyczy | Nie dotyczy | Nie dotyczy | Nie dotyczy | Nie dotyczy | **Błąd (P0)** (`P0-16`, `P1-18`, `P1-25`, `P1-26`, `P2-02`, `P2-05`) | **Błąd (P0)** (`P0-16`, `P1-18`, `P1-25`, `P1-26`, `P2-02`, `P2-05`) |
| **`items.xml`** | **Błąd (P0)** (`P0-13`, `P1-20`..`P1-24`, `P2-04`, `P2-05`, `P2-17`) | **Błąd (P0)** (`P0-13`, `P1-20`..`P1-24`, `P2-04`, `P2-05`, `P2-17`) | **Błąd (P0)** (`P0-13`, `P1-20`..`P1-24`, `P2-04`, `P2-05`, `P2-17`) | **Błąd (P0)** (`P0-13`, `P1-20`..`P1-24`, `P2-04`, `P2-05`, `P2-17`) | **Błąd (P0)** (`P0-13`, `P1-20`..`P1-24`, `P2-04`, `P2-05`, `P2-17`) | **Błąd (P0)** (`P0-13`, `P1-20`..`P1-22`, `P1-24`, `P2-04`, `P2-05`, `P2-17`) | **Błąd (P0)** (`P0-13`, `P1-20`..`P1-22`, `P1-24`, `P2-04`, `P2-05`, `P2-17`) |
| **OTBM Header / GZIP / Structure** | **Błąd (P0)** (`P0-02`, `P0-08`, `P1-06`, `P1-07`, `P2-12`, `P2-13`, `P2-15`, `P2-16`) | **Błąd (P0)** (`P0-02`, `P0-08`, `P1-06`, `P1-07`, `P2-13`, `P2-15`, `P2-16`) | **Błąd (P0)** (`P0-02`, `P0-08`, `P1-07`, `P2-12`, `P2-13`, `P2-15`, `P2-16`) | **Błąd (P0)** (`P0-02`, `P0-08`, `P1-07`, `P2-12`, `P2-13`, `P2-15`, `P2-16`) | **Błąd (P0)** (`P0-02`, `P0-08`, `P1-07`, `P2-12`, `P2-13`, `P2-15`, `P2-16`) | **Błąd (P0)** (`P0-01`, `P0-04`, `P0-06`, `P0-17`, `P1-06`, `P1-07`, `P1-09`, `P1-10`, `P2-10`, `P2-12`, `P2-13`, `P2-15`, `P2-16`) | **Błąd (P0)** (`P0-01`, `P0-06`, `P1-06`, `P1-07`, `P1-09`, `P1-10`, `P2-10`, `P2-12`, `P2-13`, `P2-15`, `P2-16`) |
| **OTBM Item Attributes** | **Błąd (P0)** (`P0-03`, `P0-05`, `P0-07`, `P1-05`, `P1-06`, `P2-11`, `P2-14`) | **Błąd (P0)** (`P0-03`, `P0-05`, `P1-05`, `P1-06`) | **Błąd (P0)** (`P0-03`, `P0-05`, `P1-05`) | **Błąd (P0)** (`P0-03`, `P0-05`, `P1-05`, `P1-08`) | **Błąd (P0)** (`P0-03`, `P0-05`, `P1-05`, `P1-08`) | **Błąd (P0)** (`P0-03`, `P0-04`, `P0-05`, `P0-07`, `P1-05`, `P1-06`, `P1-08`) | **Błąd (P0)** (`P0-03`, `P0-05`, `P0-07`, `P1-05`, `P1-06`) |
| **Tile Flags & Custom Zones** | **Błąd (P0)** (`P0-08`, `P1-11`, `P2-07`) | **Błąd (P0)** (`P0-08`, `P1-11`) | **Błąd (P0)** (`P0-08`, `P1-11`) | **Błąd (P0)** (`P0-08`, `P1-11`) | **Błąd (P0)** (`P0-08`, `P1-11`, `P2-09`) | **Błąd (P0)** (`P0-06`, `P1-10`, `P1-11`, `P1-12`, `P1-29`, `P2-09`) | **Błąd (P0)** (`P0-06`, `P1-10`, `P1-11`, `P1-12`, `P1-29`, `P2-09`) |
| **Houses / Spawns / Towns / Waypoints** | **Błąd (P0)** (`P0-09`, `P0-10`, `P0-11`, `P1-13`, `P1-14`, `P1-16`, `P2-08`, `P2-10`, `P2-11`) | **Błąd (P0)** (`P0-09`, `P0-10`, `P0-11`, `P1-13`, `P1-14`, `P1-16`, `P2-08`, `P2-10`, `P2-11`) | **Błąd (P0)** (`P0-09`, `P0-10`, `P0-11`, `P1-13`, `P1-14`, `P1-16`, `P2-08`, `P2-10`, `P2-11`) | **Błąd (P0)** (`P0-09`, `P0-10`, `P0-11`, `P1-13`, `P1-14`, `P1-16`, `P2-08`, `P2-10`, `P2-11`) | **Błąd (P0)** (`P0-09`, `P0-10`, `P0-11`, `P1-13`, `P1-14`, `P1-16`, `P2-08`, `P2-10`, `P2-11`) | **Błąd (P0)** (`P0-01`, `P0-09`, `P1-13`..`P1-16`, `P2-08`, `P2-10`, `P2-11`) | **Błąd (P0)** (`P0-01`, `P0-09`, `P1-13`..`P1-16`, `P2-08`, `P2-10`, `P2-11`) |
| **Stack Order & Placement** | **Błąd (P0)** (`P0-12`, `P1-02`..`P1-04`, `P2-03`, `P2-06`) | **Błąd (P0)** (`P0-12`, `P1-02`..`P1-04`, `P2-03`, `P2-06`) | **Błąd (P0)** (`P0-12`, `P1-02`..`P1-04`, `P2-03`, `P2-06`) | **Błąd (P0)** (`P0-12`, `P1-01`..`P1-04`, `P2-03`, `P2-06`) | **Błąd (P0)** (`P0-12`, `P1-02`..`P1-04`, `P2-03`, `P2-06`) | **Błąd (P1)** (`P1-01`..`P1-04`, `P2-03`, `P2-05`, `P2-06`) | **Błąd (P1)** (`P1-02`..`P1-04`, `P2-03`, `P2-05`, `P2-06`) |
| **Rendering vs Server Truth** | **Błąd (P0)** (`P0-07`, `P0-13`, `P0-15`, `P0-18`, `P1-02`..`P1-04`, `P1-17`, `P1-27`, `P1-29`, `P1-30`, `P2-01`) | **Błąd (P0)** (`P0-13`, `P0-14`, `P0-15`, `P0-18`, `P1-02`..`P1-04`, `P1-27`, `P1-29`, `P1-30`, `P2-01`) | **Błąd (P0)** (`P0-13`, `P0-14`, `P0-15`, `P0-18`, `P1-02`..`P1-04`, `P1-27`, `P1-29`, `P1-30`, `P2-01`) | **Błąd (P0)** (`P0-13`, `P0-14`, `P0-15`, `P0-18`, `P1-01`..`P1-04`, `P1-27`..`P1-30`, `P2-01`) | **Błąd (P0)** (`P0-13`, `P0-14`, `P0-15`, `P0-18`, `P1-02`..`P1-04`, `P1-27`..`P1-30`, `P2-01`) | **Błąd (P0)** (`P0-05`, `P0-07`, `P0-13`, `P0-14`, `P0-18`, `P1-01`..`P1-04`, `P1-27`..`P1-30`, `P2-01`, `P2-02`) | **Błąd (P0)** (`P0-05`, `P0-07`, `P0-13`, `P0-14`, `P0-18`, `P1-02`..`P1-04`, `P1-27`..`P1-30`, `P2-01`, `P2-02`) |

---

## 3. Zweryfikowane rozbieżności — P0 (Krytyczne)

### `P0-01` — Pominięcie pustego węzła `OTBM_WAYPOINTS` (`15`) na OTBM V3/V4 (`raw_version = 2/3`) przerywa start Canary i Crystal Server

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30` *(bezpieczne na wszystkich 5 TFS/TVP, które akceptują pusty `OTBM_WAYPOINTS` dla `headerVersion > 1`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/IO/Otbm/OtbmWriterEntry.cpp:285-303` — bezwarunkowo emituje `OTBM_WAYPOINTS` wyłącznie gdy `version == OtbmVersion::V5` (`raw = 4`); dla `V3`/`V4` (`raw = 2/3`, linie `291-296`) pomija węzeł, gdy `waypoints.empty()` lub `waypoint_target == OtbmWriteTarget::Xml`.
  - **Serwery**: `canary-main/src/io/iomap.cpp:86,289-291` oraz `crystalserver-main/src/io/iomap.cpp:165,384-386` bezwarunkowo wywołują `parseWaypoints()` dla każdej wersji OTBM i rzucają `IOMapException("Could not read waypoints node.")`, gdy brakuje węzła. Wszystkie 5 serwerów TFS/TVP akceptują pusty `OTBM_WAYPOINTS` przy `headerVersion > 1` (`TVP-main/src/iomap.cpp:87-88`, `TFS-1.5-Downgrades-8.0/src/iomap.cpp:152-153`, `TFS-1.5-Downgrades-8.60/src/iomap.cpp:146-147`, `forgottenserver-10.98-main/src/iomap.cpp:126-127`, `TFS-ZONES-main/src/iomap.cpp:130-131`).
  - **Dowód na realnych mapach**: Wszystkie 32 pliki `.otbm` w `canary-main` (m.in. `canary.otbm`, `otservbr-custom.otbm`) i 31 submap w `crystalserver-main` używają `raw_version = 2` (`V3`), mają 0 waypointów i kończą się pustym węzłem `FE 0F FF`.
- **Scenariusz reprodukcji**: Otwórz `canary-main/data-canary/world/canary.otbm` (`ver=2`, 0 waypointów) w edytorze i zapisz. Uruchomienie Canary lub Crystal kończy się fatalnym wyjątkiem `IOMapException("Could not read waypoints node.")`.
- **Rekomendacja naprawy**: W `IO/Otbm/OtbmWriterEntry.cpp:285-296` zawsze emitować węzeł `OTBM_WAYPOINTS` (nawet pusty) dla `version >= OtbmVersion::V3` (na wzór `OTBM_TOWNS`). Jest to w 100% kompatybilne ze wszystkimi 7 serwerami.

---

### `P0-02` — Zerobajtowy (bezatrybutowy) węzeł `OTBM_MAP_DATA` przerywa ładowanie na WSZYSTKICH 5 serwerach TFS/TVP

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98` *(Canary/Crystal tolerują 0 atrybutów przez `default: stream.back(); end = true;`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/IO/Otbm/OtbmWriterEntry.cpp:36-46,96-127` (`writeStringAttrIfValid` pomija puste stringi i nie zapisuje żadnego atrybutu zastępczego). Gdy mapa nie ma opisu ani ścieżek sidecarów (np. nowa mapa z `Application/MapOperationCreateAndSec.cpp:58-86` z pustym `config.description`, gdzie `saveHouses=false, saveSpawns=false`), payload `OTBM_MAP_DATA` ma 0 bajtów (`FE 02 FE ...`).
  - **Serwery**: `OTB::Loader::getProps()` zwraca `false`, gdy `std::distance(node.propsBegin, node.propsEnd) == 0`, więc `parseMapDataAttributes()` przerywa ładowanie komunikatem `"Could not read map data attributes."`:
    - `TVP-main/src/fileloader.cpp:90-95` + `src/iomap.cpp:646-650`
    - `TFS-1.5-Downgrades-8.0/src/fileloader.cpp:106-111` + `src/iomap.cpp:172-176`
    - `TFS-1.5-Downgrades-8.60/src/fileloader.cpp:106-111` + `src/iomap.cpp:166-170`
    - `forgottenserver-10.98-main/src/fileloader.cpp:88-92` + `src/iomap.cpp:145-149`
    - `TFS-ZONES-main/src/fileloader.cpp:90-95` + `src/iomap.cpp:150-154`
- **Scenariusz reprodukcji**: Utwórz nową mapę TFS/TVP bez domków i spawnów (lub wyczyść opis w `MapPropertiesDialog`), zapisz i załaduj na dowolnym z 5 serwerów TFS/TVP → natychmiastowy błąd startu serwera `"Could not read map data attributes."`.
- **Rekomendacja naprawy**: W `IO/Otbm/OtbmWriterEntry.cpp:96-127` śledzić flagę `bool wrote_any_map_attr`; jeśli żaden atrybut `OTBM_MAP_DATA` nie został zapisany, wyemitować pojedynczy pusty `OTBM_ATTR_DESCRIPTION` (`01 00 00` — 3 bajty, brak syntetycznego banera, akceptowany przez wszystkie 7 serwerów).

---

### `P0-03` — Nieobsługiwane i kolidujące atrybuty itemów (`Duration=16`, `PodiumOutfit=40`, `Tier=41`, `AttributeMap=128`, `RuneCharges=12`, `opaque_attributes`) przerywają ładowanie serwerów

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30`, `TVP 7.72`, `TFS 8.0`, `TFS 8.60` *(oraz `TFS 10.98` / `TFS-ZONES 10.98` w przypadku emisji `AttributeMap=128`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/IO/Otbm/OtbmWriterItems.cpp:173-219,264-271,324-326,344-359`, `Domain/OtbmVersion.h:38-67`, `IO/Otbm/OtbmReader.h:68-69`:
    - Emituje `Duration (16)` na **wszystkich** wersjach OTBM (`V1..V5`).
    - Emituje `opaque_attributes` (w tym `DecayingState=17`, `WrittenDate=18`, `WrittenBy=19`, `SleeperGuid=20`, `SleepStart=21`) na **wszystkich** wersjach włącznie z `V5`.
    - Emituje `PodiumOutfit (40)` (15 B) oraz `Tier (41)` (1 B) na `V1..V4` (tłumione tylko na `V5`).
    - Na `V4` (`raw=3`) wykonuje dual-write: `AttributeMap (128)` obok natywnych `Tier (41)`, `PodiumOutfit (40)`, `Duration (16)`.
    - Emituje `RuneCharges (12)` na celach `< 8.20` non-V5.
  - **Serwery**:
    - **Canary** (`canary-main/src/map/mapcache.cpp:541-634`, `src/io/iomap.cpp:241-248`, `src/items/items_definitions.hpp:243-244`, `src/world/world_snapshot.cpp:391-416,458-490`, `src/world/world_runtime_items.cpp:95-103`): `BasicItem::readAttr()` obsługuje wyłącznie `{4, 5, 6, 7, 8, 10, 14, 15, 22, 128}`. Każdy inny bajt (`12`, `16`, `17..21`, `40`, `41`) wpada w `default: stream.back(); end = true;`, co zostawia nieprzeczytane bajty przed `0xFF` i powoduje rzucenie `IOMapException("Could not end node.")`. Co więcej, `items_definitions.hpp:243-244` definiuje **`ATTR_TIER = 40`** i **`ATTR_CUSTOM = 41`** — bezpośrednia kolizja enumów z edytorem/TFS (`PodiumOutfit = 40`, `Tier = 41`). Dodatkowo na V4 dual-write `world_snapshot.cpp:391-416` odrzuca `aid`/`uid > 65535` i przepuszcza `"tier"`/`"charges"`/`"serverId"` do custom attributes.
    - **Crystal** (`crystalserver-main/src/map/mapcache.cpp:403-457`, `src/io/iomap.cpp:337-343`, `src/items/items_definitions.hpp:252-253`): `BasicItem::readAttr()` obsługuje wyłącznie `{4, 5, 6, 7, 8, 10, 14, 15, 22}` — **bez `128` (`AttributeMap`)**. Każdy z atrybutów `{12, 16, 17..21, 40, 41, 128}` kończy się wyjątkiem `IOMapException("Could not end node.")`.
    - **TVP 7.72** (`TVP-main/src/item.h:99-100`, `src/item.cpp:880-890,935-944`): `40 = ATTR_DECAYTO` (4 B `i32`), `41 = ATTR_ATTACK_SPEED` (4 B `u32`) — kolizja szerokości binarnej z 15 B `PodiumOutfit` i 1 B `Tier` desynchronizuje strumień (`ATTR_READ_ERROR`); `128` nieobsługiwane.
    - **TFS 8.0 / 8.60** (`TFS-8.0/src/item.cpp:688`, `TFS-8.60/src/item.cpp:667`): `40`, `41`, `128` → `ATTR_READ_ERROR`.
    - **TFS 10.98 / TFS-ZONES** (`TFS-10.98/src/item.cpp:612-625`, `TFS-ZONES/src/item.cpp:618-631`): pomijają `40` (15 B) i `41` (1 B), akceptują `16`, odrzucają `128`.
- **Scenariusz reprodukcji**: Ustaw `duration` na dowolnym przedmiocie na mapie Canary/Crystal (`ver=2` lub `ver=4`), lub ustaw `tier`/`podium` na mapie Canary `ver=2`/`3`, TVP `ver=2` lub TFS 8.60 `ver=2`, zapisz i uruchom serwer → twardy błąd ładowania mapy.
- **Rekomendacja naprawy**: Uzależnić zbiór dozwolonych atrybutów w `OtbmWriterItems.cpp` od jawnego profilu docelowego serwera (`ServerItemAttrCapabilities`): dla Canary emitować wyłącznie `{4..8, 10, 14, 15, 22}` + `128 (AttributeMap)` (podium/tier/desc/custom przez `128`), dla Crystal wyłącznie `{4..8, 10, 14, 15, 22}`, dla TVP/TFS 8.0/8.60 bez `{40, 41, 128}`, z czytelnym ostrzeżeniem w `OtbmWriteResult::warnings` przy pomijaniu niekompatybilnych atrybutów.

---

### `P0-04` — Cicha utrata `OTBM_ATTR_ATTRIBUTE_MAP` (`128`) przy zapisie Canary `ver=2`/`4`/`5` oraz cichy downgrade OTBM v6 (`raw_version = 5 → 4`)

- **Dotknięte serwery**: `Canary 15.25`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/Otbm/OtbmReaderHeader.cpp:47-51`, `IO/Otbm/OtbmFastReader.cpp:144-147`, `IO/Otbm/OtbmIdConverter.cpp:397-399` spłaszczają `raw_version == 5` (OTBM v6) do `otbm_version = 4` (`OtbmVersion::V5`). `IO/Otbm/OtbmFastItemParser.cpp:365-371` wczytuje `OTBM_ATTR_ATTRIBUTE_MAP (128)` na wszystkich wersjach do `item.generic_attributes`, lecz `IO/Otbm/OtbmWriterItems.cpp:324-326` i `Domain/OtbmVersion.h:46-48` emitują `128` **wyłącznie** dla `version == OtbmVersion::V4` (`raw_version == 3`).
  - **Serwer**: `canary-main/src/io/iomap.cpp:69` akceptuje `version <= 5`; `canary-main/src/map/mapcache.cpp:572-611` dekoduje `OTBM_ATTR_ATTRIBUTE_MAP (128)` na wszystkich wersjach `0..5` (wszystkie 32 stockowe mapy Canary mają `raw_version = 2`); `canary-main/src/world/world_snapshot.cpp:695-698` wprost definiuje OTBM v6 (`raw_version = 5`) z `AttributeMap`. Ponadto `canary-main/src/map/mapcache.cpp:624-627` **ignoruje** natywny `ATTR_DESC (7)` (zakomentowany kod!), ładując opisy wyłącznie przez `"desc"` w `AttributeMap (128)` (`world_snapshot.cpp:404`, `world_runtime_items.cpp:17,107`).
- **Scenariusz reprodukcji**: Otwórz mapę Canary `ver=2`, `ver=4` lub `ver=5` zawierającą itemy z `OTBM_ATTR_ATTRIBUTE_MAP (128)` (custom attrs, `desc`, `name`, `article`, `plural`, `writer`, `date`, `subtype`, dane podium) i zapisz → edytor cicho usuwa całą mapę atrybutów i zamienia nagłówek `ver=5` na `ver=4`.
- **Rekomendacja naprawy**: Dodać `OtbmVersion::V6 = 5` w `Domain/OtbmVersion.h` (zachowywać `raw_version = 5` bez downgrade'u) oraz emitować `OTBM_ATTR_ATTRIBUTE_MAP (128)` zawsze, gdy aktywny jest profil Canary (niezależnie od `raw_version` 2/3/4/5) i item posiada atrybuty `AttributeMap` (w tym `desc`/podium).

---

### `P0-05` — Rozbieżność Podium (format OTBM vs `AttributeMap`, semantyka `PodiumVisible`, kierunek domyślny, brak `LookTypeEx` i brak odczytu `AttributeMap` w `PodiumRenderer`)

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30` *(oraz brak obsługi / błąd na TFS/TVP)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Domain/Item.h:30-48` (`PodiumData`: domyślny `direction = 0` North, 3-bitowa maska `show_platform | show_outfit | show_mount`), `Rendering/Tile/PodiumRenderer.cpp:9-78` (nie czyta `generic_attributes`, nie wspiera `LookTypeEx`), `IO/Otbm/OtbmFastItemParser.cpp:150-182` (parsuje wyłącznie 15-bajtowy `OTBM_ATTR_PODIUMOUTFIT=40`), `IO/Otbm/OtbmWriterItems.cpp:129-151,269-271`, `Domain/OtbmVersion.h:65-67` (pomija `PodiumOutfit` na OTBM V5).
  - **Serwery**:
    - `canary-main/src/map/mapcache.cpp:541-634`, `src/world/world_runtime_items.cpp:96-119`, `src/server/network/protocol/protocolgame.cpp:226-249,744-751,846-876,9260-9355,11440-11507`: nie parsuje `40` (crash na V1–V4; por. `P0-03`); stan podium wczytuje z kluczy `AttributeMap (128)` (`"PodiumVisible"`, `"LookType"`, `"LookTypeEx"`, `"LookHead/Body/Legs/Feet/Addons"`, `"LookMount"`, `"LookMountHead/Body/Legs/Feet"`, `"LookDirection"`). Domyślny kierunek to **South (`2`)** (nie North `0`), `PodiumVisible` na sieci to pojedynczy boolean widoczności platformy (`0x00`/`0x01`, domyślnie `0x01`), widoczność outfitu/mounta zależy wyłącznie od niezerowego `LookType`/`LookTypeEx`/`LookMount`, a `LookTypeEx` obsługuje podium potworów/bossów (z remapem Tantugly's Head `35105 → 39003` w `protocolgame.cpp:856-859`).
    - `crystalserver-main/src/map/mapcache.cpp:403-457`, `src/server/network/protocol/protocolgame.cpp:507-514,608-638`: z OTBM nie wczytuje ani `40`, ani `128`; identyczny protokół sieciowy (`PodiumVisible` default `0x01`, `LookDirection` default `2`).
    - `forgottenserver-10.98-main/src/item.cpp:611-616` i `TFS-ZONES-main/src/item.cpp:618-623`: pomijają 15 B (`propStream.skip(15)`). `TVP-main`, `TFS-8.0`, `TFS-8.60`: `ATTR_READ_ERROR`.
- **Scenariusz reprodukcji**: (a) Mapper konfiguruje podium na mapie Canary/Crystal V5 → edytor renderuje outfit/mount/ukrytą platformę, ale zapis usuwa atrybut `40` → serwer renderuje puste podium zwrócone na południe. (b) Mapa Canary z podium zapisanym w `AttributeMap` wyświetla pełny outfit/bossa w grze, a w edytorze jest pusta.
- **Rekomendacja naprawy**: Rozszerzyć `Domain::PodiumData` o `look_type_ex`, ustawić domyślny `direction = 2` (South) dla profilu Canary/Crystal, zsynchronizować klucze `AttributeMap` (`LookType`, `LookTypeEx`, `PodiumVisible`, `LookDirection`, itd.) w `OtbmFastItemParser` i `OtbmWriterItems` dla profilu Canary oraz dodać renderowanie `LookTypeEx` w `PodiumRenderer.cpp`.

---

### `P0-06` — Jednoprzebiegowy parser atrybutów kafelka w Canary/Crystal vs kolejność `opaqueAttributes` i wielokrotne inline `OTBM_ATTR_ITEM` (crash Canary/Crystal + utrata gruntu na round-tripie edytora)

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30` *(P0: crash startu serwera)* oraz **wszystkie 7 serwerów** *(P1: korupcja round-tripu samego edytora przy opaque atrybutach kafelka)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/IO/Otbm/OtbmWriter.cpp:128-176` zapisuje `opaque->opaqueAttributes` (linie `128-136`) **PRZED** inline gruntem `OTBM_ATTR_ITEM` (linie `139-165`), a następnie zapisuje dodatkowe `OTBM_ATTR_ITEM` dla nieznanych inline itemów z `rawInlineBytes` (linie `167-176`). Po stronie odczytu `IO/Otbm/OtbmFastTileParser.cpp:50-62,320-378` przerywa parsowanie atrybutów na pierwszym nieznanym bajcie (`default:` → `pushOpaqueRemainingAttr`), wchłaniając resztę payloadu kafelka do `opaqueAttributes`.
  - **Serwery**: `canary-main/src/io/iomap.cpp:166-196,241-248` i `crystalserver-main/src/io/iomap.cpp:257-291,337-343` **nie mają pętli atrybutów kafelka** — sprawdzają jednokrotnie `if (stream.isProp(OTBM_ATTR_TILE_FLAGS))` oraz jednokrotnie `if (stream.isProp(OTBM_ATTR_ITEM))`, po czym oczekują wyłącznie węzłów dzieci `0xFE` lub `0xFF`. Każdy opaque atrybut przed `OTBM_ATTR_ITEM` lub drugi `OTBM_ATTR_ITEM` pozostawia nieprzeczytane bajty i rzuca `IOMapException("Could not end node.")`.
- **Scenariusz reprodukcji**: (a) Kafelek Canary/Crystal posiada zachowany opaque atrybut kafelka + grunt (lub 2 inline itemy) → zapis → Canary/Crystal przerywa start (`Could not end node.`). (b) Kafelek ma `[OTBM_ATTR_ITEM(ground), UNKNOWN_ATTR(99), 0xAA]` → zapis przestawia na `[99, 0xAA, 9, ground]` → ponowne otwarcie w edytorze wchłania `9, ground` w `opaqueAttributes`, trwale kasując grunt.
- **Rekomendacja naprawy**: W `IO/Otbm/OtbmWriter.cpp:128-176` zawsze zapisywać `opaque->opaqueAttributes` **PO** `OTBM_ATTR_ITEM` (analogicznie do `OtbmWriterItems.cpp:354-359`), na profilu Canary/Crystal emitować co najwyżej jeden `OTBM_ATTR_ITEM` (dodatkowe itemy przenieść jako child `OTBM_ITEM`), a niekompatybilne opaque atrybuty kafelka pominąć z ostrzeżeniem.

---

### `P0-07` — Trzy niezgodne dialekty ID płynów i rozlań (`FluidColorMap.h` obsługuje wyłącznie TFS 8.0–10.98)

- **Dotknięte serwery**: `TVP 7.72`, `Canary 15.25`, `Crystal 15.30` *(zgodne z `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Domain/FluidColorMap.h:10-72` (`serverFluidToSpritePattern`), `Utils/PatternCalculator.h:52-57,86`, `UI/Widgets/Properties/PropertyFormWidgets.cpp:284-315`, `IO/Otbm/OtbmWriterItems.cpp:315-321`. Na sztywno stosuje bitowo pakowane ID OTServ/TFS (`2=BLOOD`, `4=SLIME`, `5=LEMONADE`, `6=MILK`, `7=MANAFLUID`, `8=INK`, `15=WINE`, `19=MUD`, `26=LAVA`, ..., `43=MEAD`) i redukuje kolor do 8 indeksów (`0..7`). Ani `Domain/MapFormatProfile.h`, ani `Domain/ItemDefinitionStore.h` nie przechowują dialektu płynów. Dodatkowo `Services/ClientDataService.cpp:290` wyrzuca definicje płynów `id < 100` obecne w `items.xml` wszystkich 7 serwerów (12 w TVP, 19 w TFS, 20 w Canary/Crystal — np. `id="2"` to `"wine"` w TVP/Canary/Crystal vs `"blood"`/`"lifefluid"` w TFS), co stanowi gotowy sygnał autodetekcji dialektu!
  - **Trzy dialekty serwerów**:
    1. **TFS 8.0 / 8.60 / 10.98 / TFS-ZONES (zgodne)**: bit-packed `0..43`, na sieć idzie `fluidMap[fluid & 7]` (`TFS-8.0/src/const.h:269-316`, `networkmessage.cpp:129`; `TFS-8.60:200-272,120`; `TFS-10.98:219-303,105`; `TFS-ZONES:219-303,111`).
    2. **TVP 7.72 (niezgodne)**: sekwencyjne ID CipSoft `0..12` (`TVP-main/src/const.h:97-112`, `item.cpp:730`, `tools.cpp:47-85` `getLiquidColor`, `networkmessage.cpp:105`): `2=WINE→7 (fiolet)`, `4=MUD→3`, `5=BLOOD→2 (czerwień)`, `6=SLIME→4 (zieleń)`, `7=OIL→3`, `8=URINE→5`, `9=MILK→6`, `10=MANA→7`, `11=LIFE→2`, `12=LEMONADE→5`, `>=13 → 0 (puste)`.
    3. **Canary 15.25 & Crystal 15.30 (niezgodne)**: sekwencyjne ID CipSoft `0..20` (`canary-main/src/utils/utils_definitions.hpp:418-441`, `mapcache.cpp:237,560-562`, `protocolgame.cpp:794-796`; `crystalserver-main/src/utils/utils_definitions.hpp:439-462`, `mapcache.cpp:107-110,422-424`, `protocolgame.cpp:556-558`), wysyłane bez translacji: `0..12` jak TVP + `13=RUM`, `14=FRUIT_JUICE`, `15=COCONUT_MILK`, `16=MEAD`, `17=TEA`, `18=INK` (czarny), `19=CANDY`, `20=CHOCOLATE`. (Na Crystal dodatkowo `item.cpp:329-331` przycina początkowy splash `0 → 1` Water — por. `P1-06`.)
- **Scenariusz reprodukcji**: Namalowanie rozlanej krwi (`subtype=2`) w edytorze wygląda na czerwoną, ale na TVP/Canary/Crystal gracze widzą **fioletowe wino**. Otwarcie mapy TVP/Canary/Crystal z krwią (`5`) renderuje w edytorze **żółtą lemoniadę**, szlam (`6`) jako **białe mleko**, atrament (`18`) jako **czerwień (`18 & 7 = 2`)**, a `19=CANDY` jako **brązowe błoto**.
- **Rekomendacja naprawy**: Wprowadzić `enum class FluidDialect { TfsBitPacked, CipSoft772, CipSoftModern }` w `Domain/FluidColorMap.h` i `Domain/MapFormatProfile.h` (z automatyczną detekcją z `items.xml` `id < 100` oraz typu klienta Protobuf/TVP), sparametryzować `serverFluidToSpritePattern()`, `PatternCalculator.h` i listę wyboru w `PropertyFormWidgets.cpp`.

---

### `P0-08` — Sąsiednie pliki sidecar (`-npc.xml`, `-zones.xml`) lub nieaktualny `zone_file` powodują emisję atrybutów Canary (`23`/`24`) na mapach TFS/TVP (fatalny błąd startu)

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**:
    - `IO/MapFormatDetector.cpp:71-78` awansuje dowolną mapę (nawet `raw_ver=2` z `<spawns>`) do `SplitMonsterNpc`, jeśli w katalogu istnieje przypadkowy plik `<stem>-npc.xml`/`-npcs.xml`/`-spawn-npc.xml`/`-monster.xml`/`-monsters.xml`.
    - `IO/Zones/CanaryZoneCodec.cpp:75-87` awansuje dowolną mapę do `ZoneSystems::kCanary` (`SidecarAutoDetected`), jeśli istnieje `<stem>-zones.xml`/`-zone.xml`.
    - `IO/Otbm/OtbmFastMetaParser.cpp:187-204` i `IO/Otbm/OtbmReaderHeader.cpp:163-174` ustawiają `has_ext_spawn_npc_file`/`has_ext_zone_file = true`, nawet gdy ścieżka była niebezpieczna i została zignorowana.
    - `IO/Otbm/OtbmWriterEntry.cpp:111-127` emituje `OTBM_ATTR_EXT_SPAWN_NPC_FILE (23)` oraz (nawet bez aktywnego kodeka stref, linie `124-127`!) `OTBM_ATTR_EXT_ZONE_FILE (24)`, jeśli `map.getZoneFile()` nie jest puste (np. ustawione przez `Services/Properties/MapPropertyService.cpp:122` lub pozostałe po przełączeniu formatu).
  - **Serwery**: Wszystkie 5 serwerów TFS/TVP przerywają ładowanie błędem `"Unknown header node."` na atrybutach `23` i `24`: `TVP-main/src/iomap.cpp:685-687` (`24` to atrybut itemu `KEYHOLENUMBER`), `TFS-8.0/src/iomap.cpp:211-213`, `TFS-8.60/src/iomap.cpp:205-207`, `forgottenserver-10.98-main/src/iomap.cpp:185-187`, `TFS-ZONES-main/src/iomap.cpp:189-191`.
- **Scenariusz reprodukcji**: Otwórz mapę TFS `world.otbm` (`raw_ver=2`) w katalogu, w którym leży stary `world-npc.xml` lub `world-zones.xml` (albo ustaw pole `zone_file`), i zapisz → serwer TFS/TVP odmawia startu z `"Unknown header node."`.
- **Rekomendacja naprawy**: Nie awansować map z jawnym `OTBM_ATTR_EXT_SPAWN_FILE` wskazującym na zunifikowany `-spawn.xml` ani map OTB/TFS na podstawie samych sąsiednich plików bez zgody użytkownika; ustawiać `has_ext_*` tylko dla poprawnych ścieżek; w `OtbmWriterEntry.cpp:122-127` usunąć gałąź `else if (!map.getZoneFile().empty())` gdy `active_zone_codec == nullptr` i blokować emisję `23`/`24` na profilach TFS/TVP.

---

### `P0-09` — Domki bez żadnych kafelek (`0-tile houses`) zapisywane do `*-house.xml` przerywają `Houses::loadHousesXML()` na WSZYSTKICH 7 serwerach

- **Dotknięte serwery**: **Wszystkie 7 serwerów** (`TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`, `Canary 15.25`, `Crystal 15.30`).
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/HouseXmlWriter.cpp:56-100` serializuje każdy `Domain::House` z `map.getHouses()`, w tym nowo utworzone domki bez pomalowanych kafelek, domki po wymazaniu wszystkich kafelek oraz osierocone wpisy z `IO/HouseXmlReader.cpp:31-35`. `Services/Map/MapCleanupService.cpp:305-328` (`clearInvalidHouses`) również nie usuwa domków 0-kafelkowych.
  - **Serwery**: Wszystkie 7 serwerów tworzą obiekty `House` wyłącznie w `parseTileArea` po napotkaniu `OTBM_HOUSETILE`, a w `loadHousesXML()` zwracają `false` (przerywając ładowanie wszystkich kolejnych domków!), gdy `getHouse(houseId) == nullptr`:
    - `TVP-main/src/house.cpp:649-652`
    - `TFS-1.5-Downgrades-8.0/src/house.cpp:622-625`
    - `TFS-1.5-Downgrades-8.60/src/house.cpp:621-624`
    - `forgottenserver-10.98-main/src/house.cpp:568-571`
    - `TFS-ZONES-main/src/house.cpp:604-607`
    - `canary-main/src/map/house/house.cpp:941-944`
    - `crystalserver-main/src/map/house/house.cpp:990-993`
- **Scenariusz reprodukcji**: Utwórz domek w House Palette (lub wymaż wszystkie kafelki istniejącego domku) i zapisz mapę → każdy z 7 serwerów przerywa `loadHousesXML()` błędem `Unknown house, id = <id>`.
- **Rekomendacja naprawy**: W `IO/HouseXmlWriter.cpp` pomijać domki z faktyczną liczbą kafelek `== 0` (zgłaszając ostrzeżenie w `MapSaveResult::warnings`), a w `MapCleanupService::clearInvalidHouses()` dodać usuwanie domków 0-kafelkowych.

---

### `P0-10` — `SpawnXmlReader` ignoruje i bezpowrotnie usuwa przy zapisie wszystkie bloki `<tvpspawn>` (TVP 7.72) oraz `<monsters>` (TFS 8.0–10.98)

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/SpawnXmlReader.cpp:454-466` parsuje wyłącznie elementy `<spawn>` pod `<spawns>` (ignorując `<tvpspawn>`), a `parseCreatureEntry` (`IO/SpawnXmlReader.cpp:192-201`) rozpoznaje wyłącznie `<monster>`/`<npc>` wewnątrz `<spawn>` (ignorując `<monsters>`).
  - **Serwery**:
    - `TVP-main/src/spawn.cpp:62-113` oraz `TVP-main/data/world/map-spawn.xml:3-9952`: **wszystkie 9 951 spawnów** na mapie TVP używa formatu `<tvpspawn centerx=.. centery=.. centerz=.. monstername/npcname=.. spawntime=.. amount=.. radius=.. />`.
    - `TFS-8.0/src/spawn.cpp:83-149`, `TFS-8.60/src/spawn.cpp:83-149`, `forgottenserver-10.98-main/src/spawn.cpp:62-136`, `TFS-ZONES-main/src/spawn.cpp:67-136`: wszystkie 4 serwery TFS obsługują bloki losowania `<monsters x=.. y=.. spawntime=..><monster name=.. chance=../></monsters>`.
- **Scenariusz reprodukcji**: Otwórz `TVP-main/data/world/map.otbm` (wczytuje się **0 z 9 951** spawnów) lub mapę TFS z blokami `<monsters>` i zapisz → plik `*-spawn.xml` zostaje nadpisany z trwałym usunięciem wszystkich tych spawnów.
- **Rekomendacja naprawy**: Rozszerzyć `SpawnXmlReader` / `SpawnXmlWriter` (oraz model `Domain::Spawn` / `OpaqueXmlNodes`) o pełne wsparcie lub co najmniej bezstratny round-trip dla `<tvpspawn>` oraz `<monsters><monster chance="..."/></monsters>`.

---

### `P0-11` — `spawntime < 10` s dopuszczany i zapisywany przez edytor jest odrzucany przez wszystkie 5 serwerów TFS/TVP

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98` *(Canary i Crystal akceptują `>= 1s`: `canary:spawn_monster.cpp:26,387-389`, `crystal:spawn_monster.cpp:35,452-454`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Core/Config.h:100` (`MIN_SPAWN_TIME = 1`), `IO/SpawnXmlReader.cpp:146`, `IO/SpawnXmlWriter.cpp:57` (`std::max<int32_t>(1, spawnTime)`), `Services/Map/SpawnValidatorService.cpp:345-348`.
  - **Serwery**: Wszystkie 5 serwerów TFS/TVP wymuszają `MINSPAWN_INTERVAL = 10 * 1000` (10 s) i całkowicie pomijają `addMonster()` dla `interval < 10000`:
    - `TVP-main/src/spawn.cpp:20,135-143`
    - `TFS-1.5-Downgrades-8.0/src/spawn.cpp:36,90-93,174-180`
    - `TFS-1.5-Downgrades-8.60/src/spawn.cpp:36,90-93,174-180`
    - `forgottenserver-10.98-main/src/spawn.cpp:20,69-72,153-159`
    - `TFS-ZONES-main/src/spawn.cpp:20,74-77,158-164`
- **Scenariusz reprodukcji**: Postaw potwora z `spawntime=5` na mapie TFS/TVP i zapisz → serwer loguje `spawntime can not be less than 10 seconds` i nigdy nie spawnuje tego potwora.
- **Rekomendacja naprawy**: Uzależnić minimalny czas spawnu w `SpawnValidatorService`, UI oraz ostrzeżeniach zapisu od profilu serwera (`10s` dla TFS/TVP, `1s` dla Canary/Crystal).

---

### `P0-12` — `ItemDefinitionResolver::applyDatFragment()` bezwarunkowo OR-uje flagi gameplayowe i sieciowe z `Tibia.dat` na itemy OTB

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98` *(wszystkie 5 serwerów OTB)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/Services/ItemDefinitionResolver.cpp:290-334,548-561` — nawet gdy `datOwnsClassification == false` (tryb OTB), `enableFlag()` bezwarunkowo wykonuje bitowy OR z `Tibia.dat` dla flag: `Unpassable`, `BlockMissiles`, `BlockPathfinder`, `Pickupable`, `Stackable` (`305`), `Useable`, `CanReadText`, `CanWriteText`, `WriteOnce`, `IsHangable`, `HookEast`/`HookSouth`, `Rotatable`, `HasElevation`, `IgnoreLook`, `FullTile`, `ClientCharges` (`320`), `ForceUse`, `AlwaysOnBottom` (`324`), `OnTop` (`325`), `FloorChange`, `Decays`. Dodatkowo linie `290-298` nadpisują `always_on_top_order` z DAT zawsze, gdy OTB ma `top_order == 0`.
  - **Serwery**: Żaden z 5 serwerów OTB nie czyta `Tibia.dat` — jedynym źródłem prawdy dla `stackable`, `alwaysOnTop`, `alwaysOnTopOrder`, `charges`, kolizji i podnoszenia są `items.otb` + `items.xml` (`TVP:items.cpp:324-447`, `TFS-8.0:380-496`, `TFS-8.60:380-500`, `TFS-10.98:414-540`, `TFS-ZONES:370-496`).
- **Scenariusz reprodukcji**: Customowy item OTB współdzielący `clientId` ze stackowalnym lub borderowym sprite'em (ale mający `FLAG_STACKABLE=0` lub `FLAG_ALWAYSONTOP=0` w `items.otb`) dostaje wymuszone `Stackable=true` / `AlwaysOnBottom=true` / `ClientCharges=true` z `Tibia.dat`. Skutki:
  1. `Stackable`: edytor emituje/oczekuje bajtu licznika (OTBM V1 inline byte / `OTBM_ATTR_COUNT`), co desynchronizuje parser kafelka (`IO/Otbm/OtbmWriterItems.cpp:315-321`, `OtbmFastItemParser.cpp:212-219`).
  2. `AlwaysOnBottom`/`OnTop`: edytor sortuje item do prefiksu `topItems` (FIFO) lub order-3, podczas gdy serwer OTB umieszcza go w `downItems` (LIFO, poniżej potworów).
  3. `ClientCharges`: `OtbmWriterItems.cpp:198-203` emituje 16-bitowy `OTBM_ATTR_CHARGES (22)` zamiast 8-bitowego `OTBM_ATTR_COUNT (15)` i zmienia limit w `PropertyCapabilityResolver.cpp:108,118`.
- **Rekomendacja naprawy**: W `ItemDefinitionResolver::applyDatFragment()` dla `datOwnsClassification == false` kopiować z `Tibia.dat` **wyłącznie** pola wizualne/klientowe (`sprite_ids`, wymiary, animacja, `draw_offset`, `elevation`, `DontHide`, `Translucent`, `LyingObject`, `NoMoveAnimation`, `TopEffect`, `LensHelp`, ewentualnie `light` dla podglądu klienta — por. `P1-30`), nigdy nie nadpisując ani nie OR-ując flag gameplayowych/wire OTB (`Stackable`, `AlwaysOnBottom`, `OnTop`, `always_on_top_order`, `ClientCharges`, `Unpassable`, `Pickupable`, itp.).

---

### `P0-13` — `ItemXmlReader` całkowicie ignoruje `key="movable"` / `key="moveable"` (błędne usuwanie na `HOUSETILE` i błędne renderowanie ścian)

- **Dotknięte serwery**: **Wszystkie 7 serwerów**.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/IO/ItemXmlReader.cpp:173-204` (`applyBooleanAttribute`) pomija oba klucze; `IO/Loader/SourceFragments.h:199-240` (`XmlItemFragment`) nie ma pola nadpisania `moveable`.
  - **Konsekwencje w edytorze**:
    - `Brushes/Types/HouseBrush.cpp:71-78` przy włączonym `getHouseBrushRemoveItems()` kasuje itemy z `type->isMoveable() == true` — w efekcie edytor **usuwa** itemy, które serwer zachowuje jako nieruchome, i **zostawia** itemy z XML `movable="1"`, które serwery wyrzucają z `HOUSETILE`.
    - `Domain/ItemType.h:415-427` uzależnia `isBlockingGround()` i `isWall()` od `!hasFlag(ItemFlag::Moveable)`, co przekłamuje 50% przezroczystość w `GroundRenderer.cpp:73-76` i obrys ścian w `WallOutlineRenderer.cpp:70-76,184-215`.
  - **Serwery**: Wszystkie 7 serwerów parsują `movable`/`moveable` (`TVP:items.cpp:28-29,599`, `TFS-8.0:44-45`, `TFS-8.60:45-46`, `TFS-10.98:694`, `TFS-ZONES:28-29,648`, `canary/item_parse.cpp:193-196`, `crystal/item_parse.cpp:197-200`).
  - **Dowód na realnych danych**: `21518` (reward container w TFS 10.98/ZONES, OTB `MOVEABLE=1` → XML `moveable="0"`), oraz w Canary/Crystal `4285` (pile of bones, `items.xml:13443`), `19202` (reward container, `:39253`), `23721` (gold pouch, `:47052`), `29432` (hireling lamp, `:55730`) — wszystkie mają `unmove=false` w `appearances.dat` nadpisane przez XML `movable="0"`.
- **Scenariusz reprodukcji**: Malowanie pędzlem `HouseBrush` (z opcją usuwania przedmiotów ruchomych) po pokoju zawierającym `19202` lub `29432` na Canary/Crystal albo `21518` na TFS 10.98 usuwa te nieruchome obiekty; ponadto kontrole ruchomości na `HOUSETILE` dają fałszywy wynik.
- **Rekomendacja naprawy**: Dodać `std::optional<bool> is_moveable;` do `IO::XmlItemFragment`, sparsować `key == "movable" || key == "moveable"` w `ItemXmlReader.cpp:173-204` i zastosować `setFlag(item, ItemFlag::Moveable, *xml.is_moveable)` w `ItemDefinitionResolver::mergeXmlOverride()`.

---

### `P0-14` — Ciche usuwanie przedmiotów na `HOUSETILE` przez serwery (itemy ruchome na 6/7 serwerów; łóżka i śmietniki na Canary/Crystal) bez ostrzeżenia ani sygnalizacji w edytorze

- **Dotknięte serwery**: `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`, `Canary 15.25`, `Crystal 15.30` *(tylko `TVP-main/src/iomap.cpp:867-943` zachowuje ruchome itemy na `HOUSETILE`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Rendering/Map/TileRenderer.cpp`, `TileRendererDiagonal.cpp`, `GroundRenderer.cpp` renderują wszystkie przedmioty na `HOUSETILE` identycznie jak na zwykłym kafelku, bez żadnego ostrzeżenia w walidatorze czy overlayu.
  - **Serwery**:
    - *Itemy ruchome na `HOUSETILE`*: ostrzeżenie w logu i **usunięcie** na 6/7 serwerów (`TFS-8.0/src/iomap.cpp:313-315,368-370`, `TFS-8.60:307-309,362-364`, `TFS-10.98:286-288,341-343`, `TFS-ZONES:306-308,361-363`, `canary-main/src/io/iomap.cpp:186-190,214-218`, `crystalserver-main/src/io/iomap.cpp:281-285,311-315`).
    - *Łóżka i śmietniki (`isBed() || isTrashHolder()`) na `HOUSETILE`*: **ciche usunięcie BEZ żadnego logu** w `canary-main/src/io/iomap.cpp:185,212` i `crystalserver-main/src/io/iomap.cpp:276,309` (dodatkowa niespójność serwerów: inline `OTBM_ATTR_ITEM` sprawdza tylko `!iType.isBed()`, a child `OTBM_ITEM` odrzuca `isBed() || isTrashHolder()`).
- **Scenariusz reprodukcji**: Mapper mebluje domek łóżkami, koszami na śmieci, krzesłami i dekoracjami → edytor wyświetla w pełni umeblowany dom, a Canary/Crystal uruchamiają się z pustą podłogą (TFS wyrzuca wszystkie ruchome przedmioty).
- **Rekomendacja naprawy**: Dodać opcjonalną regułę walidacji mapy / overlay ostrzegawczy (oraz ostrzeżenie przy zapisie) dla przedmiotów ruchomych na `HOUSETILE` (TFS/Canary/Crystal) oraz łóżek/śmietników (Canary/Crystal), w oparciu o naprawioną flagę `Moveable` z `P0-13`.

---

### `P0-15` — `ITEM_GROUP_DEPRECATED` (734 itemów OTB) renderuje się poprawnie w edytorze bez znacznika błędu, a przerywa ładowanie mapy na WSZYSTKICH 5 serwerach OTB

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98` *(w `items.otb` TFS 8.60, TFS 10.98 i TFS-ZONES znajduje się po **734** takich itemów)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/OtbReader.cpp:27,355` ładuje wszystkie wpisy grupy 14 (`ItemGroup::Deprecated`) do `ItemDefinitionStore`. Choć palety i wyszukiwarka je odfiltrowują (`UI/Helpers/AllItemsModel.cpp:134`, `Services/Search/ItemCatalogService.cpp:408`), `Domain/ItemType.h:399` (`isValidForRendering()`) sprawdza wyłącznie `client_id > 0 && !sprite_ids.empty()`, a żaden z rendererów (`GroundRenderer.cpp:41-52`, `ItemRenderer.h:204-220`, `TileRenderer.cpp:336-355`, `TileRendererDiagonal.cpp:303-330`, `IngamePreviewTilePass.cpp:230`) nie sprawdza `ItemGroup::Deprecated`.
  - **Serwery**: Wszystkie 5 serwerów OTB zwracają `nullptr` z `Item::CreateItem()` dla `ITEM_GROUP_DEPRECATED` (`TVP-main/src/item.cpp:32-34`, `TFS-8.0/src/item.cpp:45-47`, `TFS-8.60/src/item.cpp:45-47`, `forgottenserver-10.98-main/src/item.cpp:28-30`, `TFS-ZONES-main/src/item.cpp:29-31`), co powoduje natychmiastowe **przerwanie ładowania całej mapy** w `IOMap::parseTileArea()`.
- **Scenariusz reprodukcji**: Mapa zawiera item z grupy `ITEM_GROUP_DEPRECATED` (np. przeniesiony ze starszej wersji OTB) → edytor wyświetla go czysto bez żadnego błędu i zapisuje do `.otbm` → serwer OTB nie wstaje (błąd tworzenia itemu).
- **Rekomendacja naprawy**: Oznaczać `ItemGroup::Deprecated` wyraźnym wizualnym wskaźnikiem nieprawidłowego itemu w rendererze (jak nieznane ID), raportować w ostrzeżeniach ładowania/zapisu oraz uwzględnić w `MapCleanupService` („Remove Invalid/Deprecated Items”).

---

### `P0-16` — Utrata `market.trade_as_object_id` → `ItemType::wareId` w trybie Protobuf (i DAT-only)

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/Protobuf/AppearancesFlagsCodec.cpp:113` poprawnie dekoduje pole 2 (`tradeAsObjectId`), a `IO/Protobuf/ProtobufToDatConverter.cpp:226` zapisuje je do `item.trade_as`. Jednak `Services/ItemDefinitionResolver.cpp:337-344` kopiuje wyłącznie `market_category` i `market_name`, całkowicie pomijając `item.wareId = dat.trade_as`.
  - **Serwery**: `canary-main/src/items/items.cpp:233` i `crystalserver-main/src/items/items.cpp:230` przypisują `iType.wareId = object.flags().has_market() ? static_cast<uint16_t>(object.flags().market().trade_as_object_id()) : 0`.
  - **Dowód na realnych danych**: **4 992** itemy w `canary-main/data/items/appearances.dat` i **5 095** w `crystalserver-main/data/items/appearances.dat` (np. `3079` boots of haste, `2873` bucket, `3503` parcel) mają w edytorze `wareId == 0`.
- **Scenariusz reprodukcji**: Inspektor właściwości, katalog itemów lub narzędzia operujące na `wareId` w trybie Protobuf widzą `wareId = 0` dla wszystkich ~5 000 towarów rynkowych.
- **Rekomendacja naprawy**: W `Services/ItemDefinitionResolver.cpp:337-344` dodać: `if (dat.trade_as > 0 && (datOwnsClassification || item.wareId == 0)) { item.wareId = dat.trade_as; }`.

---

### `P0-17` — Nagłówek OTBM v5 z `items_major = 0, items_minor = 0` akceptowany przez edytor, lecz odrzucany przez Canary

- **Dotknięte serwery**: `Canary 15.25` *(Crystal 15.30 akceptuje `0.0`, ponieważ `crystalserver-main/src/io/iomap.cpp:146-151` usunął warunek `majorVersionItems < 3`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/Application/MapOperationCreateAndSec.cpp:405-410` w `checkMapCompatibility()` jawnie dopuszcza `(map_items_major == 0 && map_items_minor == 0)` dla map Protobuf OTBM v5 (obok `4.4`). Dodatkowo `ImguiMapEditor/clients_templates.toml` kończy się na `15.25` (brak szablonu `15.30` dla Crystal Server).
  - **Serwer**: `canary-main/src/io/iomap.cpp:73-75` rzuca `IOMapException("This map need to be upgraded by using the latest map editor version to be able to load correctly.")` dla każdego `majorVersionItems < 3`.
- **Scenariusz reprodukcji**: Utworzenie lub zapisanie mapy Protobuf OTBM v5 z nagłówkiem `items = 0.0` przechodzi weryfikację zgodności w edytorze i ładuje się na Crystal, ale natychmiast przerywa start Canary.
- **Rekomendacja naprawy**: Przy tworzeniu i zapisie map Protobuf dla Canary zawsze gwarantować nagłówek `items_major >= 3` (domyślnie `4.4` z szablonu klienta lub `3.62` dla map `ver=2`), a w `checkMapCompatibility` ostrzegać użytkownika, jeśli otwierana mapa `0.0` ma być uruchamiana na Canary.

---

### `P0-18` — Limit 10 obiektów na kafelek (`MAX_STACKPOS = 10`) w `ProtocolGame::GetTileDescription` na WSZYSTKICH 7 serwerach vs nieograniczone renderowanie i elewacja w edytorze

- **Dotknięte serwery**: **Wszystkie 7 serwerów**.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Rendering/Map/TileRenderer.cpp`, `TileRendererDiagonal.cpp`, `ItemRenderer.h` rysują dowolną liczbę obiektów na kafelku i sumują elewację ze wszystkich (do limitu 24 px).
  - **Serwery**: Wszystkie 7 serwerów obcina `GetTileDescription` przy **10 rzeczach** (`MAX_STACKPOS = 10` w `forgottenserver-10.98-main/src/game.h:63`):
    - `TVP-main/src/protocolgame.cpp:705-752` (przerywa `topItems` przy 10, zwraca przy 10 w `creatures` i `downItems`).
    - `TFS-8.0/src/protocolgame.cpp:608-657`, `TFS-8.60:560-608`, `TFS-10.98:559-608`, `TFS-ZONES:585-633` (przerywa `topItems` przy 10, wysyła wszystkie stworzenia inkrementując `count`, wysyła `downItems` tylko dopóki `count < 10`).
    - `canary-main/src/server/network/protocol/protocolgame.cpp:2214-2290` i `crystalserver-main/src/server/network/protocol/protocolgame.cpp:1711-1785` (rezerwują 10. slot dla lokalnego gracza przy `count == 9` na jego kafelku i kończą przy `count == 10` dla `topItems`, `creatures` i `downItems`).
- **Scenariusz reprodukcji**: Na gęsto udekorowanym kafelku (1 grunt + 3 bordery/ściany + 8 zwykłych itemów = 12 obiektów) edytor rysuje wszystko z pełnym podniesieniem. Ponieważ serwery przechowują `downItems` w kolejności LIFO (`[góra..dół]`), `GetTileDescription` obcina **2 dolne przedmioty** (i ich elewację); przy 1 gruncie + 9 `topItems` **wszystkie zwykłe przedmioty (a na TVP/Canary/Crystal nawet potwory!) znikają w grze**.
- **Rekomendacja naprawy**: Zastosować limit 10 obiektów w `IngamePreviewTilePass` (tryb wiernego podglądu klienta) oraz dodać opcjonalny wskaźnik/ostrzeżenie walidatora dla kafelków przekraczających 10 obiektów (`ground + items + creature > 10`).

---

## 4. Zweryfikowane rozbieżności — P1 (Istotna niezgodność parzystości)

### `P1-01` — Odwrócona kolejność itemów o tym samym `alwaysOnTopOrder` na `forgottenserver-10.98-main` (`>=` LIFO) oraz odwrócenie `downItems` w Canary `GetCipsoft860TileDescription`

- **Dotknięte serwery**: `TFS 10.98` (`forgottenserver-10.98-main`), `Canary 15.25` *(wyłącznie profil `Cipsoft860*`; edytor jest w pełni zgodny z 6 pozostałymi serwerami i standardowym protokołem Canary)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Domain/Tile.cpp:319-331` (ostre `<` → FIFO w obrębie jednego `alwaysOnTopOrder`), `Brushes/Types/WallDecorationBrush.cpp:87`, `IO/Otbm/OtbmWriter.cpp:178-193`.
  - **Serwery**: 6 serwerów używa ostrego `>` (FIFO): `TVP:tile.cpp:1538`, `TFS-8.0:1441`, `TFS-8.60:1425`, `TFS-ZONES:1447`, `canary:items/tile.cpp:1799`, `crystal:items/tile.cpp:1700`. **Wyjątek**: `forgottenserver-10.98-main/src/tile.cpp:1381` używa **`>=`** (wbrew własnemu runtime `addThing` z `<` w `tile.cpp:846`), ładując równe `alwaysOnTopOrder` LIFO. Ponadto `canary-main/src/server/network/protocol/protocolgame.cpp:2144,2206-2211` (`GetCipsoft860TileDescription`) wysyła `downItems` przez `const_reverse_iterator`.
- **Scenariusz reprodukcji**: Ściana + dekoracja (obie order 2) lub dwa nachodzące bordery (order 1) wyglądają dobrze w edytorze i na 6 serwerach, ale na `forgottenserver-10.98-main` ściana zasłania swoją dekorację, a niższy border przykrywa wyższy. Na Canary z profilem CipSoft 8.60 stos zwykłych przedmiotów jest odwrócony.
- **Rekomendacja naprawy**: **Nie zmieniać** domyślnego porządku zapisu (zepsułoby to 6 serwerów); zamiast tego dodać flagę quirk profilu serwera (`Tfs1098LifoTopItems`) wpływającą wyłącznie na ostrzeżenia/Ingame Preview dla `forgottenserver-10.98-main`.

---

### `P1-02` — `Tile::addBorderItem()` odwraca `zOrder` dla borderów `isOnTop()` (`alwaysOnTopOrder == 3`)

- **Dotknięte serwery**: Wszystkie 7 serwerów *(na 6 serwerach FIFO błąd jest bezpośrednio widoczny w grze; na `forgottenserver-10.98-main` przypadek `P1-01` przypadkowo odwraca go z powrotem)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Brushes/Types/GroundBorderUpdater.cpp:471-472` sortuje klastry rosnąco `[low, high]`, a linia `562-564` iteruje **od końca** (`rbegin()..rend()`, wywołując `addBorderItem(high)` potem `addBorderItem(low)`), polegając na wstawianiu na początek w `Domain/Tile.cpp:349-362`. Jednak dla borderów `isOnTop()` (order 3) `Domain/Tile.cpp:344-348` wykonuje `items_.push_back`, zapisując `[..., high, low]`.
  - **Render i zapis**: `TileRenderer.cpp:298-300,336-355`, `TileRendererDiagonal.cpp:205-206,303-330`, `IngamePreviewTilePass.cpp:232-233,318-323` i `OtbmWriter.cpp:178-193` przetwarzają listę w przód → `low` przykrywa `high`.
- **Scenariusz reprodukcji**: Dwa bordery z flagą `isOnTop()` o `zOrder=10` i `zOrder=20` po autoborderze rysują się w kolejności `low` nad `high` zarówno w edytorze, jak i na 6 serwerach.
- **Rekomendacja naprawy**: W `Domain/Tile.cpp:344-348` wstawiać bordery `isOnTop()` przed istniejące elementy order 3 (analogicznie do gałęzi `isOnBottom()` z wstawianiem na początek warstwy), aby odwrócona pętla `GroundBorderUpdater` dawała porządek `[low, high]`.

---

### `P1-03` — `TileActionService` (Browse Tile) łamie kolejność `alwaysOnTopOrder` 1 przed 2, a główny canvas nie partycjonuje order 1 vs 2 przy rysowaniu

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor (przyczyna źródłowa)**: `Services/Properties/TileActionService.cpp:145-200,359,393` (`planTileStackSwap`/`applyTileStackSwap` → `Tile::swapItems`, `planTileStackMove`/`applyTileStackMove` → `removeItem`+`insertItem`) nie wykonują żadnych sprawdzeń `getItemStackTier()` ani `alwaysOnTopOrder` (w przeciwieństwie do `ReplaceTileHelpers.h:21-29,126-152`, który poprawnie sortuje stabilnie `order 1 < order 2 < common < onTop`).
  - **Edytor (render)**: Główny canvas (`Rendering/Tile/ItemRenderer.h:296-304`, `Rendering/Map/TileRendererDiagonal.cpp:234-243`) rysuje wszystkie `isOnBottom()` w surowej kolejności `Tile::items_`. `IngamePreviewTilePass.cpp:270-279,465-478` wydziela w Stage 1 tylko płaskie jednokafelkowe bordery order 1 (wielokafelkowe i na niepłaskim gruncie również pozostają w `bottom_items_`).
  - **Serwery**: Wszystkie 7 serwerów sortują `alwaysOnTopOrder` `1 < 2 < 3` w `Tile::internalAddThing()`.
- **Scenariusz reprodukcji**: Zamiana `[Border(order 1), Wall(order 2)]` w Browse Tile tworzy `Tile::items_ = [Wall(2), Border(1)]`: główny canvas rysuje border NA ścianie, Ingame Preview rysuje ścianę NA borderze, a każdy serwer po załadowaniu OTBM przywraca `[Border(1), Wall(2)]`.
- **Rekomendacja naprawy**: (1) W `TileActionService.cpp` ograniczyć swap/move wyłącznie do elementów tego samego `ItemStackTier` (z czytelnym blokowaniem/komunikatem w UI). (2) W `ItemRenderer.h` i `TileRendererDiagonal.cpp` (oraz `IngamePreviewTilePass.cpp`) rysować `always_on_top_order == 1` przed `2` niezależnie od kolejności w `Tile::items_`.

---

### `P1-04` — Wiele kafelek gruntu na jednym kafelku (`[G1, G2]`): 4-kierunkowa rozbieżność semantyki

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/Otbm/OtbmTileItemPlacement.h:31-67` i `IO/Otbm/OtbmFastTileParser.cpp:21-49` umieszczają `G1` w `tile.ground_`, a drugie `G2` (niepasujące do `border_base_ground_id`) w `tile.items_`. Edytor rysuje oba (`G1` przez `GroundRenderer`, `G2` jako **Common item** w `ItemRenderer.h:307-314`, a w `IngamePreviewTilePass.cpp:230-265` wręcz PONAD borderami i ścianami!) i zapisuje oba (`OTBM_ATTR_ITEM(G1)` + `OTBM_ITEM(G2)`).
  - **Serwery (4 różne zachowania)**:
    1. **OTB non-house (kolejne grunty, `tile == nullptr`)**: `delete ground_item; ground_item = item;` → **wygrywa ostatni (`G2`)** (`TVP:iomap.cpp:884-885,934-935`, `TFS-8.0:326,381`, `TFS-8.60:320,375`, `TFS-10.98:299,354`, `TFS-ZONES:319,374`).
    2. **OTB `OTBM_HOUSETILE` lub przeplatane `[G1, X, G2]` (`tile != nullptr`)**: `tile->internalAddThing(G2)` sprawdza `if (!ground)` → `false` → **`G2` jest cicho odrzucane z wyciekiem pamięci (wygrywa pierwszy `G1`)** (`TVP:tile.cpp:1522-1528`, `TFS-8.0:1425-1431`, `TFS-8.60:1409-1415`, `TFS-10.98:1365-1371`, `TFS-ZONES:1431-1437`).
    3. **Canary / Crystal**: bezwarunkowo `tile.ground = cachedItem` (`canary:iomap.cpp:191,220`, `crystal:iomap.cpp:286,316`) → **zawsze wygrywa ostatni (`G2`)**, rysowany POD borderami.
- **Scenariusz reprodukcji**: Kafelek z dwoma itemami gruntu renderuje w edytorze `G2` na wierzchu borderów/ścian, podczas gdy żaden serwer nie utrzymuje dwóch gruntów (serwer pokazuje wyłącznie `G1` albo wyłącznie `G2` pod borderami).
- **Rekomendacja naprawy**: Zastępować `tile.ground_` zgodnie z polityką serwera (lub ostrzegać przy ładowaniu i oferować naprawę w `MapCleanupService`), zamiast przesuwać nadmiarowe itemy typu `Ground` do `tile.items_`.

---

### `P1-05` — Cicha korupcja pustych pojemników na płyny i rozlań bez `OTBM_ATTR_COUNT`: zamiana pustego (`0`) w wodę (`1`)

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/Otbm/OtbmFastItemParser.cpp:204`, `IO/Otbm/OtbmFastTileParser.cpp:83` (`uint16_t subtype = 1;`) i `Domain/Item.h:95` inicjalizują `count = 1` także dla `isFluidContainer() || isSplash()` pozbawionych `OTBM_ATTR_COUNT` (w przeciwieństwie do `Services/ItemFactory.cpp:35`, który poprawnie ustawia `LIQUID_NONE = 0`). Następnie `IO/Otbm/OtbmWriterItems.cpp:318-321` bezwarunkowo zapisuje `OTBM_ATTR_COUNT = 1`.
  - **Serwery**: Wszystkie 7 serwerów przechowują `FLUIDTYPE` osobno od `count` i domyślnie przyjmują `0` (`FLUID_NONE`, pusty), gdy brak `OTBM_ATTR_COUNT` (`TVP:item.h:143-144,927`, `TFS-8.0:180-183,1049`, `TFS-10.98:160-163,1046`, `canary:mapcache.cpp:256-258`, `crystal:mapcache.cpp:109-111`).
- **Scenariusz reprodukcji**: Wczytanie i zapisanie mapy zawierającej pustą fiolkę/kubek (`OTBM_ITEM` bez `OTBM_ATTR_COUNT`) sprawia, że edytor wyświetla ją z niebieską wodą i zapisuje `OTBM_ATTR_COUNT = 1` — wszystkie 7 serwerów od tej chwili ładują fiolkę wypełnioną wodą.
- **Rekomendacja naprawy**: W `OtbmFastItemParser.cpp:204` oraz `OtbmFastTileParser.cpp:83` ustawiać domyślne `subtype = 0` (`LIQUID_NONE`), gdy `type && (type->isFluidContainer() || type->isSplash())` i brak `OTBM_ATTR_COUNT`.

---

### `P1-06` — OTBM V1 (`raw = 0`) inline count desynchronizuje TFS 8.0 / Canary / Crystal; Crystal przycina splash `0 → 1`; ucinanie `charges > 255` dla `< 8.20`

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `Canary 15.25`, `Crystal 15.30`.
- **Zweryfikowane dowody (`path:line`)**:
  - **V1 inline count**: Edytor poprawnie zgodnie ze specyfikacją V1 czyta/pisze 1-bajtowy inline count (`IO/Otbm/OtbmFastItemParser.cpp:212-219`, `OtbmFastTileParser.cpp:84-100`, `OtbmWriterItems.cpp:315-317`; potwierdzone w offline `canary:world_snapshot.cpp:515-517`). Jednak **żaden** z 7 żywych loaderów nie obsługuje go poprawnie: TVP / TFS 8.60 / TFS 10.98 / TFS-ZONES odrzucają `version == 0`, natomiast `TFS-8.0/src/iomap.cpp:87-96` + `item.cpp:104-109`, `canary-main/src/io/iomap.cpp:62-70,181-225` oraz `crystalserver-main/src/io/iomap.cpp:140-147,273-320` akceptują `version == 0` w nagłówku, ale **nie czytają** inline bajtu `u8` → desynchronizacja strumienia. Jednocześnie `clients_templates.toml:14-164` (`7.4`–`7.92`) i `OtbmWriter.h:68` domyślnie wybierają V1 (`raw = 0`)!
  - **Crystal splash `0 → 1`**: `crystalserver-main/src/items/item.cpp:329-331` przycina konstruktor splasha do `[FLUID_WATER=1, FLUID_INK=18]`, a `mapcache.cpp:108-110` pomija `setSubType` dla `charges == 0` → splash `0` staje się niebieską wodą.
  - **Charges / Runes `< 8.20`**: `IO/Otbm/OtbmWriterItems.cpp:173-219` odrzuca `charges > 255` (`omitted_legacy_charges`) dla wersji `< 8.20` non-V5, mimo że zarówno `TVP-main/src/item.cpp:797-805`, jak i `TFS-8.0/src/item.cpp:444-452` obsługują 16-bitowy `ATTR_CHARGES (22)`. Dodatkowo w `TFS-8.0/src/item.cpp:366-367` `setSubType()` zapisuje `CHARGES` tylko gdy `it.charges != 0` (w przeciwieństwie do `TVP:item.cpp:396`, które sprawdza `it.charges != 0 || it.isRune()`).
- **Scenariusz reprodukcji**: Nowa mapa 7.70 zapisana domyślnie jako V1 z jakimkolwiek stackable/fluid/splash zawiesza/psuje odczyt w TFS 8.0/Canary/Crystal (i jest odrzucana przez TVP). Runa z `charges = 300` na mapie TVP/TFS 8.0 traci ładunki przy zapisie.
- **Rekomendacja naprawy**: Zmienić domyślny `otbmVersion` dla `7.6`–`7.92` w `clients_templates.toml` i `OtbmWriter.h` na `V3` (`raw = 2`, zgodny z TVP/TFS 8.0) z ostrzeżeniem przy jawnym wyborze V1; w `OtbmWriterItems.cpp:173-175` włączyć `supports_charges` także dla TVP/TFS 8.0 (gdy `version >= V2`).

---

### `P1-07` — `OtbmFastReader::read()` nie wypełnia `ChunkedMap::MapVersion` (`items_major`/`items_minor`/`client_version`), a `supports_charges` pomija `4.4`

- **Dotknięte serwery**: `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`, `Canary 15.25`, `Crystal 15.30`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/Otbm/OtbmFastReader.cpp:154-160,380-383` wypełnia `result.version.client_version_major/minor`, ale na obiekcie `ChunkedMap` ustawia tylko `profile.otbm_version`, zostawiając `map.version_.items_major_version == 0`, `items_minor_version == 0`, `client_version == 0` (kopiuje je dopiero GUI `Application/MapLoadingService.cpp:160-167,276-281`). Ponadto `IO/Otbm/OtbmWriterItems.cpp:173-175` sprawdza `items_minor_version >= 10 || client_version >= 820`, pomijając `items_major_version >= 4` (Crystal `4.4` ma `minor == 4 < 10`).
  - **Serwery**: TFS 8.0 wymaga `minor >= 3` (`iomap.cpp:110`); TFS 8.60/10.98/ZONES wymagają `major >= 3 && minor >= 8`; Canary wymaga `major >= 3` (`iomap.cpp:73`).
- **Scenariusz reprodukcji**: Bezpośredni cykl `OtbmReader::read()` → `OtbmWriter::write()` / `MapSavingService::save()` zapisuje nagłówek `items = 0.0` (odrzucany przez 5 serwerów) i ustawia `supports_charges = false`, emitując `RuneCharges (12)` zamiast `Charges (22)` (crash Canary/Crystal). Dla map `4.4` zapisanych jako `V3`/`V4` z `client_version == 0` efekt jest taki sam.
- **Rekomendacja naprawy**: W `OtbmFastReader.cpp:154-160` ustawiać `map.setVersion(...)` bezpośrednio podczas odczytu; w `OtbmWriterItems.cpp:173-175` uwzględnić `items_major_version >= 4` w `supports_charges`.

---

### `P1-08` — Utrata przepełnionych atrybutów `AttributeMap` (`aid`/`uid`/`tier`/`charges`) na drugim zapisie OTBM V4

- **Dotknięte serwery**: `Canary 15.25`, `TFS 10.98`, `TFS-ZONES 10.98` *(każdy workflow OTBM V4)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/Otbm/OtbmFastItemParser.cpp:118-131` przy przepełnieniu (np. `"aid" = 70000`, `"tier" = 300`) zostawia pole natywne na `0` i loguje `preserving full value in generic_attributes`. Przy zapisie `IO/Otbm/OtbmWriterItems.cpp:27-39,65-68` `resolvePreservedInt32` wymaga `static_cast<NarrowT>(*v) == typed_val` (`4464 == 0` → `false`), więc zwraca `std::nullopt`, a pętla `buildAttributeMapEntries` (linie `65-68`) bezwarunkowo pomija klucze `"aid"`, `"uid"`, `"tier"`, `"charges"` z `generic_attributes`.
- **Scenariusz reprodukcji**: Wczytaj plik V4 z `AttributeMap { "aid": 70000, "tier": 300 }` (jak w `Tests/OtbmParityRegressionTests.cpp:87-120`) i zapisz go ponownie do V4 → oba atrybuty całkowicie znikają.
- **Rekomendacja naprawy**: W `resolvePreservedInt32()` przy `overflows_native && typed_val == 0` zwracać zachowaną wartość `*v` (zamiast wymagać zrównania z obciętym `static_cast<NarrowT>(*v)`), i dodać test drugiego zapisu (load → save → load) do `OtbmParityRegressionTests`.

---

### `P1-09` — Brak przełącznika kompresji GZIP w UI i usługach (map GZIP z Crystal nie można zapisać bez kompresji)

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Domain/ChunkedMap.h:262` (`setCompressed`) wywoływane jest wyłącznie w `IO/Otbm/OtbmFastReader.cpp:384`. Brak jakiegokolwiek przełącznika w `MapPropertiesDialog`, `MapPropertiesPanel`, `MapPropertyService`, `NewMapDialog` czy `OtbmSettings`. `Services/Map/MapSavingService.cpp:219` i `IO/Otbm/OtbmWriterEntry.cpp:323` bezwarunkowo kopiują `map.isCompressed()`.
  - **Serwery**: `crystalserver-main/src/io/iomap.cpp:106-112` obsługuje GZIP (`data-global/world/world.otbm`, 53.4 MB → 190.1 MB) wyłącznie przy `toggleCompressedMap = true`. `canary-main/src/io/iomap.cpp:50` (`mio::mmap_source`) i wszystkie 5 TFS/TVP nie wspierają GZIP.
- **Scenariusz reprodukcji**: Otwórz `crystalserver-main/data-global/world/world.otbm` i spróbuj zapisać mapę dla Canary lub Crystal z `toggleCompressedMap = false` → niemożliwe z poziomu edytora.
- **Rekomendacja naprawy**: Udostępnić flagę `compressed` w `MapPropertyService` / `MapPropertiesDialog` oraz opcję w dialogu „Save As” / „New Map”.

---

### `P1-10` — `MapSavingService::save(path, const ChunkedMap&)` + `CanaryZoneCodec` zapisuje `.tmp.<pid>-zones.xml` do `OTBM_ATTR_EXT_ZONE_FILE (24)` *(P0 na przeciążeniu `const`)*

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30` *(oraz brak `ExtHouseFile`/`ExtSpawnFile` na pozostałych serwerach przez przeciążenie `const`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/AtomicFile.cpp:256-258` generuje ścieżkę tymczasową `<name>.otbm.tmp.<pid>.<seq>` (jej `.stem()` to `<name>.otbm.tmp.<pid>`). `Services/Map/MapSavingService.cpp:211,222-224` przekazuje `staged_otbm` zamiast finalnej ścieżki `path` do `IO::OtbmWriter::write()`, które przekazuje ją w `IO/Otbm/OtbmWriterEntry.cpp:122-123` do `CanaryZoneCodec::writeOtbmHeaderAttrs()`. W `IO/Zones/CanaryZoneCodec.cpp:137-145,154-155` (linia `143`), gdy `map.getZoneFile().empty()`, fallback oblicza `fromUtf8Path(otbm_path.stem()) + "-zones.xml"` → **`"<name>.otbm.tmp.<pid>-zones.xml"`**, podczas gdy `MapSavingService.cpp:198,331-337` zapisuje plik na dysku jako `<name>-zones.xml`.
  - **Doprecyzowanie zakresu (z cross-check `#20`)**: Wywołania z GUI (`MapOperationHandler.cpp:187`, `MapOperationCreateAndSec.cpp:85`) używają przeciążenia mutowalnego (`MapSavingService.cpp:91,137-144`), które wcześniej wypełnia `map.setZoneFile(stem + "-zones.xml")`, maskując błąd w GUI. Publiczne przeciążenie `const ChunkedMap&` (`MapSavingService.cpp:164-169`) pomija autouzupełnianie wszystkich sidecarów i bezpośrednio wpisuje zepsutą nazwę `.tmp.<pid>-zones.xml` do atrybutu `24` (oraz pomija `ExtHouseFile`/`ExtSpawnFile`).
  - **Serwery**: `canary-main/src/io/iomap.cpp:117-120` i `crystalserver-main/src/io/iomap.cpp:199-202` używają wartości atrybutu `24` dosłownie, co psuje `Zone::loadFromXML`.
- **Scenariusz reprodukcji**: Wywołanie `MapSavingService::save(path, const_map)` (np. z testu, eksportu lub narzędzia CLI) na mapie Canary bez ustawionego `zone_file` tworzy mapę z uszkodzoną referencją `.tmp.<pid>-zones.xml`.
- **Rekomendacja naprawy**: Dodać do `OtbmWriteOptions` pole `std::filesystem::path logical_output_path` (lub przekazać wyliczone nazwy sidecarów do `OtbmWriteOptions` zamiast polegać na mutacji `ChunkedMap` i na `.stem()` pliku tymczasowego).

---

### `P1-11` — Brak wzajemnego wykluczania flag kafelka (`ProtectionZone`, `NoPvp`, `PvpZone`)

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Brushes/Types/FlagBrush.cpp:36` (`tile->addFlag(flag_)`), `Services/Properties/TileActionService.cpp:259-260,461`, `Brushes/Types/HouseBrush.cpp:69` i `IO/Otbm/OtbmWriter.cpp:104-120` zezwalają na jednoczesne ustawienie `PZ | NoPvp | PvpZone` (`0x0015`).
  - **Serwery**: Wykluczające się `if (PZ) ... else if (NOPVP) ... else if (PVP)` w `TFS-8.0:iomap.cpp:292-298`, `TFS-8.60:286-292`, `TFS-10.98:265-271`, `TFS-ZONES:271-277`, `canary:iomap.cpp:167-173`, `crystal:iomap.cpp:258-264`. `TVP-main/src/iomap.cpp:845-855` ustawia `PZ` oddzielnie, po czym wyklucza `NOPVP`/`PVP`, a `TVP-main/src/tile.h:209-218` (`getZone()`) i tak priorytetyzuje `PZ > NOPVP > PVP > REFRESH`.
- **Scenariusz reprodukcji**: Malowanie `No-PvP`, a następnie `PvP Zone` na tym samym kafelku zapisuje `0x0014` — wszystkie 7 serwerów wczytują `NOPVPZONE` i odrzucają `PVPZONE`.
- **Rekomendacja naprawy**: Wymusić wzajemne wykluczanie bitów `{ProtectionZone, NoPvp, PvpZone}` w `Domain::Tile::addFlag()` / `FlagBrush` / `TileActionService` / `HouseBrush` (z pozostawieniem `NoLogout` jako niezależnego bitu).

---

### `P1-12` — Strefy Canary/Crystal: brak blokady `"default"`, niespójna czułość na wielkość liter, niekanoniczne fallbacki, re-emisja błędnych `OTBM_TILE_ZONE` i mylące ostrzeżenie `< V5`

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30` *(oraz TFS/TVP w zakresie mylącego ostrzeżenia)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**:
    - Zezwala na tworzenie/zapis strefy `"default"` (`Domain/Zones/CanaryZoneStore.cpp:89-99`, `IO/ZonesXmlReader.cpp:29-53`, `UI/Panels/Zones/CanaryZonePanelModals.cpp:65-75`).
    - `IO/ZonesXmlReader.cpp:44` sprawdza duplikaty nazw case-sensitive, podczas gdy `CanaryZoneStore.cpp:135-138` (`findZoneIdByName`) używa `toLowerAscii`.
    - `IO/Zones/CanaryZoneCodec.cpp:76,219` szuka niekanonicznego `-zone.xml` (l. poj.), a `ZonesXmlReader.cpp:33-35` akceptuje atrybut `id=`.
    - Uszkodzone węzły `OTBM_TILE_ZONE` z podwęzłami są zachowywane jako `OpaqueChildNode` (`IO/Otbm/OtbmFastOpaqueParser.cpp:279-286`) i ponownie zapisywane (`IO/Otbm/OtbmWriter.cpp:195-198`).
    - `IO/Otbm/OtbmWriter.cpp:222-225` wyświetla mylące ostrzeżenie `"with OTBM version < V5; older servers may ignore them"`.
  - **Serwery**: `canary-main/src/game/zones/zone.cpp:29-46,364` i `crystalserver-main/src/game/zones/zone.cpp:32-48,286` odrzucają `"default"` (`"Zone name default is reserved"`), trzymają nazwy case-sensitive, szukają wyłącznie `-zones.xml` (l. mn.) i `zoneid=`, oraz rzucają wyjątek na uszkodzony `OTBM_TILE_ZONE` (niezależnie od wersji OTBM, także `ver=2`). Natomiast wszystkie 5 TFS/TVP **nie ignorują** `OTBM_TILE_ZONE`, tylko przerywają start z `"Unknown node type."` (`TVP:902`, `TFS-8.0:346`, `TFS-8.60:340`, `TFS-10.98:319`, `TFS-ZONES:339`).
- **Scenariusz reprodukcji**: Strefa `"default"` utworzona w edytorze zostaje odrzucona przez Canary/Crystal, zostawiając kafelki niepowiązane z nazwą.
- **Rekomendacja naprawy**: Zablokować nazwę `"default"` w `CanaryZoneStore` i UI, ujednolicić case-sensitivity, nie re-emitować uszkodzonych węzłów `OTBM_TILE_ZONE`, poprawić komunikat ostrzeżenia w `OtbmWriter.cpp:222-225` (zamiast `< V5` ostrzegać tylko dla profili TFS/TVP: „TFS/TVP servers will fail to load”).

---

### `P1-13` — Spawny: domyślny `direction = 2` (South) zamiast serwerowego `0` (North) + TVP czyta `direction` z rodzica `<spawn>`

- **Dotknięte serwery**: Wszystkie 7 serwerów *(ze szczególnym dodatkowym przypadkiem na `TVP 7.72`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/SpawnXmlReader.cpp:163-174` i `Domain/Creature.h:16,28` przyjmują `2` (South) przy braku `direction`, a `IO/SpawnXmlWriter.cpp:58` zawsze zapisuje `direction="2"`.
  - **Serwery**: Wszystkie 7 serwerów domyślnie przyjmują `DIRECTION_NORTH` (`0`): `TVP:spawn.cpp:75-79` (**dodatkowo TVP czyta `direction` na elemencie rodzica `<spawn>`, ignorując `direction` na `<monster>`/`<npc>`!**), `TFS-8.0:108,162-167`, `TFS-8.60:108,162-167`, `TFS-10.98:87,141-146`, `TFS-ZONES:92,146-151`, `canary:spawn_monster.cpp:77-82,spawn_npc.cpp:71-76`, `crystal:spawn_monster.cpp:93-98,spawn_npc.cpp:80-85`.
- **Scenariusz reprodukcji**: Otwarcie i zapisanie pliku spawnów bez atrybutu `direction` (np. `canary-npc.xml`, `forgotten-spawn.xml`) obraca wszystkich NPC/potwory z północy (`0`) na południe (`2`).
- **Rekomendacja naprawy**: Zmienić domyślny `direction` przy braku atrybutu w `SpawnXmlReader.cpp:163-174` (lub przechować `std::optional<Direction>`) na `0` (North), oraz wspierać rodzicielski `direction` dla formatu TVP.

---

### `P1-14` — Spawny: potwory na innym piętrze (`z != centerz`) oraz `radius > 30` / `radius <= 0` (`-1`) są tracone przy wczytywaniu lub zapisie

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/SpawnXmlReader.cpp:230-239` kładzie stworzenie na piętrze `cz` z jego atrybutu `z` nawet gdy `cz != spawnPos.z`, podczas gdy `IO/SpawnXmlWriter.cpp:128-137` skanuje tylko piętro `pos.z` → stworzenia z `cz != centerz` znikają przy zapisie. `SpawnXmlReader.cpp:117-137` odrzuca `radius < 0` (`-1`), zmienia `radius == 0` na `1` i przycina `radius > 30` (`Core/Config.h:98`) do `30`; `SpawnXmlWriter.cpp:128-129` skanuje tylko `[-writeRadius, writeRadius]`, tracąc stworzenia o `|dx| > 30` lub `|dy| > 30`.
  - **Serwery**: Wszystkie 7 serwerów ignorują `z` stworzenia i wymuszają `centerPos.z` (`TVP:134,166`, `TFS-8.0:87,172,203`, `TFS-8.60:87,172,203`, `TFS-10.98:66,151,182`, `TFS-ZONES:71,156,187`, `canary:89/83`, `crystal:105/92`), oraz wspierają `radius == -1` (nieskończony zasięg) i `radius > 30` bez przycinania (`TVP:68-70,224`, `TFS-10.98:44-50,226`, `canary:57-59,158`, `crystal:73-75,183`).
- **Scenariusz reprodukcji**: Wczytanie i zapisanie pliku spawnów z `radius="-1"`, `radius="35"` (z potworem w `x="35"`) lub `z != centerz` trwale usuwa stworzenia.
- **Rekomendacja naprawy**: Zawsze umieszczać wczytane stworzenia na `centerPos.z` (zgodnie z serwerami, z ostrzeżeniem gdy `z != centerz`), zachowywać oryginalny `radius` (`-1` i `> 30`) lub rozszerzać zasięg skanowania w `SpawnXmlWriter` do rzeczywistego promienia/zakresu spawnu.

---

### `P1-15` — Split Spawns (Canary/Crystal): domyślny `weight = 0` zamiast `1` mutuje jawne `weight="0"`, oraz akceptowane są duplikaty nazw potworów na kafelku

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/SpawnXmlReader.cpp:177-190` i `Core/Config.h:105` przyjmują domyślny `weight = 0`, a `IO/SpawnXmlWriter.cpp:73,86` pomija atrybut `weight`, gdy `weight == 0`. `SpawnXmlReader.cpp:290-296,390-405` dopuszcza powtórzone nazwy potworów na tym samym kafelku, jeśli różnią się `weight`/`spawn_time`/`direction`.
  - **Serwery**: `canary-main/src/creatures/monsters/spawns/spawn_monster.cpp:92-95,406-409,486-521` i `crystalserver-main/src/creatures/monsters/spawns/spawn_monster.cpp:108-111,471-474,562-586` przyjmują domyślnie `weight = 1` (jawne `weight="0"` oznacza 0% szansy!), odrzucają duplikat `monsterType` na jednym kafelku (`"Monster X already exists in spawn block at ..."`), i współdzielą jeden `direction`/`interval` per kafelek (ostatni wpis nadpisuje poprzednie).
- **Scenariusz reprodukcji**: Wczytanie `-monster.xml` z jawnym `weight="0"` i zapisanie usuwa atrybut `weight`, przez co serwer po restarcie zmienia go na `weight=1`.
- **Rekomendacja naprawy**: Przechowywać `weight` jako `std::optional<uint32_t>` (domyślnie `1` gdy pominięty, zawsze zapisywać jawne `weight="0"`) oraz ostrzegać/blokować duplikaty nazw potworów na jednym kafelku w trybie split.

---

### `P1-16` — Waypointy: deduplikacja bez rozróżniania wielkości liter usuwa poprawne waypointy

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/Otbm/OtbmFastMetaParser.cpp:107-116`, `IO/WaypointXmlReader.cpp:23-24,45-51` oraz `Domain/ChunkedMapEntities.cpp:128,137,160,181-188` normalizują nazwy przez `Utils::toLowerAscii()`, odrzucając kolejne nazwy różniące się tylko wielkością liter.
  - **Serwery**: Wszystkie 7 serwerów używają case-sensitive `std::map<std::string, Position>` (`TVP:map.h:249`, `TFS-8.0:274`, `TFS-8.60:274`, `TFS-10.98:252`, `TFS-ZONES:258`, `canary:map.hpp:168`, `crystal:map.hpp:160`).
- **Scenariusz reprodukcji**: Otwarcie mapy zawierającej `"Boss"` i `"boss"` i zapisanie trwale kasuje `"boss"`.
- **Rekomendacja naprawy**: Przełączyć indeksowanie i deduplikację waypointów w `ChunkedMapEntities`, `OtbmFastMetaParser` i `WaypointXmlReader` na dokładne porównywanie `std::string` (case-sensitive), pozostawiając `toLowerAscii` wyłącznie dla filtru wyszukiwania w UI.

---

### `P1-17` — `FLAG_TABLE_GEN3` (7.55–7.72 / TVP) pomija bajt `0x16` (`DONT_HIDE`), psując przycinanie pięter w Ingame Preview

- **Dotknięte serwery**: `TVP 7.72` *(wyłącznie Ingame Preview; brak korupcji strumienia DAT — zweryfikowane w cross-check `#21`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `ImguiMapEditor/IO/Flags/CanonicalFlags.h:157-189` (`FLAG_TABLE_GEN3`, używana przez `IO/Readers/DatReaderV755.cpp:8`) mapuje `0x15 → HAS_LIGHT`, pomija `0x16` (wpada w `LAST = 0xFF`) i dalej `0x17 → FLOOR_CHANGE`. W `IO/Readers/DatReaderBase.cpp:110-124,336-339` `0x16` loguje `"Unknown flag 0xFF (raw: 0x16)"` i zostawia `dont_hide = false` (brak desynchronizacji, bo `DONT_HIDE` ma 0 bajtów payloadu). `Domain/ItemType.h:405` (`isDontHide()`) jest używane wyłącznie w `Rendering/Visibility/FloorVisibilityCalculator.cpp:105` (`tileLimitsFloorsView`, napędzające Ingame Preview).
  - **Referencja**: RME Redux `dat_item_parser.cpp:29-33` i `client_version.h:198` (`22 (0x16) → DatFlagDontHide`).
- **Scenariusz reprodukcji**: W Ingame Preview na mapie TVP 7.72 kafelek górnego piętra z `0x16 DONT_HIDE` fałszywie uruchamia przycinanie pięter (`first_floor = upper_z + 1`), zasłaniając piętra widoczne w kliencie 7.72.
- **Rekomendacja naprawy**: Dodać wpis `FlagWireEntry{0x16, DONT_HIDE}` do `FLAG_TABLE_GEN3` w `IO/Flags/CanonicalFlags.h:179-180`.

---

### `P1-18` — Flaga `HasElevation` / `hasHeight` tłumiona dla `elevation == 0`

- **Dotknięte serwery**: Wszystkie 7 serwerów *(4 realne itemy `17906..17909` w Canary/Crystal `appearances.dat` oraz itemy OTB `FLAG_HAS_HEIGHT` bez elewacji w DAT)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Services/ItemDefinitionResolver.cpp:316` (`enableFlag(item, ItemFlag::HasElevation, dat.has_elevation && dat.elevation > 0)`), linia `564`, oraz `Domain/ItemType.h:395-397` (`hasElevation()` wymaga `elevation > 0`).
  - **Serwery**: `canary-main/src/items/items.cpp:237` i `crystalserver-main/src/items/items.cpp:234` ustawiają `hasHeight = object.flags().has_height()` niezależnie od wartości elewacji (liczone w `Tile::hasHeight(3)` w `canary:tile.cpp:186-209`); wszystkie 5 serwerów OTB ustawiają `hasHeight = hasBitSet(FLAG_HAS_HEIGHT, flags)` (339–1 050 itemów, OTB nie przechowuje pikseli elewacji).
- **Scenariusz reprodukcji**: Itemy `17906..17909` w Canary/Crystal mają `height { elevation: 0 }` — serwer liczy je w `Tile::hasHeight(3)`, a edytor raportuje `hasElevation() == false`.
- **Rekomendacja naprawy**: Rozdzielić flagę logiczną `HasElevation` (ustawianą z `dat.has_elevation` / OTB `FLAG_HAS_HEIGHT` niezależnie od wartości `elevation`) od przesunięcia wizualnego `item.elevation` (które dla `0` pozostaje `0 px`).

---

### `P1-19` — `ITEM_GROUP_CHARGES` (grupa 6 OTB) błędnie nazwana `Changes` i ignorowana przez `hasCharges()`

- **Dotknięte serwery**: `TFS 8.0` *(56 run `2261..2263` itd. w `TFS-1.5-Downgrades-8.0/data/items/items.otb` ma grupę 6)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Domain/ItemType.h:19` zawiera literówkę `Changes = 6` (zamiast `Charges`), `IO/OtbReader.cpp:19`, a `Domain/ItemType.h:333-335` (`hasCharges()`) nie sprawdza tej grupy.
  - **Serwer**: `TFS-1.5-Downgrades-8.0/data/items/items.otb` klasyfikuje 56 run jako `ITEM_GROUP_CHARGES` (flags `0x70`).
- **Scenariusz reprodukcji**: Na TFS 8.0 runy z grupy 6 bez `ClientCharges` ani XML `charges` zgłaszają `hasCharges() == false`, ukrywając edycję ładunków w UI.
- **Rekomendacja naprawy**: Przemianować `ItemGroup::Changes` na `ItemGroup::Charges` i uwzględnić `group == ItemGroup::Charges` w `ItemType::hasCharges()`.

---

### `P1-20` — `items.xml`: `key="speed"` nadpisuje prędkość chodzenia gruntu `ItemType::speed` i ostrzega przy wartościach ujemnych

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/ItemXmlReader.cpp:289-291` parsuje `speed` jako `uint16_t`, a `Services/ItemDefinitionResolver.cpp:444-446` nadpisuje `item.speed` (prędkość gruntu).
  - **Serwery**: Wszystkie 7 serwerów parsują XML `speed` do `abilities.speed` (`int32_t`, bonus ekwipunku), nigdy nie modyfikując `iType.speed` (`TVP:827`, `TFS-10.98:909`, `TFS-ZONES:863`, `canary/item_parse.cpp:434`, `crystal/item_parse.cpp:432`).
- **Scenariusz reprodukcji**: Boots of Haste (`2195`/`3079`) i Time Ring (`2206`/`3090`) dostają fałszywą prędkość gruntu, a Fur Boots (`7457`, `-12`/`-6`) i Depth Calcei (`15410`/`13997`, `-10`/`-5`) generują ostrzeżenia parsowania XML.
- **Rekomendacja naprawy**: Nie przypisywać XML `speed` do `ItemType::speed` (parsować jako signed `int32_t` do oddzielnego pola `speed_bonus` albo zignorować bez ostrzeżenia).

---

### `P1-21` — `items.xml`: `key="allowpickupable"` ignorowane przez `ItemXmlReader`

- **Dotknięte serwery**: Wszystkie 7 serwerów *(410 itemów w TVP, 15 w TFS 8.0, 22 w TFS 10.98/ZONES: woda `493`, lawa `598..601`, smoła `708..711`, śmietnik `1777`)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/ItemXmlReader.cpp:186-187` obsługuje tylko `key == "pickupable"`.
  - **Serwery**: 5 serwerów OTB ustawia `it.allowPickupable` (`isPickupable() == allowPickupable || pickupable`, `TFS-10.98/src/items.h:245-247`); Canary (`item_parse.cpp:206-210`) i Crystal (`item_parse.cpp:210-214`) mapują `allowpickupable` wprost na `itemType.pickupable`.
- **Scenariusz reprodukcji**: W/w itemy zgłaszają w edytorze `isPickupable() == false`, a na serwerach `true`.
- **Rekomendacja naprawy**: W `ItemXmlReader.cpp:186-187` obsłużyć `key == "allowpickupable"` (ustawiając flagę lub dedykowane pole `AllowPickupable` uwzględniane w `isPickupable()`).

---

### `P1-22` — `items.xml`: `key="writeable"` nie ustawia `CanReadText`, a `maxtextlen="0"` kasuje `CanReadText`

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Services/ItemDefinitionResolver.cpp:422-434` — `can_write_text` ustawia wyłącznie `CanWriteText`, a `maxTextLen == 0` bez jawnego `readable` kasuje `CanReadText`.
  - **Serwery**: Wszystkie 7 serwerów ustawiają **jednocześnie** `canWriteText = val` i `canReadText = val` dla `writeable`, i nigdy nie zerują `canReadText` przy `maxtextlen="0"` (`TVP:670-678`, `TFS-10.98:757-765`, `TFS-ZONES:711-719`, `canary/item_parse.cpp:244-252`, `crystal/item_parse.cpp:248-256`).
- **Scenariusz reprodukcji**: Karta świąteczna `6388` (TFS) / `6387` (Canary/Crystal) ma `writeable="1"` + `maxtextlen="0"`, a zwoje/mapy `639`, `2820`, `2822`, `21413`, `28461` (Canary/Crystal) mają samo `writeable="1"` → edytor blokuje edycję tekstu (`CanReadText == false`), podczas gdy serwery pozwalają czytać/pisać. Odwrotnie, `writeable="0"` (`6113`, `7870`, `7935`, `7940`) nie czyści `CanReadText`.
- **Rekomendacja naprawy**: W `ItemDefinitionResolver.cpp:422-434` propagować `xml.can_write_text` na oba bity (`CanWriteText` i `CanReadText`), i usunąć gałąź czyszczenia `CanReadText` przy `maxTextLen == 0`.

---

### `P1-23` — `items.xml`: `key="field"` bez `type="magicfield"` nie klasyfikuje pól magicznych

- **Dotknięte serwery**: `TVP 7.72`, `TFS 8.0`, `TFS 8.60`, `TFS 10.98`, `TFS-ZONES 10.98`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/ItemXmlReader.cpp` ignoruje `key="field"`.
  - **Serwery**: Wszystkie 5 serwerów OTB ustawiają `it.group = ITEM_GROUP_MAGICFIELD; it.type = ITEM_TYPE_MAGICFIELD;` w `ITEM_PARSE_FIELD` (`TVP:1104`, `TFS-8.0:1158`, `TFS-8.60:1173`, `TFS-10.98:1204`, `TFS-ZONES:1158`).
- **Scenariusz reprodukcji**: Ogniska `1423`, `1424`, `1425` na wszystkich 5 serwerach OTB mają OTB `group=0` i XML `field="fire"` bez `type="magicfield"` → na serwerach `isMagicField() == true`, w edytorze `false`.
- **Rekomendacja naprawy**: W `ItemXmlReader.cpp` przy `key == "field"` ustawiać `group = ItemGroup::MagicField` oraz `item_type = ItemTypeEnum::MagicField`.

---

### `P1-24` — `items.xml`: brakujące atrybuty klasyfikacji Canary/Crystal/TFS oraz brak ustawiania `ItemGroup::Container` dla `type="container"`

- **Dotknięte serwery**: Wszystkie 7 serwerów *(najsilniej Canary 15.25 i Crystal 15.30)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `IO/ItemXmlReader.cpp:117-170,475-499` pomija:
    - `type`: `"rewardchest"` (`19250`), `"carpet"` (137 Canary / 139 Crystal, np. `22736`), `"ladder"` (16/17, np. `1948`), `"dummy"` (8, `28558..28560`), `"magicshieldpotion"` (`35563` Canary).
    - `weapontype`: `"fist"` (33 Canary / 35 Crystal, np. `10389`, `17828` — mimo że `Domain::WeaponType::Fist` istnieje w `ItemType.h:148`!), `"spellbook"` (21, `3059`, `8072..8075`), `"missile"`.
    - `slottype`: `"dualwielding"` (19 Canary, `17828`, `50157`).
    - Klucze: `wrapcontainer`/`wrapableto`/`unwrapableto` (1 374 Canary / 1 533 Crystal), `fluidsource` (270–1 508 itemów na wszystkich 7 serwerach), `fluidcontainer` (`TFS-8.60/src/items.cpp:727`), `blockpathfind` (`TVP:items.cpp:1096`, `4351..4353`), `writeonceitemid` (15–19 itemów).
    - Dodatkowo `Services/ItemDefinitionResolver.cpp:382-390` nie ustawia `item.group = ItemGroup::Container`, gdy XML podaje `type="container"` (np. `TFS-8.60` paczka `2595` i `TVP` `4347..4358` z OTB `grp=0`), podczas gdy wszystkie 7 serwerów ustawiają `it.group = ITEM_GROUP_CONTAINER`.
- **Scenariusz reprodukcji**: Katalog, filtry wyszukiwania, podpowiedzi oraz klasyfikacja pędzli/kontenerów nie rozpoznają w/w typów broni, dywanów, kontenerów z XML i zestawów meblowych.
- **Rekomendacja naprawy**: Rozszerzyć `ItemXmlReader.cpp` i `ItemDefinitionResolver::mergeXmlOverride()` o brakujące wartości `type`/`weapontype`/`slottype`/flagi oraz ustawiać `item.group = ItemGroup::Container` przy `xml.item_type == ItemTypeEnum::Container`.

---

### `P1-25` — Protobuf: rozbieżność `PbItemCategory` 26..31 (Canary vs Crystal), porzucone zdekodowane flagi oraz pominięte `clothes.slot` 11/12

- **Dotknięte serwery**: `Canary 15.25`, `Crystal 15.30`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Kategorie 26..31**: `IO/Protobuf/AppearancesCodec.h:42-43` odpowiada Crystal (`crystalserver-main/src/protobuf/appearances.proto:45-46`: `26=SoulCores, 27=FistWeapons`, zgodne z binarnymi `appearances.dat`, gdzie kategoria 26 zawiera 814/835 SoulCores), ale odbiega od definicji w `canary-main/src/protobuf/appearances.proto:47-52` (`26=TWOHANDWEAPON .. 31=SOULCORES`, `canary/src/items/items.cpp:142-150`).
  - **Porzucone flagi**: `AppearancesFlagsCodec.cpp` dekoduje `decoItemKit`/`wrapkit` (57), `dualWielding` (59), `imbueable` (60), `proficiency` (61 — 643 Canary / 666 Crystal itemów), `restrictToVocation` (62), `minimumLevel` (63), `skillwheelGem` (58), `changedToExpire` (41), `cyclopediaItem` (44), `npcSaleData` (40), `reportable` (47), lecz `ProtobufToDatConverter.cpp:136-247` je odrzuca (`wrapkit`, `dual_wielding` i `proficiency` są aktywnie ładowane przez Canary `items.cpp:260-272` i Crystal `items.cpp:257-264`).
  - **`clothes.slot` 11/12**: `ItemDefinitionResolver.cpp:30-45` (`mapDatClothSlot`) poprawnie mapuje `0 → TwoHand` (423 Canary / 435 Crystal broni, unikając UB serwerów `1 << (0 - 1)`), ale porzuca `slot=11` (`23396` store inbox) i `slot=12` (`29407` purse) jako `SlotPosition::None`.
- **Scenariusz reprodukcji**: 643–666 przedmiotów z `proficiency`, zestawy `wrapkit`, bronie `dual_wielding` oraz `23396`/`29407` tracą metadane w edytorze.
- **Rekomendacja naprawy**: Przekazać co najmniej `wrapkit`, `dual_wielding` i `proficiency_id` przez `ProtobufToDatConverter` → `ItemDefinitionResolver` oraz dodać `StoreInbox` (11) i `Purse` (12) w `mapDatClothSlot`.

---

### `P1-26` — Nadpisanie `clientid` w `items.xml` w trybie Protobuf/DAT-only zostawia stare sprite'y; stratna konwersja `ClientToServer` przy duplikatach `clientId`

- **Dotknięte serwery**: Wszystkie 7 serwerów *(nadpisanie `clientid` dotyczy custom XML w Protobuf/DAT-only; duplikaty `clientId` dotyczą TFS 8.60 / 10.98 / ZONES / TVP)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **XML `clientid`**: `Services/ClientDataService.cpp:291-306` sprawdza `server_item_fragment_index_` (pusty w trybie DAT/Protobuf) przed ponownym rozwiązaniem grafiki; `mergeXmlOverride` zmienia `item.client_id`, ale pozostawia stare `sprite_ids` i wymiary.
  - **Duplikaty `clientId`**: W realnych OTB istnieje `192` (TFS 8.60) i `1 418` (TFS 10.98/ZONES) `clientId` zmapowanych na wiele `serverId` (np. `cid=100 → [100, 8275]`, `cid=231 → [231, 9059]`, TVP `cid=2474 → [1742, 4347]`). `Domain/ItemDefinitionStore.cpp:101` (first-wins, zgodny z `TFS-10.98/src/items.h:436`) czyni konwersję `ClientToServer` w `IO/Otbm/OtbmIdConverter.cpp` stratną dla wszystkich niepierwszych `serverId`.
- **Scenariusz reprodukcji**: (a) Customowe XML z `clientid` w trybie Protobuf rysuje nieprawidłowy sprite. (b) Konwersja mapy Protobuf → OTB zamienia niepierwsze warianty `serverId` na pierwszy pasujący ID.
- **Rekomendacja naprawy**: Re-aplikować fragment DAT przy zmianie `xml.client_id` także w trybie DAT/Protobuf; w `OtbmIdConverter` raportować licznik niejednoznacznych mapowań `clientId → wiele serverId`.

---

### `P1-27` — Syntetyczny `wall_hook_fallback` w `TileHookUtils.h` zawiesza przedmioty hangable na ścianach, gdzie klient rysuje je niepowieszone

- **Dotknięte serwery**: Wszystkie 7 serwerów.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Rendering/Tile/TileHookUtils.h:15-40`, `Application/MapLoadingClientData.cpp:259-279`, `Utils/PatternCalculator.h:46-50` — gdy brakuje flag DAT `hookSouth`/`hookEast`, edytor podstawia kierunek z `walls.xml` (`Horizontal/SouthT/NorthT → 1`, `Vertical/WestT/EastT → 2`).
  - **Serwery / Klient**: Wszystkie 7 serwerów i klient Tibii czytają wyłącznie flagi DAT/appearances `hookSouth`/`hookEast` — klient nie zna `walls.xml`.
- **Scenariusz reprodukcji**: Obraz/gobelin/pochodnia powieszona na ścianie z `walls.xml` pozbawionej flagi DAT `hook` rysuje się estetycznie zawieszona (`pattern_x = 1/2`) w edytorze, ale w grze wisi płasko/niepodpięta (`pattern_x = 0`).
- **Rekomendacja naprawy**: Wyłączyć `wall_hook_fallback` w `IngamePreviewTilePass` (wierność klienta) i dodać opcję wyłączenia/ostrzeżenia w głównym widoku.

---

### `P1-28` — Ciche transformacje ID na serwerach przy ładowaniu mapy oraz ciche pomijanie nieznanych ID / `clientId == 0` w Canary/Crystal

- **Dotknięte serwery**: `TFS 10.98`, `TFS-ZONES 10.98`, `Canary 15.25`, `Crystal 15.30`.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: Zachowuje i renderuje wszystkie ID dosłownie (np. świecące aktywne pierścienie, soft boots).
  - **Serwery**:
    - *Transformacje ID przy starcie*: `forgottenserver-10.98-main/src/item.cpp:54-65,92-120`, `canary-main/src/items/item.cpp:436-441,650-683`, `crystalserver-main/src/items/item.cpp:51-62,108-113,285-318` przepisują przy ładowaniu aktywne pierścienie/soft boots (`transformDeEquipTo` / ID 2202–2206, 2210–2212, 2215–2216, `2640→6132`, `6301→6300`, `18528→18408`), `ITEM_OLD_DIAMOND_ARROW` oraz pola PvP / `MAGICWALL` / `WILDGROWTH` → `*_PERSISTENT`.
    - *Ciche pomijanie na Canary/Crystal*: `canary:item.cpp:443-448`, `crystal:item.cpp:115-120` wyrzucają nieznane ID dopiero przy hydracji `MapCache` (`mapcache.cpp:300-358`), a `crystal:protocolgame.cpp:1720,1730,1774` pomija na sieci każdy item z `clientId == 0`.
- **Scenariusz reprodukcji**: Aktywne pierścienie lub soft boots położone jako dekoracja świecą w edytorze, a w grze zamieniają się w nieaktywne/zużyte.
- **Rekomendacja naprawy**: Dodać podpowiedź w tooltipie / walidatorze mapy dla itemów z `transformDeEquipTo` (lub z tabelą transformacji serwerowych) oraz oznaczać itemy o `clientId == 0` jako niewidoczne w grze.

---

### `P1-29` — Kafelki bez gruntu (`groundless`) i zawierające wyłącznie flagi (`flag-only`): usuwane przez Canary/Crystal i nieoznaczane w `Show Blocking`

- **Dotknięte serwery**: Wszystkie 7 serwerów *(usunięcie `flag-only` dotyczy `Canary 15.25` i `Crystal 15.30`; błędny `Show Blocking` dotyczy wszystkich 7)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Edytor**: `Domain/Tile.cpp:95-110` (`Tile::isBlocking()`) i `Rendering/Tile/TileIndicatorEmitter.h:35-56` (`tileHasNonTechBlocking`) nie uznają braku gruntu (`!tile.hasGround()`) za kafelek blokujący; `IO/Otbm/OtbmWriter.cpp:74-78` zapisuje kafelki z samymi flagami/domkiem (bez gruntu i bez itemów) i wyświetla dla nich nakładki PZ/House.
  - **Serwery**:
    - Wszystkie 7 serwerów traktują kafelek z `ground == nullptr` jako nieprzechodni (`TVP:479`, `TFS-8.0:478`, `TFS-8.60:473`, `TFS-10.98:442`, `TFS-ZONES:492`, `canary:712,2005`, `crystal:622,1893`).
    - `canary-main/src/io/iomap.cpp:250-252` (`mapcache.hpp:103-106`) i `crystalserver-main/src/io/iomap.cpp:345-347` (`mapcache.hpp:66-72`) wykonują `if (tile.isEmpty(true)) continue;` (z `ignoreFlag = true`), **cicho usuwając** każdy kafelek bez gruntu i itemów (w tym `HOUSETILE`, którego jedynym itemem było usunięte łóżko/śmietnik/item ruchomy — tracąc PZ, NoLogout i przynależność do domku!).
- **Scenariusz reprodukcji**: Kafelek bez gruntu z nieblokującym borderem wygląda na przechodni w `Show Blocking`, ale blokuje ruch w grze; pusty kafelek PZ znika po uruchomieniu Canary/Crystal.
- **Rekomendacja naprawy**: Uwzględnić `!tile.hasGround()` w `Tile::isBlocking()` / `tileHasNonTechBlocking()` (co najmniej w trybie wiernym serwerowi) oraz ostrzegać przy zapisie Canary/Crystal o kafelkach `flag-only`/`itemless` (por. `P2-08`).

---

### `P1-30` — Pierwszeństwo światła OTB nad DAT oraz ignorowanie `start_frame == 255` (losowa faza animacji)

- **Dotknięte serwery**: Wszystkie 7 serwerów *(światło OTB vs DAT: 5 serwerów OTB; `start_frame == 255`: głównie Canary/Crystal i klienci z animacją fazową)*.
- **Zweryfikowane dowody (`path:line`)**:
  - **Światło itemów**: `Services/ItemDefinitionResolver.cpp:160-161,260-265` (oraz `Rendering/Light/LightGatherer.cpp:125-145`) daje pierwszeństwo niezerowemu `ITEM_ATTR_LIGHT2` z OTB nad światłem z `Tibia.dat`. Żaden z 7 serwerów nie przesyła światła itemu w `AddItem`, a klient Tibii renderuje światło itemów wyłącznie z `Tibia.dat`/`appearances.dat`.
  - **Animacja**: `Rendering/Animation/ItemAnimation.cpp:54-60` wymusza `start_phase = 0` dla animacji zsynchronizowanych nawet przy `start_frame == 255` (sentinel losowej fazy startowej); na Canary (`items.cpp:187-203`) i Crystal (`items.cpp:184-200`) `oldProtocol` mapuje `random_start_phase → ANIMATION_RANDOM (0xFE)`, a bez niego `ANIMATION_DESYNC (0xFF)`.
- **Scenariusz reprodukcji**: Przedmiot mający inną wartość światła w `items.otb` niż w `Tibia.dat` świeci w edytorze światłem OTB, którego gracz nigdy nie zobaczy w kliencie; animacje z losowym startem synchronizują się sztucznie w klatce 0.
- **Rekomendacja naprawy**: Dla renderowania światła (`LightGatherer`) używać światła z `Tibia.dat`/`appearances.dat` (zachowując światło OTB co najwyżej jako metadane inspektora) oraz respektować sentinel `start_frame == 255` (deterministyczny hash pozycji kafelka).

---

## 5. Zweryfikowane rozbieżności — P2 (Drobne / Edge cases)

### `P2-01` — Rozbieżności wewnętrzne `ChunkRenderingStrategy::renderCached()` vs `renderDynamic()`
- **Dowody**: `ChunkRenderingStrategy.cpp:163-164,313-333,397-402`, `TerrainPass.cpp:109-114`, `Core/Config.h:50` (`ANIMATION_ZOOM_THRESHOLD = 0.2f`): `computeViewKey` haszuje surowe flagi `animate_items`/`animate_creatures` zamiast wartości przyciętych przez zoom/LOD — poniżej 20% zoomu `renderCached()` trzyma ostatnią klatkę w środku cyklu, a `renderDynamic()` wraca do klatki 0. Ponadto `TileRendererDiagonal.cpp:74-84,128-335` przełącza między per-tile `queueTile()` (brak stworzeń) a 4-etapowym przekątnym renderowaniem (gdy na przekątnej jest stworzenie), co zmienia wzajemną okluzję `OnTop` i przekierowuje niegruntowy `isBlockingMultiTileCommon` z `tile.ground` z `GroundRenderer` (`ground_alpha`) do `ItemRenderer` Stage D (`item_alpha`). Wreszcie pętle `OnTop` (`TileRenderer.cpp:336-355`, `TileRendererDiagonal.cpp:303-330`) omijają `queueResolvedItem`, pomijając `isInvalidOtbmItem()` i `ColorFilter::calculateItemColor`.
- **Naprawa**: Haszować efektywne (zoom-gated) flagi animacji w `computeViewKey`, ujednolicić obsługę `OnTop` przez `queueResolvedItem` i zachować jednolitą ścieżkę sortowania okluzji.

### `P2-02` — Przypadek brzegowy mieszanych rozmiarów sprite'ów Protobuf (`width=1, height=1`) w `TileOcclusionRules` / `TilePartCollector`
- **Dowody**: Cross-check `#21` potwierdził, że `ProtobufToDatConverter.cpp:100-101` (`width = 1; height = 1`) jest **poprawne projektowo** (arkusze 64×32/32×64/64×64 mają 1 sprite ID, a wszystkie główne ścieżki odpytują `AtlasRegion` / `SpriteManager::getSpriteDimensions`). Pozostaje przypadek brzegowy w `Rendering/Tile/TileOcclusionRules.h:18-24,37-43` i `Application/Selection/TilePartCollector.cpp:160-166`: sprawdzają one wyłącznie **pierwszy niezerowy** wpis w `sprite_ids`. Jeśli obiekt Protobuf miesza sprite'y 32×32 i 64×64 między wzorcami/klatkami z 32×32 na początku, większe klatki zostaną błędnie zaklasyfikowane jako jednokafelkowe.
- **Naprawa**: Wyznaczać maksymalny rozmiar `(max_w, max_h)` po wszystkich niezerowych sprite'ach w definicji (lub sprawdzać wymiary aktualnie wybranego `sprite_id`).

### `P2-03` — `WallDecorationBrush` / `WallBrushRebuild` mogą rozbić ciągły prefiks `isOnBottom()` w `Tile::items_`
- **Dowody**: `Domain/Tile.cpp:319-331` (`addStackedItem`) i `Brushes/Helpers/AlignedBrushHelpers.cpp:45-54` zakładają ciągły prefiks `isOnBottom()` `[0..K)` i przerywają pętlę na pierwszym `!isOnBottom()`. Tymczasem `Brushes/Types/WallDecorationBrush.cpp:87` i `Brushes/Types/WallBrushRebuild.cpp:69-75` wstawiają dekorację bezpośrednio za ścianą (`index + 1`). Wstawienie dekoracji `order=0/3` między `[Wall1(2), Wall2(2)]` tworzy `[Wall1(2), Deco(0/3), Wall2(2)]`; dodanie kolejnej `Wall3(2)` zatrzymuje skan na `Deco`, dając `[Wall1, Wall3, Deco, Wall2]` → na 6 serwerach FIFO starsza `Wall2` przykrywa nowszą `Wall3`.
- **Naprawa**: Jeśli dekoracja nie jest `isOnBottom()`, nie wstawiać jej w środek prefiksu `isOnBottom()`, tylko delegować do `addStackedItem()`.

### `P2-04` — `ItemType::isContainer() == false` dla depozytów (`Depot`) i `RewardChest` (utrata dzieci w `ReplaceApplyService`, luki w filtrach)
- **Dowody**: Cross-check `#19` zawęził wpływ do **P2 (OTBM I/O jest bezpieczne**, bo `Item::isContainer()` w `Domain/Item.h:233`, `OtbmFastItemParser.cpp:395-452` i `OtbmWriterItems.cpp:360-371` sprawdzają bezpośrednio `container_items`). Natomiast `Domain/ItemType.h:316-318` sprawdza `item_type == ItemTypeEnum::Container` (inaczej niż wszystkie 7 serwerów sprawdzających `group == ITEM_GROUP_CONTAINER`: `TVP:items.h:202`, `TFS-10.98:209`, `canary:items.hpp:112`, `crystal:122`). Dla depozytów (`2589..2592` OTB, `3497..3500` Canary/Crystal) i `RewardChest` (`19250`), `Services/Replace/ReplaceApplyService.cpp:235-237` usuwa zagnieżdżone przedmioty przy zamianie na ID depozytu, a `ItemCatalogService.cpp:283` / `MapSearchScanner.cpp:225,660` / `BrushTooltipCollector.cpp:112` wykluczają depozyty z filtrów kontenerów (wymuszając obejścia w 4 innych plikach).
- **Naprawa**: Zdefiniować `ItemType::isContainer()` jako `group == ItemGroup::Container || item_type == ItemTypeEnum::Container` (aktualizując test w `Tests/ItemDatabaseResolverTest.cpp:366`).

### `P2-05` — Priorytet kolidujących flag w niestandardowych assetach Protobuf oraz ignorowane przez serwery klucze XML
- **Dowody**: Cross-check `#18` potwierdził **0 kolizji** w obu stockowych `appearances.dat` (42 107 Canary / 43 392 Crystal obiektów) i **0/7** użyć w stockowych `items.xml`:
  - `alwaysOnTopOrder`: Canary (`items.cpp:206-212`) i Crystal (`items.cpp:203-209`) stosują `clip (1) > top (3) > bottom (2)`, a edytor (`ProtobufToDatConverter.cpp:146-148`, `ItemDefinitionResolver.cpp:290-298,548-561`) stosuje `clip (1) > bottom (2) > top (3)` i czyści `OnTop`.
  - `datGroup`: Edytor (`ItemDefinitionResolver.cpp:48-65`) stosuje `bank > podium > container > liquidcontainer > liquidpool`, a Canary (`items.cpp:175-184`) i Crystal (`items.cpp:172-181`) stosują `container > bank > liquidcontainer > liquidpool`.
  - Animacja: `ProtobufToDatConverter.cpp:118-127` zrównuje `Counted(loopCount=0)` z `Infinite` i przycina `defaultStartPhase` do `127`. (Na plus: `AppearancesCodec.cpp:361` dekoduje pole 8 `SpecialMeaningAppearanceIds = 51442`, wyprzedzając `.proto` Canary/Crystal.)
  - Klucze XML: `IO/ItemXmlReader.cpp:195,283-288,324` + `ItemDefinitionResolver.cpp:74-105,438-443,469` akceptują RME/OTClientowe `alwaysontop`, `toporder`, `lightlevel`, `lightcolor`, `northalt`/`westalt`/`*ex`, których **0/7 serwerów** nie parsuje z XML.
- **Naprawa**: Wyrównać kolejność `if` w `ItemDefinitionResolver.cpp` (`clip > top > bottom` oraz `container > bank`) i oznaczać nieobsługiwane przez serwery klucze XML w logach debug.

### `P2-06` — Niegruntowy inline `OTBM_ATTR_ITEM` + gruntowy `OTBM_ITEM` degraduje grunt; `addItemDirect` dla nieznanych itemów omija sortowanie warstw
- **Dowody**:
  - Dla wejścia `[OTBM_ATTR_ITEM(X), OTBM_ITEM(G)]` (`X` nie-grunt, `G` grunt), `OtbmFastTileParser.cpp:35` i `OtbmTileItemPlacement.h:51,66` widzą `tile.getItemCount() > 0` i wrzucają `G` do `tile.items_` (zamiast `tile.ground_`), podczas gdy wszystkie 7 serwerów ustawiają `tile->ground = G`.
  - Nieznane itemy dodawane przez `tile.addItemDirect()` (`IO/Otbm/OtbmFastTileParser.cpp:124,142,185`) omijają sortowanie warstw, a nieznane **inline** itemy (`hasRawInlineBytes`) są przy zapisie wyciągane przed wszystkie węzły dzieci w `IO/Otbm/OtbmWriter.cpp:167-176` (zmieniając ich kolejność względem wcześniejszych dzieci i powodując crash Canary/Crystal z `P0-06`).
- **Naprawa**: Pozwolić `DecideOtbmTileItemPlacement` na umieszczenie pierwszego gruntu w `tile.ground_` nawet gdy `has_items == true` (`!has_ground && incoming_is_ground`).

### `P2-07` — `OTBM_TILEFLAG_REFRESH` (`1 << 5`, TVP) bez pędzla, czyszczenia i zerowania na domkach
- **Dowody**: Choć flaga przechodzi round-trip (`Domain/Tile.h:27`, `OtbmWriter.cpp:110`), `Brushes/BuiltinBrushSet.cpp:153-156` zwraca `nullptr`, `Services/Map/MapCleanupService.cpp:185-208` pomija `Refresh` w `kSpecialMask`, a `Brushes/Types/HouseBrush.cpp:69` nie czyści `Refresh` (w przeciwieństwie do `TVP-main/src/house.cpp:24`: `tile->resetFlag(TILESTATE_REFRESH)`).
- **Naprawa**: Dodać `Refresh` do `kSpecialMask`, zerować go w `HouseBrush.cpp:69` i rozważyć wystawienie pędzla dla profilu TVP.

### `P2-08` — Emisja pustych kafelków spawn-only do OTBM oraz zachowywanie pustych `<spawn>`/`<monster>`
- **Dowody**: `Domain/TileOps.cpp:24-37` (`hasSerializableContent()`) zwraca `true` dla kafelków z samym `spawn`/`creature` (w tym auto-tworzonych w `IO/SpawnXmlReader.cpp:506-510`), więc `OtbmWriter.cpp:75-100` emituje puste `OTBM_TILE` (usuwane przez Canary/Crystal). Ponadto `IO/SpawnXmlWriter.cpp:157-160` zapisuje puste węzły `<spawn>` (unified) i `<monster>` (split), generujące `[Warning] Empty spawn...` na wszystkich 7 serwerach (`TVP:118`, `TFS-8.0/8.60:75`, `TFS-10.98:54`, `TFS-ZONES:59`, `canary:63`, `crystal:79`).
- **Naprawa**: Wykluczyć czysto spawn-only kafelki z `hasSerializableContent()` (spawny żyją w XML, nie w OTBM) oraz pomijać puste kontenery `<spawn>`/`<monster>` przy zapisie XML (lub dać opcję czyszczenia).

### `P2-09` — `Tile::hasSerializableContent()` ignoruje `CanaryZoneStore`/`TfsZoneStore` przy duplikatach kafelków
- **Dowody**: `Domain/TileOps.cpp:24-37` nie sprawdza magazynów stref (a `OtbmFastTileParser.cpp:341` usuwa bit `kTfsZoneFlag` przed `orMapFlags`), więc kafelek zawierający tylko strefy zwraca `false`. Przy duplikacie w obrębie `TileArea` (`OtbmFastTileParser.cpp:299-313`) lub między `TileArea` (`OtbmFastMetaParser.cpp:259-280`) kafelek #2 nadpisuje #1, ale strefy z #1 pozostają w `batch.*_zone_tiles`, scalając listy obu kafelków. Zgadza się to z addytywnym `Zone::addPosition()` w Canary/Crystal (`canary:iomap.cpp:226-236`, `crystal:321-331`), ale odbiega od `TFS-ZONES-main/src/iomap.cpp:283-295,355` (last-tile-wins gubi strefy #1) oraz własnej reguły edytora `first-non-empty-wins`.
- **Naprawa**: Uwzględnić dane strefy przy wykrywaniu niepustego duplikatu (albo wyrównać politykę duplikatów z serwerami — por. `P2-16`).

### `P2-10` — Miasta (`Towns`) i limity stringów Canary/Crystal (8192 B, brak unescape `0xFD`, nieznane atrybuty `MapData`)
- **Dowody**:
  - `IO/Otbm/OtbmFastMetaParser.cpp:48-68` zachowuje pierwszy duplikat `town_id` i odrzuca pustą nazwę lub `(x==0 || y==0 || z>15)`, podczas gdy wszystkie 7 serwerów nadpisują duplikat (last-wins) i dopuszczają pustą nazwę/`(0,0,0)` (`TVP:724-755`, `TFS-10.98:376-418`, `canary:263-287`, `crystal:358-382`).
  - `UI/Dialogs/EditTownDialog.cpp:35,55,138,304,358-373` ogranicza Town ID do `1..65535` (mimo `uint32_t` w OTBM).
  - `canary-main/src/io/filestream.cpp:42-56` i `crystalserver-main/src/io/filestream.cpp:112-126` odrzucają stringi `>= 8192` B **bez przesuwania `m_pos`** (desynchronizacja strumienia; edytor pozwala do `65535` B w `OtbmWriterEntry.cpp:40,235,269`) oraz nie od-escapują `0xFD` wewnątrz treści stringów (bezpieczne dla UTF-8, psuje surowe bajty Latin-1 `0xFD..0xFF`).
  - Nieznany atrybut `MapData` na Canary (`iomap.cpp:94-126`) / Crystal (`175-207`) kończy pętlę `stream.back(); end = true;`, prowadząc do mylącego wyjątku `"Could not read towns node."` (edytor nie emituje `2`, więc realny błąd dotyczy wyłącznie TFS/TVP z `P0-08`).
- **Naprawa**: Dla profili Canary/Crystal ostrzegać o stringach OTBM `>= 8192` B (oraz nie-UTF-8 `0xFD..0xFF`), dostosować politykę duplikatów miast i znieść limit 65535 w `EditTownDialog`.

### `P2-11` — Drobne rozbieżności Houses / Spawns / Sidecars
- **Dowody**:
  - **TVP `OTBM_ATTR_HOUSEDOORID (14)`**: `TVP-main/src/item.cpp:1016-1021` pomija `14`, a `TVP-main/src/tile.cpp:1699-1700` przydziela `nextEmptyDoorId = 1000++` (TFS/Canary/Crystal czytają `u8` normalnie).
  - **`OTBM_HOUSETILE` z `houseId == 0`**: Edytor ignoruje (`OtbmFastTileParser.cpp:284-287`), a serwery wywołują `addHouse(0)` (Canary/Crystal tworzą widmowy `House(0)`).
  - **Brak atrybutów `Ext*File` w OTBM**: Gdy przeciążenie `const` (`MapSavingService.cpp:164-169`, por. `P1-10`) pominie atrybuty `Ext*File`, wszystkie 7 serwerów sięgają po fallback `MAP_NAME + "-spawn.xml"` / `"-house.xml"` bez prefiksu `data/world/` (`TVP:iomap.h:119-144`, `TFS-10.98:96-119`, `canary:iomap.hpp:35-88`, `crystal:43-96`), co zawodzi przy samej nazwie mapy w `config.lua`.
  - **Unified `<spawns>` bez atrybutu `z` na stworzeniach**: `IO/SpawnXmlWriter.cpp:54-56` zapisuje `z` tylko w trybie split (nieszkodliwe dla wszystkich 7 serwerów, ale odbiega od konwencji RME/TFS XML). Plik `*-waypoint.xml` (`MapSavingService.cpp:146-154`) jest wyłącznie funkcją edytora/RME (ignorowaną przez wszystkie 7 serwerów).
- **Naprawa**: Zawsze zapisywać jawne `Ext*File` dla zapisywanych sidecarów w obu przeciążeniach `MapSavingService::save` oraz dodać opcjonalny `z` w unified `<spawns>` dla zgodności z narzędziami zewnętrznymi.

### `P2-12` — Domyślne ustawienia nowych map w `clients_templates.toml` i `ChunkedMap::createNew`
- **Dowody**: `clients_templates.toml:94-110` ustawia dla `7.70` `otbmVersions = [1]` (`raw = 0 = V1`, odrzucane przez `TVP-main/src/iomap.cpp:48-55`, którego mapa ma `ver=2, items=2.7`); `Domain/ChunkedMap.cpp:229-232` (3-argumentowe `createNew`) wpisuje `items = 1.1`; `clients_templates.toml:1510-1540` (`12.86-dat`/`12.86-assets`) wpisują `otbMajor = 0, otbId = 0`; brak osobnego wpisu szablonu `15.30` dla Crystal Server.
- **Naprawa**: Zaktualizować szablony `7.6`–`7.92` (`otbmVersions = [3]` / `raw = 2`), dodać wpis `15.30` (`otbMajor = 4, otbId = 4`) oraz usunąć twarde `1.1` z `ChunkedMap::createNew`.

### `P2-13` — `OTBM_ROOTV1` (`1`) odrzucany przez parsery edytora
- **Dowody**: `IO/Otbm/OtbmReaderHeader.cpp:35-39` i `IO/Otbm/OtbmFastReader.cpp:135-136` wymagają `root_type == 0`, podczas gdy wszystkie 7 serwerów definiują i akceptują zarówno `0`, jak i `OTBM_ROOTV1 = 1` (`canary/src/io/iomap.cpp:60`, `world_snapshot.cpp:691`, `crystal/src/io/iomap.cpp:137`, TFS/TVP).
- **Naprawa**: Akceptować `root_type == 0 || root_type == 1` w `OtbmReaderHeader.cpp` i `OtbmFastReader.cpp`.

### `P2-14` — Atrybuty itemów TVP `23..28` nieparsowane jako `u16`
- **Dowody**: `TVP-main/src/iomap.h:38-43` i `src/item.cpp:945-990` definiują atrybuty `23..27` (`KEYNUMBER`, `KEYHOLENUMBER`, `DOORQUESTNUMBER`, `DOORQUESTVALUE`, `DOORLEVEL`, plus `28 = CHESTQUESTNUMBER`) jako `uint16_t` (2 B). W realnym `TVP-main/data/world/map.otbm` występują >100 razy w pierwszych 100k obszarów. `IO/Otbm/OtbmFastItemParser.cpp:372-389` traktuje je jako nieznane (`default:`), wchłaniając wszystkie kolejne atrybuty itemu jako opaque i spamując ostrzeżenia (bajtowo przechodzą round-trip, ale ukrywają późniejsze atrybuty jak `ActionId`/`Text`).
- **Naprawa**: Dodać parsowanie 2-bajtowych atrybutów `23..28` do `readKnownOpaqueItemAttr` (lub dedykowanych pól) w `OtbmFastItemParser.cpp`.

### `P2-15` — `OtbmIdConverter::convert()` nie sprawdza `reader->isOk()` po przejściu pliku
- **Dowody**: `IO/Otbm/OtbmIdConverter.cpp:475-496` weryfikuje tylko `ctx.error` i `writer.isOk()`, nigdy `reader->isOk()`. Na uciętych lub uszkodzonych plikach wejściowych `NodeFileReader` ustawia błąd `PrematureEnd`/`SyntaxError` i kończy pętlę, a konwerter zapisuje ucięty wynik i zwraca `success = true`.
- **Naprawa**: Sprawdzić `if (!reader->isOk())` przed uznaniem konwersji za udaną i usunąć niepełny plik wynikowy.

### `P2-16` — Drobne rozbieżności `OtbmReaderHeader` vs `OtbmFastReader` oraz polityka duplikatów kafelków
- **Dowody**:
  - Brakujący węzeł `OTBM_MAP_DATA`: `OtbmReaderHeader.cpp:80-89` zwraca `success = true`, a `OtbmFastReader.cpp:161-165` zwraca błąd (`"No map data node found"`).
  - Puste `OTBM_ATTR_DESCRIPTION` (`""`, obecne w realnym `crystalserver-main/data-crystal/world/world.otbm`): `OtbmReaderHeader.cpp:130-131` i `OtbmFastMetaParser.cpp:155-156` wpisują `""` do `descriptions` i zerują `description`, podczas gdy `ChunkedMap::addDescription` (`Domain/ChunkedMap.cpp:208`) odrzuca `""`.
  - Polityka duplikatów kafelków: `OtbmFastTileParser.cpp:299-307` i `OtbmFastMetaParser.cpp:259-277` stosują **first-non-empty-wins** (zgodnie z TVP `replaceExistingTiles = false`), a TFS 8.0/8.60/10.98/ZONES (`map.setTile`), Canary i Crystal (`floor->setTileCache`) stosują **last-tile-wins**.
- **Naprawa**: Wyrównać obsługę brakującego `OTBM_MAP_DATA` i pustych opisów między `OtbmReaderHeader` a `OtbmFastReader` oraz udokumentować (lub uzależnić od profilu) politykę duplikatów.

### `P2-17` — Drobne niezgodności OTB, `Tibia.dat` i `items.xml`
- **Dowody**:
  - **OTB**: `OtbFlags::LookThrough = 1u << 27` (`IO/OtbReader.h:37,41`) jest błędnie nazwane i nieużywane (bit 23 `IgnoreLook` poprawnie mapuje serwerowy `FLAG_LOOKTHROUGH = 1 << 23`, a bit 27 to w TFS 10.98/ZONES `FLAG_AMMO`).
  - **`Tibia.dat`**: Martwe gałęzie `NPC_SALE_DATA`, `CHANGER`, `PODIUM` (`CanonicalFlags.h:61-63`, `DatReaderBase.cpp:259-275`) bez bajtów w `FLAG_TABLE_GEN1..6`; nieznane flagi DAT tylko logują ostrzeżenie zamiast przerywać odczyt (ryzyko cichej desynchronizacji przy fladze z payloadem, w przeciwieństwie do RME Redux `dat_item_parser.cpp:200`).
  - **`items.xml`**: `parseBoolStr()` (`IO/ItemXmlReader.cpp:44-47`) akceptuje tylko `"1"`/`"true"`, więc `allowdistread="4"` z Crystal (`134`, `2027`, `2028`, `2031`, `2032`) daje `false` zamiast `true` (`crystalserver-main/src/utils/tools.cpp:1157-1164` `booleanString`); `fromid > toid` (`ItemXmlReader.cpp:375-380`) zamienia granice zamiast no-op; duplikaty XML działają last-wins vs first-wins (0 duplikatów w stockowych XML); `parseIdAttrU16` (`ItemXmlReader.cpp:49-59`) limituje ID do `65535` (obecny max Crystal to `54 751`); wielokrotne `floorchange` robi OR (`ItemXmlReader.cpp:133-144`, zgodne z TFS/TVP dla ramp `1553,1555,1557,1559`, podczas gdy Canary/Crystal nadpisują `=`).
- **Naprawa**: Zaktualizować nazwę `OtbFlags::Ammo`, dostosować `parseBoolStr()` do reguł serwerowych (nie-`"0"`/`"false"`/`"no"`), oraz dodać ścisły tryb abortu przy nieznanych flagach DAT.

---

## 6. Zweryfikowana parzystość (bez rozbieżności) i rozstrzygnięcia cross-checków

### Obszary o potwierdzonej pełnej parzystości (Baseline PASS)

| Obszar | Zweryfikowane szczegóły |
| --- | --- |
| **Standardowa kolejność `downItems` (`alwaysOnTopOrder == 0`)** | **PASS na 7/7 standardowych ścieżek**: Edytor zapisuje `[A, B]` w przód (`Tile.cpp:310,333`, `OtbmWriter.cpp:184-193`); wszystkie 7 serwerów czytają `[A, B]` w przód, wstawiają LIFO (`getBeginDownItem()` → `[B, A]`), wysyłają `[B, A]` w `GetTileDescription`, a klient rysuje od dołu → `B` na wierzchu `A` (jedynym wyjątkiem serwerowym jest profil Canary `GetCipsoft860TileDescription` z `P1-01`). |
| **Przeplatanie order-3 z order-0 w OTBM & hydracja `BasicTile`** | Bezpieczne na 7/7: serwery partycjonują `topItems` (`1 < 2 < 3`) i `downItems` (`0`) w `internalAddThing`; Canary/Crystal hydrują `BasicTile` w dokładnej kolejności OTBM (`isStatic` zawsze `false`). |
| **TVP `tileOldschoolItemStacking`** | Zweryfikowany **brak wpływu** na kolejność stosowania mapy (`TVP-main/src/game.cpp:1388-1394` wyłącza jedynie częściowe łączenie stosów >100 podczas `internalMoveItem`). |
| **4-bajtowa sygnatura Magic (`"OTBM"` / `00 00 00 00`)** | Akceptowana przez wszystkie 7 serwerów i wszystkie 3 parsery edytora; przełącznik `use_otb_magic` i zachowanie sygnatury w `OtbmIdConverter` działają poprawnie. |
| **Kompresja GZIP (wire framing)** | `GzipCodec.cpp` (`16 + MAX_WBITS`, obsługa złączonych członów, limit 2 GiB, inkrementalny podgląd nagłówka) oraz strumieniowy `NodeFileWriter.cpp` w 100% zgodne z Crystal Server (`gzopen`/`gzread`) — `world.otbm` (53.4 MB → 190.1 MB) dekompresuje się bezbłędnie. |
| **Struktura węzłów OTBM i escape `0xFD`/`0xFE`/`0xFF`** | Układy binarne `TileArea`, `Tile`, `HouseTile`, `Item`, `Towns`/`Town`, `Waypoints`/`Waypoint`, `TileZone`, zagnieżdżone kontenery oraz szerokości standardowych atrybutów (`4, 5, 6, 7, 8, 10 [DEPOT_ID=u16], 12, 14, 15, 16..22, 128` z typami `1..5`) w 100% zgodne ze wszystkimi obsługującymi je serwerami. |
| **Maski flag kafelka (`0..5`), `TFS-ZONES` i zapis `Canary` stref** | Bity `PZ=1<<0 .. Refresh=1<<5` zgodne 7/7; wire layout `TFS-ZONES` (`0x0040` + null-terminated `u16[]`, bez sidecara XML) zgodny 1:1 z `TFS-ZONES-main`; zapis `OTBM_TILE_ZONE (19)` (`[u16 count][u16...]`, 476 zweryfikowanych węzłów w Crystal) i schemat zapisu `*-zones.xml` zgodne z Canary i Crystal. |
| **Pola XML domków, separatory ścieżek i waypointy V1/V2** | `houseid`, `name`, `entryx/y/z`, `rent`, `townid`, `size`, `guildhall`, `clientid`, `beds` (`-1` pomijane = bez limitu) zgodne z serwerami; `SidecarPathUtils.h` normalizuje `\` → `/` i blokuje path traversal; V1/V2 poprawnie pomijają inline waypointy (`headerVersion <= 1`). |
| **Format binarny OTB, haki `HookEast`/`HookSouth` i schemat Protobuf** | Atrybuty i bity OTB `0..20, 22..26` w `OtbReader.cpp`, end-to-end mapowanie haków `HookEast`/`HookSouth` (mimo odwróconych nazw pól wewnętrznych), pola Protobuf `1..56, 58..64, 70..72, 100` (`corpse`, `showOffSocket`, `upgradeClassification`, `weaponType`, `expire*`) oraz tryb Direct ClientID (`server_id == client_id == dat.id`) są w pełni zgodne. |
| **Progi stackable, elewacja (24 px) i shadery `tile_batch`/`sprite_batch`** | Progi liczników (`<=1, 2, 3, 4, <10, <25, <50, >=50` → `0..7`), rozkład wzorców, cap `MAX_TILE_ELEVATION = 24.0f`, brak elewacji na `OnTop` oraz pełna identyczność shaderów `tile_batch` i `sprite_batch` zostały potwierdzone. |

### Rozstrzygnięcia sporów i doprecyzowań z cross-checków (`#17`–`#21`)

| Temat z cross-checku | Pierwotna teza | Werdykt po niezależnej weryfikacji | Kanoniczne ID |
| --- | --- | --- | --- |
| **`ProtobufToDatConverter` `width=1, height=1`** (`#10` vs `#21`) | Podejrzenie błędnej okluzji wielokafelkowej w trybie Protobuf. | **Obalone (bezpieczne projektowo)**: arkusze 64×64 mają 1 sprite ID, a wszystkie główne ścieżki pytają o wymiary pikselowe `AtlasRegion` / `ProtobufSpriteStore`. Pozostał drobny przypadek brzegowy mieszanych rozmiarów w pierwszym niezerowym sprite'cie → **P2**. | `P2-02` |
| **`FLAG_TABLE_GEN3` brak `0x16 DONT_HIDE`** (`#10` vs `#21`) | Oznaczone jako `P0` w `#10`. | **Obniżone do `P1` (tylko Ingame Preview)**: brak korupcji strumienia (`DONT_HIDE` ma 0 bajtów payloadu), a `isDontHide()` jest używane wyłącznie przez `FloorVisibilityCalculator.cpp:105`. | `P1-17` |
| **`ITEM_GROUP_DEPRECATED` (734 itemów)** (`#10` vs `#21`) | Oznaczone jako `P1` w `#10`. | **Podniesione do `P0`**: wszystkie 5 serwerów OTB zwracają `nullptr` z `Item::CreateItem` i przerywają ładowanie mapy, a edytor rysuje je bez żadnego znacznika błędu. | `P0-15` |
| **`ItemType::isContainer()` dla depozytów** (`#10` vs `#19`) | Oznaczone jako `P1` w `#10`. | **Obniżone do `P2` (tylko Replace/filtry)**: OTBM I/O i `Item::isContainer()` są całkowicie bezpieczne (sprawdzają bezpośrednio `container_items`); błąd usuwa dzieci wyłącznie przy `ReplaceApplyService.cpp:236`. | `P2-04` |
| **Wiele gruntów `[G1, G2]` na jednym kafelku** (`#11` vs `#19`, `#21`) | `#11` twierdził, że wszystkie 7 serwerów robią last-ground-wins. | **Częściowo obalone i doprecyzowane (`P1`)**: na 5 serwerach OTB w `OTBM_HOUSETILE` lub `[G1, X, G2]` (`tile != nullptr`) wygrywa **pierwszy grunt (`G1`)** z wyciekiem pamięci `G2` (`if (!ground)` w `Tile::internalAddThing`). Last-ground-wins zachodzi na Canary/Crystal oraz OTB non-house bez pośrednich itemów. | `P1-04` |
| **Kolejność order 1/2 na canvas vs `IngamePreviewTilePass`** (`#7` vs `#19`) | Różnica między głównym canvasem a Ingame Preview. | **Potwierdzone i eskalowane do przyczyny źródłowej (`P1`)**: `TileActionService.cpp:145-200` (Browse Tile swap/move) w ogóle nie waliduje `ItemStackTier`; dodatkowo `IngamePreviewTilePass` wydziela w Stage 1 tylko jednokafelkowe płaskie bordery order 1. | `P1-03` |
| **`CanaryZoneCodec` `.tmp.<pid>-zones.xml`** (`#11` vs `#20`) | Zapis tymczasowej ścieżki do atrybutu `24`. | **Potwierdzone i doprecyzowane (`P1`, `P0` na przeciążeniu `const`)**: linia `CanaryZoneCodec.cpp:143` (nie `150`); zapis z GUI jest zamaskowany przez mutowalne `MapSavingService::save` pre-populujące `zone_file`, ale publiczne przeciążenie `const` / bezpośredni staged `OtbmWriter::write` psuje atrybut `24`. | `P1-10` |
| **`FluidColorMap` 2 obozy vs 3 dialekty** (`#7` vs `#9`, `#18`) | `#7` wyróżniał 2 obozy (OTServ vs CipSoft). | **Doprecyzowane do 3 odrębnych dialektów (`P0`)**: TFS bit-packed (`0..43`), TVP 7.72 sekwencyjne (`0..12`, `>=13 → 0`) i Canary/Crystal sekwencyjne (`0..20` wysyłane wprost). Odkryto też sygnał detekcji w `items.xml` (`id < 100`, obecnie porzucane przez `ClientDataService.cpp:290`). | `P0-07` |
| **Dual `bottom`+`top` tie-break i linie `items.cpp`** (`#7`, `#9`, `#10`, `#18`) | Rozbieżne numery linii (`206-212` vs `216-222`). | **Zweryfikowane bezpośrednio w źródłach (`P2`, 0 kolizji w stockowych `appearances.dat`)**: dokładne linie to `canary-main/src/items/items.cpp:206-212` oraz `crystalserver-main/src/items/items.cpp:203-209` (`clip > top > bottom`). | `P2-05` |
| **Linia `>=` w `forgottenserver-10.98-main/src/tile.cpp`** (`#7` vs `#9`) | `#7` podawał `:1384`, `#9` podawał `:1381`. | **Zweryfikowane bezpośrednio w źródle (`P1` — quirk serwerowy)**: dokładna linia to `forgottenserver-10.98-main/src/tile.cpp:1381`. | `P1-01` |

---

## 7. Proponowany plan napraw w falach (gotowy pod implementacyjny `/swarm`)

Każdy strumień roboczy poniżej ma **rozłączny zbiór plików**, co umożliwia równoległą realizację w ramach `/swarm` bez konfliktów edycji.

### Fala 1 (Wave 1 — Krytyczne P0: bezpieczeństwo ładowania serwerów i brak utraty danych)

| Strumień (Worker) | Naprawiane ID | Własność plików (rozłączna) | Kluczowy zakres zmian |
| --- | --- | --- | --- |
| **W1-A: OTBM Writer & Dialect Core** | `P0-01`, `P0-02`, `P0-03`, `P0-04`, `P0-06`, `P0-08` *(część writer)*, `P0-17` | `Domain/OtbmVersion.h`, `Domain/MapFormatProfile.h`, `IO/Otbm/OtbmWriterEntry.cpp`, `IO/Otbm/OtbmWriter.cpp`, `IO/Otbm/OtbmWriterItems.cpp`, `IO/Otbm/OtbmReaderHeader.cpp`, `IO/Otbm/OtbmFastReader.cpp`, `IO/Otbm/OtbmIdConverter.cpp`, `Application/MapOperationCreateAndSec.cpp` | Bezwarunkowy `OTBM_WAYPOINTS` dla `V3+`; fallback pustego `OTBM_ATTR_DESCRIPTION` gdy 0 atrybutów `MapData`; `OtbmVersion::V6 = 5` bez downgrade'u; profilowane możliwości atrybutów itemów (Canary `{4..8,10,14,15,22,128}`, Crystal bez `128`, TVP/TFS bez kolizji `40`/`41`/`128`); `opaqueAttributes` kafelka **po** `OTBM_ATTR_ITEM` + max 1 `OTBM_ATTR_ITEM` na Canary/Crystal; usunięcie emisji `ExtZoneFile` bez aktywnego kodeka; nagłówek `items >= 3` dla Canary. |
| **W1-B: Fluid Dialects & Podium Parity** | `P0-05`, `P0-07` | `Domain/FluidColorMap.h`, `Domain/Item.h`, `Utils/PatternCalculator.h`, `Rendering/Tile/PodiumRenderer.cpp`, `UI/Widgets/Properties/PropertyFormWidgets.cpp`, `IO/Otbm/OtbmFastItemParser.cpp` *(podium + AttributeMap sync)* | `FluidDialect` (3 dialekty + detekcja z `items.xml` `id < 100`); `LookTypeEx` + domyślny kierunek South (`2`) + synchronizacja `AttributeMap` podium dla Canary w parserze i `PodiumRenderer`. |
| **W1-C: Item Definition Resolver & XML** | `P0-12`, `P0-13`, `P0-15`, `P0-16` | `IO/Loader/SourceFragments.h`, `IO/ItemXmlReader.cpp`, `Services/ItemDefinitionResolver.cpp`, `Domain/ItemType.h`, `Rendering/Tile/GroundRenderer.cpp`, `Rendering/Tile/ItemRenderer.h` *(oznaczenie Deprecated)* | Izolacja flag OTB od OR-owania z `Tibia.dat` (`datOwnsClassification == false`); pełna obsługa XML `movable`/`moveable`; przypisanie `item.wareId = dat.trade_as`; znacznik nieprawidłowego itemu dla `ItemGroup::Deprecated` + czyszczenie w `MapCleanupService`. |
| **W1-D: Houses, Spawns & Sidecar Detection** | `P0-08` *(część detektor)*, `P0-09`, `P0-10`, `P0-11` | `IO/MapFormatDetector.cpp`, `IO/Zones/CanaryZoneCodec.cpp`, `IO/HouseXmlWriter.cpp`, `IO/SpawnXmlReader.cpp`, `IO/SpawnXmlWriter.cpp`, `Services/Map/SpawnValidatorService.cpp`, `Services/Map/MapCleanupService.cpp` | Pomijanie 0-tile domków w `HouseXmlWriter` i ich czyszczenie; pełne parsowanie/round-trip `<tvpspawn>` i `<monsters>`; profilowany limit `spawntime >= 10s` dla TFS/TVP; blokada przypadkowej promocji TFS/TVP przez sąsiednie `-npc.xml`/`-zones.xml`. |
| **W1-E: Visual Parity Guards (Houses & 10-Thing Cap)** | `P0-14`, `P0-18` | `Rendering/Passes/IngamePreviewTilePass.cpp`, `Services/Map/MapValidationService.*` *(lub nowy walidator)*, `Presentation/Overlays/*` | Limit 10 rzeczy (`MAX_STACKPOS = 10`) w `IngamePreviewTilePass`; ostrzeżenia/walidacja dla kafelków >10 obiektów oraz ruchomych itemów / łóżek / śmietników na `HOUSETILE`. |

### Fala 2 (Wave 2 — Istotne P1: semantyka stosu, round-trip, metadane i workflow)

| Strumień (Worker) | Naprawiane ID | Własność plików (rozłączna) | Kluczowy zakres zmian |
| --- | --- | --- | --- |
| **W2-A: Stack Order & Tile Invariants** | `P1-01`, `P1-02`, `P1-03`, `P1-04` | `Domain/Tile.cpp`, `Services/Properties/TileActionService.cpp`, `IO/Otbm/OtbmTileItemPlacement.h`, `Rendering/Map/TileRenderer.cpp`, `Rendering/Map/TileRendererDiagonal.cpp` | Poprawka wstawiania `isOnTop()` borderów w `Tile::addBorderItem`; walidacja `ItemStackTier` w `TileActionService`; partycjonowanie order 1 przed 2 w głównym canvasie; naprawa wielokrotnych gruntów `[G1, G2]`; opcjonalny tryb podglądu `Tfs1098LifoTopItems`. |
| **W2-B: OTBM Round-Trip, GZIP UI & Saving API** | `P1-05`, `P1-06`, `P1-07`, `P1-08`, `P1-09`, `P1-10` | `IO/Otbm/OtbmFastTileParser.cpp`, `IO/Otbm/OtbmFastItemParser.cpp`, `IO/Otbm/OtbmWriterItems.cpp`, `Services/Map/MapSavingService.cpp`, `Services/Properties/MapPropertyService.cpp`, `UI/Dialogs/MapPropertiesDialog.cpp` | Domyślny `subtype = 0` dla pustych fluidów/splashy; `supports_charges` dla `4.4` i TVP/TFS 8.0; wypełnianie `MapVersion` w `OtbmFastReader`; zachowanie przepełnionych `AttributeMap` na 2. zapisie; przełącznik GZIP w UI; przekazanie `logical_output_path` w `MapSavingService` (likwidacja `.tmp.<pid>-zones.xml` na przeciążeniu `const`). |
| **W2-C: Zones, Flags, Spawns & Waypoints** | `P1-11`, `P1-12`, `P1-13`, `P1-14`, `P1-15`, `P1-16` | `Brushes/Types/FlagBrush.cpp`, `Brushes/Types/HouseBrush.cpp`, `Domain/Zones/CanaryZoneStore.cpp`, `IO/ZonesXmlReader.cpp`, `IO/Otbm/OtbmFastOpaqueParser.cpp`, `IO/Otbm/OtbmFastMetaParser.cpp`, `IO/WaypointXmlReader.cpp`, `Domain/ChunkedMapEntities.cpp`, `IO/SpawnXmlReader.cpp`, `IO/SpawnXmlWriter.cpp` | Wzajemne wykluczanie `PZ`/`NoPvp`/`PvpZone`; blokada strefy `"default"` i spójny case-sensitivity + poprawne ostrzeżenie `OTBM_TILE_ZONE`; `direction = 0` (North) i TVP parent `direction`; spawny `z == centerz` + zachowanie `radius == -1` i `> 30`; `weight` opcjonalny (domyślnie `1`) i blokada duplikatów nazw w split spawns; case-sensitive waypointy. |
| **W2-D: DAT Gen 3, OTB Groups, XML & Protobuf Metadata** | `P1-17`, `P1-18`, `P1-19`, `P1-20`, `P1-21`, `P1-22`, `P1-23`, `P1-24`, `P1-25`, `P1-26` | `IO/Flags/CanonicalFlags.h`, `IO/OtbReader.cpp`, `IO/ItemXmlReader.cpp`, `IO/Protobuf/ProtobufToDatConverter.cpp`, `Services/ItemDefinitionResolver.cpp`, `Services/ClientDataService.cpp` | Dodanie `0x16 DONT_HIDE` w `FLAG_TABLE_GEN3`; rozdzielenie `HasElevation` od `elevation > 0`; `ItemGroup::Charges`; odpięcie XML `speed` od gruntu; obsługa `allowpickupable`, `writeable`→`CanReadText`, `field`, brakujących `type`/`weapontype`/`slottype`/`wrap*`/`fluidsource` i `type="container"`→`ItemGroup::Container`; propagacja `wrapkit`/`dual_wielding`/`proficiency` i `clothes.slot` 11/12; re-resolving DAT przy XML `clientid`. |
| **W2-E: Rendering Parity Polish** | `P1-27`, `P1-28`, `P1-29`, `P1-30` | `Rendering/Tile/TileHookUtils.h`, `Rendering/Tile/TileIndicatorEmitter.h`, `Rendering/Light/LightGatherer.cpp`, `Rendering/Animation/ItemAnimation.cpp` | Wyłączenie `wall_hook_fallback` w Ingame Preview; oznaczanie kafelków bez gruntu jako blokujące + ostrzeganie o `flag-only` na Canary/Crystal; światło itemów z DAT w `LightGatherer`; obsługa `start_frame == 255`; sygnalizacja itemów transformowanych przez serwer / `clientId == 0`. |

### Fala 3 (Wave 3 — P2: edge cases, szablony i spójność wewnętrzna)

| Strumień (Worker) | Naprawiane ID | Kluczowy zakres zmian |
| --- | --- | --- |
| **W3-A: Render & Brush Internals** | `P2-01`, `P2-02`, `P2-03`, `P2-04`, `P2-07` | Zoom-gated view key i ujednolicenie `OnTop` w `ChunkRenderingStrategy`/`TileRenderer`; skan max wymiarów sprite'ów w `TileOcclusionRules`; naprawa prefiksu `isOnBottom()` w `WallDecorationBrush`; `ItemType::isContainer()` obejmujące `ItemGroup::Container` (depozyty); `OTBM_TILEFLAG_REFRESH` w `HouseBrush` i `MapCleanupService`. |
| **W3-B: OTBM & Sidecar Edge Cases** | `P2-06`, `P2-08`, `P2-09`, `P2-10`, `P2-11`, `P2-12`, `P2-13`, `P2-14`, `P2-15`, `P2-16` | Akceptacja `OTBM_ROOTV1 (1)`; parsowanie TVP atrybutów `23..28`; sprawdzanie `reader->isOk()` w `OtbmIdConverter`; wyrównanie `OtbmReaderHeader` vs `OtbmFastReader`; ostrzeżenie o stringach `>= 8192` B dla Canary/Crystal; limit `uint32_t` Town ID w `EditTownDialog`; wykluczenie spawn-only z `hasSerializableContent()` i pustych `<spawn>`; szablony `7.70 → V3` i `15.30` w `clients_templates.toml`. |
| **W3-C: Item Defs Minor Alignment** | `P2-05`, `P2-17` | Wyrównanie tie-break `clip > top > bottom` i `container > bank`; zmiana nazwy `OtbFlags::Ammo`; serwerowe `parseBoolStr()` dla `allowdistread="4"`; czyszczenie martwych gałęzi i opcja abortu w `DatReaderBase`. |

### Sugerowane testy regresyjne (CTest w `ImguiMapEditor/Tests/`)

1. **`OtbmRoundTripTests` / `OtbmParityRegressionTests`** *(Wave 1 & 2)*:
   - Zapis mapy OTBM `V3`/`V4` z 0 waypointów → asercja obecności pustego węzła `OTBM_WAYPOINTS` (`FE 0F FF`) (`P0-01`).
   - Zapis pustej mapy bez opisu i sidecarów → asercja niepustego `OTBM_MAP_DATA` (min. 3 bajty `01 00 00`) (`P0-02`).
   - Zapis pod profilem Canary (`ver=2`/`4`/`5`) i Crystal (`ver=2`/`4`) z `duration`, `tier`, `podium`, `AttributeMap`, `opaque` → asercja zgodności z białą listą `BasicItem::readAttr`, zachowania `raw_version=5`, oraz 2-krotnego zapisu przepełnionych `aid=70000`/`tier=300` (`P0-03`, `P0-04`, `P0-05`, `P1-08`).
   - Kafelek z `[OTBM_ATTR_ITEM(ground), UNKNOWN_ATTR(99)]` → zapis → odczyt: asercja zachowania gruntu i poprawnej kolejności (opaque **po** `OTBM_ATTR_ITEM`) (`P0-06`).
   - Zapis pustej fiolki/rozlania bez `OTBM_ATTR_COUNT` → asercja `count == 0` po reloadzie (`P1-05`).
   - Wywołanie `MapSavingService::save(path, const_map)` na mapie Canary bez `zone_file` → asercja braku `.tmp.` w atrybucie `24` (`P1-10`).
   - `OtbmFastReader::read()` → asercja wypełnionego `ChunkedMap::getVersion()` (`items_major`/`items_minor`) oraz akceptacji `OTBM_ROOTV1 = 1`, atrybutów TVP `23..28` i wykrycia uciętego pliku w `OtbmIdConverter` (`P1-07`, `P2-13`, `P2-14`, `P2-15`).
2. **`ItemDatabaseResolverTest`** *(Wave 1 & 2)*:
   - OTB `FLAG_STACKABLE=0`/`FLAG_ALWAYSONTOP=0` + DAT `stackable=1`/`onBottom=1` → asercja, że OTB zachowuje prymat (`P0-12`).
   - XML `movable="0"` / `moveable="0"`, `allowpickupable="1"`, `writeable="1"` + `maxtextlen="0"`, `speed="-12"`, `field="fire"`, `type="container"`, `weapontype="fist"` (`P0-13`, `P1-20`..`P1-24`).
   - Protobuf `market.trade_as_object_id → wareId`, `height { elevation: 0 } → HasElevation`, `wrapkit`/`dual_wielding`/`proficiency`, `clothes.slot` `11`/`12`, `FLAG_TABLE_GEN3` `0x16 → DONT_HIDE`, `ItemGroup::Charges` (`P0-16`, `P1-17`, `P1-18`, `P1-19`, `P1-25`).
   - `FluidColorMap` 3 dialekty (`TfsBitPacked`, `CipSoft772`, `CipSoftModern`) + autodetekcja z `items.xml` `id < 100` (`P0-07`).
3. **`ChunkedMapTests` / `BrushSmoke` / `WallBrushSmoke`** *(Wave 1 & 2)*:
   - `HouseXmlWriter` pomija domki 0-kafelkowe; `SpawnXmlReader`/`Writer` round-tripuje `<tvpspawn>`, `<monsters>`, `direction` default `0`, `radius=-1`/`35`, `weight="0"`; `CanaryZoneStore` odrzuca `"default"`; `FlagBrush` wymusza wykluczanie `PZ`/`NoPvp`/`PvpZone`; `Waypoint` zachowuje `"Boss"` i `"boss"` (`P0-09`, `P0-10`, `P0-11`, `P1-11`..`P1-16`).
   - `Tile::addBorderItem()` dla `isOnTop()` zachowuje rosnący `zOrder`; `TileActionService::planTileStackSwap()` blokuje zamianę między różnymi `ItemStackTier` (`P1-02`, `P1-03`).
   - `WallDecorationBrush` z nie-`isOnBottom()` dekoracją nie rozbija prefiksu `isOnBottom()` (`P2-03`).
