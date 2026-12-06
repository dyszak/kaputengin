# Plan rozwoju

## Zrobione

- [x] Otwarty świat: streaming chunków w wątkach, LOD z „spódniczkami”, floating origin (double), teren proceduralny
- [x] Renderer Vulkan 1.3 (dynamic rendering, sync2, volk, VMA), reverse-Z, uniformy klatki, mgła i oświetlenie
- [x] Scena: encje EnTT, hierarchia, UUID, Party (blok, kula, walec, klin, płyta), raycast
- [x] Zapis/odczyt scen `.kscene` (JSON)
- [x] Dear ImGui (docking) na Vulkanie
- [x] Edytor Kaput Studio: Eksplorator, Właściwości, Wstaw, Konsola, gizmo, przyciąganie, cofanie/ponawianie
- [x] Skrypty Lua 5.4 z API w stylu Roblox (piaskownica, task.wait, Heartbeat), tryb Graj/Stop, edytor kodu
- [x] Przygotowanie pod własne shadery: stabilny blok FrameUniforms z czasem, zarezerwowany set 1 (zob. SHADERS.md)

## Następne kroki (w kolejności)

1. **Fizyka (Jolt Physics)** – `Anchored`/`CanCollide` na Partach, kolizje z terenem (heightfield per chunk),
   postać gracza (character controller), zdarzenie `Touched` w Lua.
2. **Gracz w trybie Graj** – postać sterowana WASD + kamera z trzeciej osoby, `UserInputService` w Lua.
3. **Własne shadery i materiały** – kompilacja GLSL w locie, shadery „surface”, materiały `*.kmat`,
   hot reload, parametry w Właściwościach i z Lua (projekt: [SHADERS.md](SHADERS.md)).
4. **Edytor: wygoda** – zaznaczanie wielu obiektów (Ctrl/ramka), kopiuj/wklej, natywne okna plików, ikony.
5. **Grafika** – MSAA, cienie (CSM), tekstury terenu (splatting), woda, niebo/atmosfera, PBR.
6. **Assety** – import modeli glTF, menedżer zasobów, miniatury w panelu Wstaw.
7. **Świat** – edycja terenu (pędzle) zapisywana per chunk, streaming obiektów razem z chunkami.
8. Audio, sieć (multiplayer) – później.
