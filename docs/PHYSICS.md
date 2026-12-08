# Fizyka (Jolt Physics)

Fizyka działa w trybie **Graj** / **Uruchom** w edytorze (i w każdej aplikacji, która utworzy
`physics::PhysicsWorld`). Silnik: [Jolt Physics](https://github.com/jrouwe/JoltPhysics) 5.3 w **podwójnej
precyzji** pozycji (`JPH_DOUBLE_PRECISION`), tak jak `world::WorldPos`, więc fizyka działa tysiące
kilometrów od środka świata bez floating origin. Jolt jest ukryty w `engine/src/physics/PhysicsWorld.cpp`:
nagłówek `kaput/physics/PhysicsWorld.h` go nie dołącza.

## Party i ciała

| Part (Właściwości / Lua) | Ciało Jolt | Zachowanie |
|---|---|---|
| Zakotwiczony, `anchored = true` (domyślnie w edytorze) | kinematyczne | stoi; przesunięty skryptem lub gizmo **popycha** inne obiekty (np. obracająca się platforma) |
| `anchored = false` (domyślnie w `scene.create("Part")`) | dynamiczne | spada, zderza się, toczy, przewraca |
| `collide = false`, niezakotwiczony | dynamiczne bez kolizji | spada przez wszystko |
| `collide = false`, zakotwiczony | brak ciała | czysta dekoracja (np. wygląd postaci gracza) |

Kształty kolizji: Block → box, Sphere → kula (promień = największy wymiar / 2), Cylinder → walec wzdłuż Y,
Wedge → wypukła otoczka klina, Plane → cienka płyta. Rozmiar = skala świata Partu. Zmiana kształtu, rozmiaru,
zakotwiczenia albo kolizji w trakcie gry tworzy ciało od nowa.

## Ustawienia sceny

W Eksploratorze są dwa węzły ustawień zapisywane w pliku sceny (`physics`, `player`, zob.
[SCENE_FORMAT.md](SCENE_FORMAT.md)):

- **Physics**: grawitacja (domyślnie `(0, −9,81, 0)`; zmiana działa też w trakcie gry, w Lua `scene.gravity`)
  i wysokość usuwania spadłych obiektów (domyślnie −1000 m);
- **Player**: prędkość chodzenia i skoku, wysokość i promień kapsuły, maksymalne nachylenie.
  W kodzie C++ to `physics::CharacterSettings` (`kaput/physics/PhysicsWorld.h`), a edytor buduje je z
  `scene::PlayerSettings`. W trakcie gry zmiany stosuje `PhysicsWorld::setCharacterSettings` (zmiana wymiarów
  odtwarza kapsułę w tym samym miejscu). Lua: `player.walkSpeed`, `player.jumpSpeed`.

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
Usunięcie obiektu ze sceny w dowolnym momencie (skrypt, edytor) jest bezpieczne: ciało znika przy następnym
`update`, a jego otwarte kontakty kończą się zdarzeniem `touchEnd` (test `deleteDuringPlay`).

## Teren

Kolizja terenu to statyczne `MeshShape` per chunk (256 m), zbudowane z tej samej siatki co LOD 0 renderera
(`world::buildChunkMesh`, rozdzielczość 64, bez „spódniczek”). Chunki powstają tylko w pobliżu ruchomych ciał,
gracza i promieni `raycast` (chunk pod obiektem + sąsiedni, gdy obiekt jest < 16 m od krawędzi) i znikają po
5 s nieużywania. Teren jest wyłączony, gdy `terrain.enabled = false` w scenie.

Razem z chunkiem powstaje osobne ciało statyczne z **pniami drzew** (`StaticCompoundShape` z cylindrów): te same
drzewa co w rendererze (`world::placeTrees` – te same reguły co `forestPlace` na GPU – z siatki chunka, obecne przy `terrain.forestDensity` ze sceny,
tylko przy `terrain.trees`), promień i wysokość pnia do pierwszych gałęzi z pełnej siatki rodzaju
(`geometry::generateTree`). Korony i krzewy nie mają kolizji. Pnie zachowują się jak teren (`raycast` daje
`part = 0`).

## Warstwy kolizji

| Warstwa obiektu | Kto | Zderza się z |
|---|---|---|
| `NON_MOVING` | teren, zakotwiczone Party | `MOVING` |
| `MOVING` | niezakotwiczone Party, gracz | wszystkim poza `NO_COLLIDE` |
| `NO_COLLIDE` | `collide = false` | niczym |

## Postać gracza

`spawnCharacter(stopy, visual)` tworzy `JPH::CharacterVirtual` według `CharacterSettings` (domyślnie kapsuła
1,8 m × r 0,4 m, chodzenie 7 m/s, skok 7,5 m/s, nachylenie 50°), z wchodzeniem na stopnie do 0,4 m
i sterowaniem także w powietrzu. Ma też **ciało wewnętrzne** (kinematyczna kapsuła), więc spadające Party
odbijają się od gracza, a gracz popycha luźne obiekty. `setCharacterInput(kierunek, skok)` ustawia wejście,
`teleportCharacter(stopy)` przenosi postać, a `character()` zwraca pozycję stóp, prędkość i to, czy stoi na ziemi.

Kontakty gracza są raportowane jako kontakty Partu `visual` (w edytorze: `Gracz.Tulow`, w Lua `player.body`).
W skryptach sprawdza się to przez `player:owns(other)`.

## Kontakty (touch / touchEnd)

`takeContacts()` zwraca kontakty, które **zaczęły się** (`began = true`) albo **skończyły** od poprzedniego
wywołania – zawsze w obu kierunkach (`{part = A, other = B}` i `{part = B, other = A}`), bez powtórzeń.
Początek kontaktu ma punkt styku, normalną (od `part` do `other`) i prędkość uderzenia (względna prędkość
wzdłuż normalnej). Kontakt z terenem ma `other = 0` i jest raportowany tylko w jedną stronę.

Jolt może zgłaszać wiele par kształtów jednej pary ciał, więc `PhysicsWorld` liczy je i wysyła `touch` przy
pierwszej, a `touchEnd` przy ostatniej. Usunięcie ciała kończy wszystkie jego kontakty.
`ScriptEngine::fireContacts` zamienia je na zdarzenia `obj:on("touch")` / `obj:on("touchEnd")`. Kolejność
w klatce gry:

```
physics.update(dt) -> scripts.fireContacts(physics.takeContacts()) -> scripts.update(dt)
```

Kontakty dwóch zakotwiczonych Partów nie powstają (Jolt nie liczy kontaktu kinematyczne–kinematyczne).

## Zapytania

- `raycast(skąd, kierunek, zasięg, pomiń)` – najbliższe trafienie promienia w Part z kolizją albo teren
  (dokładne kształty Jolt, normalna powierzchni). Teren wzdłuż promienia jest dobudowywany co 64 m,
  maksymalnie na 2 km. Lua: `scene.raycast`.
- `velocity` / `angularVelocity` / `applyImpulse` / `applyAngularImpulse` / `mass` dla niezakotwiczonych Partów.
- `setGravity` / `gravity` – grawitacja świata (budzi uśpione ciała).

## Ograniczenia / dalej

- Kula z różnymi wymiarami ma kolizję kuli (renderer rysuje elipsoidę).
- Brak połączeń (spawy, zawiasy), materiałów fizycznych (tarcie, sprężystość per Part) i czujników
  (kontakty dla zakotwiczonych Partów bez kolizji).
- Party z rodzicem, który też jest niezakotwiczony, symulują się osobno (brak łączenia w jedno ciało).
