# Audyt parzystości `tibia-imgui-map-editor-parity` (`refactor/server-format-parity`) vs 10 serwerów referencyjnych Tibii (TFS 1.x / Canary / Crystal)

> **Audytowany stan:** worktree `E:/Github/tibia-imgui-map-editor-parity/` (branch **`refactor/server-format-parity`**, po Falach 1–4 z [`docs/server-parity-audit-report.md`](server-parity-audit-report.md)).
>
> **Zakres:** **10 serwerów** (`TFS 1.2 / 1.4 / 1.5+ / 1.8 / ZONES`, `Canary 15.25`, `Crystal 15.30`). Celowo **wyłączono** serwery i błędy powiązane z **Nostalrius/SRV**, **OTX2**, **TFS 0.3** oraz **TFS 0.4 (`3777`)**.
>
> **Zablokowane zasady produktowe i architektoniczne (niepodważane):**
> 1. **`OTBM_ATTR_ATTRIBUTE_MAP = 128`** oraz **`OtbmVersion::V6`** są świadomie i permanentnie **niewspierane**.
> 2. **Zjednoczona rodzina Protobuf (`ServerFamily::Canary` dla Canary + Crystal)** z niezależną flagą per-mapa `compress_gzip` (`1F 8B`); Canary/Crystal **nigdy** nie ładują `items.otb`, mają własne strefy `TILE_ZONE (19)` + `*-zones.xml` oraz 2 pliki spawn w nagłówku (`attr 11` `*-monster.xml` + `attr 23` `*-npc.xml`).
> 3. **Zero ładowania defaults przy ścieżkach użytkownika:** jeśli użytkownik wskazał własną ścieżkę (`items.xml`, `items.otb`, `creatures.xml` itd.), edytor nigdy nie ładuje ani nie miesza domyślnych plików z `data/<ver>/`.
> 4. **Spawn radius: zawsze `>= 1`, nigdy `-1` ani `0`:** brak możliwości tworzenia/ustawiania `-1` lub `0` w UI; albo jest spawn (`radius >= 1`), albo wcale.
> 5. **Minimalny `spawntime` = `10s` globalnie** w całym edytorze (niezależnie od serwera).
> 6. **Ścisły rozdział spawnów Monster vs NPC (Canary/Crystal):** potwory mają własny spawn, NPC własny — mieszane spawny lub NPC w spawnie potworów są wykrywane i automatycznie wydzielane do osobnego spawnu NPC.
> 7. **Celowo zachowane ulepszenia („Edytor mądrzejszy”):** FIFO dla równego `alwaysOnTopOrder` i kontenerów, `LastDuplicateTileWins`, blokada pustych/`(0,0,0)` miast i waypointów w UI, blokada `"Default"` case-insensitive w UI, zachowanie metadanych OTB `0x12`/`classification`/`FullGround`, poprawne kierunki haków `.dat`.

---

## 1. Podsumowanie wykonawcze

- **Zatwierdzone do wdrożenia:** **17 pozycji** (4 fale wdrożeniowe).
- **Świadomie odrzucone („Edytor mądrzejszy” / bloat jednego forka):** 11 pozycji (m.in. TFS 1.8 `OTB + TILE_ZONE 19`, `WIDE_ITEM_ID 0xFEFF`, `MapCache` LIFO / 2-ground / ruchome łóżka, brakujący `radius -> -1`, znoszenie `spawntime >= 10s`, 3 warianty `MAX_STACKPOS = 10`, 2-slotowy podgląd `P1-12` przy `0` wystąpieniach na realnej mapie 15.25).
- **Potwierdzone `OK` bez regresji po Falach 1–4:** brak emisji tagu `128`/`V6`, per-map GZIP (`1F 8B`), limity stringów `< 8192 B` i zakaz `0xFD..0xFF`, `appearances.dat` (tagi `1..64`), kierunek stosu `downItems`/`topItems >`, stackowalne runy (`P0-06`), `renderCached == renderDynamic`, shadery i slot `12` (`"npc"`).

---

## 2. Zatwierdzona lista zmian (17 pozycji)

