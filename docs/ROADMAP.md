# Plan rozwoju

## Zrobione

- [x] Otwarty świat: streaming chunków w wątkach, LOD z „spódniczkami”, floating origin (double), teren proceduralny
- [x] Renderer Vulkan 1.3 (dynamic rendering, sync2, volk, VMA), reverse-Z, uniformy klatki, mgła i oświetlenie
- [x] Scena: encje EnTT, hierarchia, UUID, Party (blok, kula, walec, klin, płyta), raycast
- [x] Zapis/odczyt scen `.kscene` (JSON)
- [x] Dear ImGui (docking) na Vulkanie
- [x] Edytor Kaput Studio: Eksplorator, Właściwości, Wstaw, Konsola, gizmo, przyciąganie, cofanie/ponawianie

## Następne kroki (w kolejności)

1. **Skrypty (Lua przez sol2)** – komponent `Script` z kodem; API: `workspace`, `part.Position`, zdarzenia
   `Heartbeat`/`Touched` jak w Roblox. To zamienia edytor w narzędzie do robienia gier.
2. **Fizyka (Jolt Physics)** – `Anchored`/`CanCollide` na Partach, kolizje z terenem (heightfield per chunk),
   postać gracza (character controller).
3. **Tryb Graj** w edytorze – kopia sceny → symulacja (skrypty + fizyka) → Stop przywraca stan sprzed gry.
4. **Edytor: wygoda** – zaznaczanie wielu obiektów (Ctrl/ramka), kopiuj/wklej, natywne okna plików, ikony.
5. **Grafika** – MSAA, cienie (CSM), tekstury terenu (splatting), woda, niebo/atmosfera, materiały Partów.
6. **Assety** – import modeli glTF, menedżer zasobów, miniatury w panelu Wstaw.
7. **Świat** – edycja terenu (pędzle) zapisywana per chunk, streaming obiektów razem z chunkami.
8. Audio, sieć (multiplayer) – później.
