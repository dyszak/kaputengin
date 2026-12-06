# Fizyka (Jolt Physics)

Fizyka działa w trybie **Graj** / **Uruchom** w edytorze (i w każdej aplikacji, która utworzy
`physics::PhysicsWorld`). Silnik: [Jolt Physics](https://github.com/jrouwe/JoltPhysics) 5.3 w **podwójnej
precyzji** pozycji (`JPH_DOUBLE_PRECISION`), tak jak `world::WorldPos`, więc fizyka działa tysiące
kilometrów od środka świata bez floating origin. Jolt jest ukryty w `engine/src/physics/PhysicsWorld.cpp`:
nagłówek `kaput/physics/PhysicsWorld.h` go nie dołącza.

## Model jak w Roblox

| Part | Ciało Jolt | Zachowanie |
|---|---|---|
| `Anchored = true` (domyślnie w edytorze) | kinematyczne | stoi; przesunięty skryptem lub gizmo **popycha** inne obiekty (np. obracająca się platforma) |
| `Anchored = false` (domyślnie w `Instance.new("Part")`) | dynamiczne | spada, zderza się, toczy, przewraca |
| `CanCollide = false`, niezakotwiczony | dynamiczne bez kolizji | spada przez wszystko |
| `CanCollide = false`, zakotwiczony | brak ciała | czysta dekoracja (np. postać gracza) |

Kształty kolizji: Block → box, Sphere → kula (promień = największy wymiar / 2), Cylinder → walec wzdłuż Y,
Wedge → wypukła otoczka klina, Plane → cienka płyta. Rozmiar = skala świata Partu. Zmiana kształtu, rozmiaru,
`Anchored` albo `CanCollide` w trakcie gry tworzy ciało od nowa.

Obiekty, które spadną poniżej **FallenPartsDestroyHeight** (−1000 m), są usuwane ze sceny (jak w Roblox).

## Scena jest źródłem prawdy

`PhysicsWorld::update(dt)` w każdej klatce:

1. przegląda Party sceny: dodaje ciała dla nowych, usuwa dla skasowanych, odtwarza zmienione;
   obiekt przesunięty spoza fizyki (skrypt, gizmo) – dynamiczny jest teleportowany, zakotwiczony dostaje
   ruch kinematyczny (`MoveKinematic`),
2. dobudowuje kolizję terenu wokół ruchomych obiektów i gracza,
3. wykonuje kroki o stałej długości (1/60 s, maks. 4 na klatkę – przy spadku FPS gra zwalnia zamiast
   „eksplodować”),
4. zapisuje pozycje i obroty ruchomych Partów z powrotem do sceny (rodzice przed dziećmi).

Dzięki temu skrypty, edytor i renderer nie wiedzą nic o Jolt – czytają i zmieniają zwykłe `TransformComponent`.

## Teren

Kolizja terenu to statyczne `MeshShape` per chunk (256 m), zbudowane z tej samej siatki co LOD 0 renderera
(`world::buildChunkMesh`, rozdzielczość 64, bez „spódniczek”). Chunki powstają tylko w pobliżu ruchomych ciał
i gracza (chunk pod obiektem + sąsiedni, gdy obiekt jest < 16 m od krawędzi) i znikają po 5 s nieużywania.
Teren jest wyłączony, gdy `terrain.enabled = false` w scenie.

## Warstwy kolizji

| Warstwa obiektu | Kto | Zderza się z |
|---|---|---|
| `NON_MOVING` | teren, zakotwiczone Party | `MOVING` |
| `MOVING` | niezakotwiczone Party, gracz | wszystkim poza `NO_COLLIDE` |
| `NO_COLLIDE` | `CanCollide = false` | niczym |

## Postać gracza

`spawnCharacter(stopy, visual)` tworzy `JPH::CharacterVirtual`: kapsuła 1,8 m × r 0,4 m, chodzenie 7 m/s,
skok 7,5 m/s, maksymalne nachylenie 50°, wchodzenie na stopnie do 0,4 m, sterowanie także w powietrzu.
Ma też **ciało wewnętrzne** (kinematyczna kapsuła), więc spadające Party odbijają się od gracza, a gracz
popycha luźne obiekty. `setCharacterInput(kierunek, skok)` ustawia wejście; `character()` zwraca pozycję stóp,
prędkość i to, czy stoi na ziemi.

Kontakty gracza są raportowane jako dotknięcia Partu `visual` (w edytorze: `Gracz.Tulow`), więc w Lua
`other.Parent.Name == "Gracz"` działa jak w Roblox.

## Zdarzenia Touched

`takeContacts()` zwraca kontakty, które **zaczęły się** od poprzedniego wywołania – zawsze w obu kierunkach
(`{part = A, other = B}` i `{part = B, other = A}`), bez terenu, bez powtórzeń. `ScriptEngine::fireTouched`
zamienia je na `part.Touched`. Kolejność w klatce gry:

```
physics.update(dt) -> scripts.fireTouched(physics.takeContacts()) -> scripts.update(dt)
```

Kontakty dwóch zakotwiczonych Partów nie powstają (Jolt nie liczy kontaktu kinematyczne–kinematyczne) –
tak samo jak w Roblox.

## Ograniczenia / dalej

- Kula z różnymi wymiarami ma kolizję kuli (renderer rysuje elipsoidę).
- Brak połączeń (Weld/Hinge), materiałów fizycznych (tarcie, sprężystość per Part), `CanTouch`, czujników
  (`Touched` dla `CanCollide = false` + `Anchored = true`).
- Party z rodzicem, który też jest niezakotwiczony, symulują się osobno (brak „assembly”).
