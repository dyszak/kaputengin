# Plan rozwoju

## Zrobione

- [x] Otwarty świat: streaming chunków w wątkach, LOD z „spódniczkami”, floating origin (double), teren proceduralny
- [x] Renderer Vulkan 1.3 (dynamic rendering, sync2, volk, VMA), reverse-Z, uniformy klatki, mgła i oświetlenie
- [x] Scena: encje EnTT, hierarchia, UUID, Party (blok, kula, walec, klin, płyta), raycast
- [x] Zapis/odczyt scen `.kscene` (JSON)
- [x] Dear ImGui (docking) na Vulkanie
- [x] Edytor Kaput Studio: Eksplorator, Właściwości, Wstaw, Konsola, gizmo, przyciąganie, cofanie/ponawianie
- [x] Skrypty Lua 5.4, tryb Graj/Stop, edytor kodu
- [x] Własne Kaput Lua API: `vec3`/`quat`/`color`, `obj:on("touch")` z punktem i siłą uderzenia, `touchEnd`,
      `destroy`, `delay`/`every` z `:off()`, `scene.find("a/b")`, `scene.raycast`, atrybuty obiektów, `player`, `input`;
      definicje typów dla VS Code (`docs/api/kaput.lua`)
- [x] Edytor kodu: zakładki Scena/skrypty/Dokumentacja, kolorowanie, podpowiedzi API, sygnatury, sprawdzanie składni,
      Ctrl+klik → dokumentacja, automatyczne `end` i wcięcia
- [x] Przygotowanie pod własne shadery: stabilny blok FrameUniforms z czasem, zarezerwowany set 1 (zob. SHADERS.md)
- [x] Fizyka Jolt (double precision): `Anchored`/`CanCollide`, kolizje terenu per chunk, kontakty, prędkość,
      impulsy, raycast; postać gracza (WASD, skok, kamera z trzeciej osoby) w trybie Graj, tryb Uruchom bez postaci

## Następne kroki (w kolejności)

1. **Własne shadery i materiały** – kompilacja GLSL w locie, shadery „surface”, materiały `*.kmat`,
   hot reload, parametry w Właściwościach i z Lua (projekt: [SHADERS.md](SHADERS.md)).
2. **Rozgrywka** – zdrowie i odrodzenie gracza, UI gry z Lua (napisy, przyciski), dźwięki; fizyka: spawy/zawiasy,
   materiały fizyczne, czujniki (strefy), łączenie Partów w jedno ciało.
3. **Edytor: wygoda** – zaznaczanie wielu obiektów (Ctrl/ramka), kopiuj/wklej, natywne okna plików, ikony.
4. **Grafika** – MSAA, cienie (CSM), tekstury terenu (splatting), woda, niebo/atmosfera, PBR.
5. **Assety** – import modeli glTF, menedżer zasobów, miniatury w panelu Wstaw.
6. **Świat** – edycja terenu (pędzle) zapisywana per chunk, streaming obiektów razem z chunkami.
7. Audio, sieć (multiplayer) – później.