| # | ID | Waga | Zakres i decyzja |
| :-: | :--- | :---: | :--- |
| 1 | **`P0-01`** | P0 | **Nie ładować defaults (`items.xml`, `creatures.xml`, fallback `items.otb`), gdy użytkownik wskazał własną ścieżkę.** (`MapLoadingClientData.cpp`, `MapLoadingSidecars.cpp`, `TilesetService.cpp`) |
| 2 | **`P0-02`** | P0 | **`OtbmIdConverter`:** filtrowanie atrybutów pod `target_rules` (zapobiega `IOMapException` w Canary/Crystal) + przemapowanie płynów `Tfs <-> Canary` przez `Domain::translateFluidId`. |
| 3 | **`P0-03`** | P0 | **Guard nagłówka 8.00:** `Warning` w `MapParityValidator`, gdy `ver.items_major > client_otb_major` lub `8.00 && minor < 7` (bez blokowania `TFS-1.5-8.0` `3.3`). |
| 4 | **`P1-01`** | P1 | **Naprawa guarda `items.otb`:** sprawdzać też `parent_path().parent_path() / "items.otb"` i objąć `Protobuf` oraz `DAT` (`ClientDataService.cpp:277-286`). |
| 5 | **`P1-02`** | P1 | **`OtbmFastItemParser`:** `ATTR_COUNT (15)` na niestackowalnych z ładunkami ma ustawiać również `item.charges` (wszystkie 10 serwerów). |
| 6 | **`P1-03`** | P1 | **`PropertyCapabilityResolver`:** nie obcinać niestackowalnych `charges > 100` do `100` (beczki `1000` na Canary/Crystal/TFS 1.8 i runy `group=6` na 8.00). |
| 7 | **`P1-04`** | P1 | **`OtbmFastItemParser`:** bramkować parsowanie tagów `40`/`41` przez `rules.allowsItemAttr(...)`. |
| 8 | **`P1-05`** | P1 | **`MapParityRules`:** podnieść `40`/`41` pod TFS z `Info` na `Warning` (ostrzega przed przerwaniem ładowania mapy w `forgottenserver-1.2`). |
| 9 | **`P1-07`** | P1 | **Guard płynów dla OTB:** nie przełączać cicho `detected_fluid_mapping_` na `Canary` z niespójnego `items.xml` (`ClientDataService.cpp`). |
| 10 | **`P1-08`** | P1 | **Twarda reguła `radius >= 1` + fix `BulkSpawnOperations`:** usunąć z UI `"Unlimited (-1)"` i `0`, znormalizować wczytywane `<= 0` do `>= 1` oraz naprawić niezmiennik NPC-only w `BulkSpawnOperations`. |
| 11 | **`P1-09`** | P1 | **`CreatureSpawnSections`:** zmienić domyślną wagę i etykietę z `100` na `1` zgodnie z Canary/Crystal. |
| 12 | **`P1-10`** | P1 | **Twarda reguła `spawntime >= 10s`:** ustawić `MIN_SPAWN_TIME = 10` i `min_spawn_time_sec = 10` globalnie w całym edytorze. |
| 13 | **`P1-11`** | P1 | **Domknięcie elewacji:** przełączyć pozostałe 10 podsystemów wizualnych z `hasElevation()` na `elevationPixels() > 0u`. |
| 14 | **NOWE** | P1 | **Walidator + Auto-Fix `MixedMonsterNpcSpawn` (Canary/Crystal):** wykrywa sklejone/mieszane spawny (np. 40 centrów w realnym `15.25`) lub NPC w spawnie potworów i atomowo (z Undo/Redo) wyciąga NPC do osobnego spawnu NPC (`radius >= 1`). |
| 15 | **`P1-13`** | P1 | **`MapParityRules` (`transformDeEquipTo`):** zawęzić ostrzeżenie Canary/Crystal warunkiem aktywnego decay (usuwa ~38 fałszywych alarmów na Crystal). |
| 16 | **`P1-14`** | P1 | **Auto-Match `3.3` + Canary XML:** fallback `minor == 3` w `ClientVersionRegistry::findBestMatch` + dosynchronizowanie 218 brakujących ID Canary w `data/1525-CrystalServer/items/items.xml`. |
| 17 | **`P2-01`..`05`** | P2 | **Domknięcie drobiazgów:** `repositionItemIfTierChanged()` w 3 ścieżkach Rotate/DoorSwitch, zerowanie `charges` w `ReplaceApplyService`, `visualHook*` w `PreviewMultiCellLayout.h:81-82`, rozdział `isPickupable()` / `allowsPickupable()` oraz 2 poprawki walidatorów spawnów (`EmptySpawnRegion` radius, `alternatives` i PZ NPC-only). |

---

## 3. Pozycje świadomie odrzucone (`NIE — Edytor mądrzejszy` / poza zakresem)

- **Wyłączone serwery:** `Nostalrius-master` (SRV), `otxserver-otxserv2` (OTX2), `TFS-0.3-main`, `3777-main`.
- **Niewspierane z założenia:** `OTBM_ATTR_ATTRIBUTE_MAP = 128`, `OtbmVersion::V6`, frankenstein TFS 1.8 (`OTB + TILE_ZONE 19`, `WIDE_ITEM_ID 0xFEFF`, `MapCache` LIFO / 2-ground / ruchome łóżka), brakujący `radius -> -1`, `spawntime < 10s`, 3 warianty przepełnienia `MAX_STACKPOS = 10`, 2-slotowy podgląd `P1-12` (`0` kafelków na realnej mapie 15.25), niszowe atrybuty XML (`reqreset`, `instanceId`, `quiver`, `30001..30099`), `SpriteGeometry` splash, `!isOTCv8 > 12660` oraz bug `forgottenserver-master` (`isRune`).
