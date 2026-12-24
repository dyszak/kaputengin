# Kaput Studio – edytor

Edytor scen wzorowany na **Roblox Studio**: widok 3D w środku, Eksplorator i Właściwości po prawej,
Wstaw (Toolbox) po lewej, Konsola na dole, wstążka narzędzi u góry.

```powershell
.\build\mingw-release\editor\kaputstudio.exe                     # scena demo
.\build\mingw-release\editor\kaputstudio.exe scenes\moja.kscene  # otwiera plik
```

Układ paneli zapisuje się w `kaputstudio.ini` w katalogu roboczym (Widok → Przywróć układ paneli przywraca domyślny).

## Panele

| Panel | Plik | Co robi |
|---|---|---|
| Menu | `panels/MenuBar.cpp` | Plik (nowa/otwórz/zapisz), Edycja (cofnij/ponów/duplikuj/usuń), Widok, Pomoc; okna „Otwórz” i „Zapisz jako”; skróty |
| Pasek narzędzi | `panels/Toolbar.cpp` | Zaznacz / Przesuń / Skaluj / Obróć, układ lokalny/globalny, przyciąganie do siatki, szybkie wstawianie |
| Eksplorator | `panels/Explorer.cpp` | drzewo Workspace (przeciągnij i upuść = zmiana rodzica), ustawienia sceny Lighting, Terrain, Physics, Player, menu kontekstowe (PPM) |
| Właściwości | `panels/Properties.cpp` | nazwa, transformacja (pozycja, obrót w stopniach, rozmiar), kształt i kolor Partu, Atrybuty (własne dane obiektu), ustawienia oświetlenia, terenu, fizyki i gracza |
| Wstaw | `panels/Toolbox.cpp` | Blok, Kula, Walec, Klin, Płyta, Folder, Lampa, Reflektor – wstawiane przed kamerą, do zaznaczonego Folderu (światła także do Partu) |
| Konsola | `panels/Output.cpp` | logi silnika i edytora (także `print` z Lua), filtr, poziomy |
| Zakładki | `panels/Documents.cpp` | pasek nad widokiem: **Scena**, otwarte skrypty i materiały, **Dokumentacja API**; `+` nowy skrypt, `?` dokumentacja, Ctrl+W / środkowy przycisk myszy zamyka |
| Edytor kodu | `panels/ScriptEditor.cpp` + `widgets/CodeEditor.cpp` | zakładka skryptu (Lua) albo materiału (GLSL): kolorowanie składni, podpowiedzi, sygnatury, sprawdzanie na bieżąco (Lua: składnia, GLSL: kompilacja w tle), błędy przy linii; w trakcie gry tylko do odczytu |
| Dokumentacja API | `panels/ApiReference.cpp` | spis i wyszukiwarka Kaput Lua API, opis, przykłady z kolorowaniem, linki do typów |
| Widok 3D | `panels/Viewport.cpp` | kamera, zaznaczanie kliknięciem (raycast), gizmo (ImGuizmo), statystyki |

Wspólny stan wszystkich paneli to `EditorContext` (`editor/src/EditorContext.h`): scena, zaznaczenie (jako UUID),
narzędzie, przyciąganie, cofanie, ścieżka pliku.

## Sterowanie

| Wejście | Akcja |
|---|---|
| PPM (przytrzymaj) + mysz | rozglądanie się |
| W A S D, Q / E | ruch kamery (gdy kursor nad widokiem lub z PPM) |
| Shift | ×10 szybciej; kółko myszy – prędkość bazowa |
| LPM | zaznacz obiekt (puste miejsce – odznacz) |
| F | pokaż zaznaczony obiekt |
| Ctrl+1 / 2 / 3 / 4 | Zaznacz / Przesuń / Skaluj / Obróć |
| Ctrl+Z, Ctrl+Y | cofnij, ponów |
| Ctrl+D, Delete | duplikuj, usuń |
| Ctrl+N, Ctrl+O, Ctrl+S, Ctrl+Shift+S | nowa, otwórz, zapisz, zapisz jako |
| F1 | siatka (wireframe) |
| F5 / F8 / Shift+F5 | Graj (z postacią) / Uruchom (bez postaci) / Stop |
| W grze: W A S D (strzałki), Spacja | ruch postaci względem kamery, skok |
| W grze: PPM + mysz, kółko | obrót kamery wokół postaci, przybliżenie |

## Skrypty i tryb Graj

- **Wstaw → Skrypt** (albo PPM w Eksploratorze → Wstaw do środka → Skrypt) dodaje skrypt do zaznaczonego obiektu
  i otwiera edytor kodu. Podwójne kliknięcie skryptu w Eksploratorze też go otwiera.
- **Graj** (F5) zapisuje kopię sceny w pamięci, włącza fizykę ([PHYSICS.md](PHYSICS.md)), tworzy postać
  gracza (Folder `Gracz`) nad Partem o nazwie **SpawnLocation** (bez niego – tam, gdzie patrzy kamera)
  i uruchamia skrypty. Kamera podąża za postacią.
- **Uruchom** (F8) – to samo bez postaci: fizyka i skrypty, wolna kamera edytora.
- W trakcie gry można zaznaczać i nawet przesuwać obiekty (gizmo „rzuca” zakotwiczonymi Partami, które popychają
  inne), ale wszystko wraca do stanu sprzed gry po **Stop** (pomarańczowa ramka przypomina o tym); wraca też
  kamera edytora. Zapis sceny i cofanie są w trakcie gry wyłączone.
- We Właściwościach sekcja **Fizyka**: zakotwiczenie, kolizja, **DrawDistance** (odległość rysowania Partu w m;
  0 = bez limitu), a w trakcie gry – prędkość obiektu.
- Eksplorator → **Physics**: grawitacja i wysokość usuwania spadłych obiektów; **Player**: prędkość chodzenia
  i skoku, wymiary postaci, nachylenie. Zapisywane w scenie; zmiany w trakcie gry działają od razu.
- Sekcja **Atrybuty** we Właściwościach: własne pola obiektu (liczba, tak/nie, tekst, vec3, kolor), w Lua
  `obj.attrs.nazwa`.
  Nakładka widoku pokazuje liczbę ciał, aktywne ciała, chunki kolizji terenu i pozycję gracza.
- Szybki test z linii poleceń: `kaputstudio.exe scena.kscene --play`.
- API skryptów (Kaput Lua API): [SCRIPTING.md](SCRIPTING.md), podpowiedzi dla VS Code: [api/kaput.lua](api/kaput.lua).

## Edytor kodu

Skrypt otwiera się w **zakładce** nad widokiem (podwójne kliknięcie w Eksploratorze, „Edytuj kod” we Właściwościach,
Wstaw → Skrypt albo `+` na pasku zakładek). Zakładka **Scena** wraca do widoku 3D; gra działa dalej także wtedy,
gdy patrzysz na kod.

| Skrót | Działanie |
|---|---|
| pisanie | podpowiedzi API po literze, `.`, `:` i w `"..."` (nazwy zdarzeń, klawiszy, klas); obok opis zaznaczonej pozycji |
| Ctrl+Spacja | podpowiedzi na żądanie |
| Enter / Tab | wstaw podpowiedź (funkcja dostaje `()` z kursorem w środku) |
| Ctrl+klik, F1, F12 | dokumentacja funkcji / pola pod kursorem (zakładka **Dokumentacja API**) |
| najechanie myszą | dymek z sygnaturą i opisem; z wciśniętym Ctrl nazwa staje się linkiem |
| Ctrl+/ | komentarz w zaznaczonych liniach |
| Ctrl+D, Ctrl+X bez zaznaczenia | duplikuj / wytnij linię |
| Tab / Shift+Tab | wcięcie zaznaczonych linii |
| Ctrl+Z / Ctrl+Y | cofanie w kodzie (osobne od cofania sceny) |

Edytor sam domyka nawiasy i cudzysłowy, po Enterze za `then` / `do` / `function(...)` dopisuje `end` (także
`end)` dla `scene.on("update", function(dt)`), a po `repeat` – `until`. Wpisane `end` / `else` wyrównuje do bloku.
W nawiasach wywołania nad kursorem widać sygnaturę z wyróżnionym argumentem. Składnia jest sprawdzana na bieżąco
(falka i komunikat przy linii, pasek stanu na dole – kliknięcie przenosi do linii). Błędy wykonania z Konsoli
podświetlają linię w kodzie; kliknięcie błędu `[Lua] ...` w Konsoli otwiera skrypt w tej linii.

Podpowiedzi i dokumentacja korzystają z bazy `engine/src/scripting/ApiDocs.cpp` (typy zmiennych są zgadywane
z przypisań, np. `local p = scene.find(...)` → obiekt, oraz z nazw parametrów `other`, `contact`, `hit`).

Szybki test z linii poleceń: `kaputstudio.exe --script Obrot` otwiera zakładkę skryptu (albo materiału) o tej nazwie.
`--test-tdr` po chwili symuluje utratę GPU (to samo co menu Test → Symuluj utratę GPU) – test odtwarzania renderera.

## Grafika

- **Lighting** (Eksplorator): kierunek słońca, kolor nieba (= horyzont i mgła), otoczenie, mgła, **Cienie**
  i **Zasięg cieni**, **Zachmurzenie** (0 = bezchmurnie, 1 = pochmurno; chmury rzucają cienie) i **Wiatr chmur**.
  Niebo, słońce, chmury i wieczorne barwy liczą się z tych ustawień.
- **Terrain**: **Woda** (morze na wysokości 0: fale, załamanie światła, przejrzystość zależna od głębokości, piana
  przy brzegu, odbicia), **Kolor wody** (kolor głębi), **Mętność wody** (0 = krystalicznie czysta), **Stan morza** (0 = gładka tafla, 1 = sztorm z białymi grzywami), **Trawa** (źdźbła na łąkach – nie
  na plaży, skałach i śniegu), **Wysokość trawy** i **Wiatr** (kołysanie trawy i koron drzew), **Drzewa**
  (lasy i polany, wyżej iglaste; pnie mają kolizje) i **Gęstość lasu** (0 = bez drzew, 1 = naturalna, 2 = gęsty). Tekstury terenu:
  `assets/textures/terrain/{grass,rock,sand,snow}.png` (podmień pliki – hot reload; brak pliku = kolor jednolity).
- **Lighting → Ekspozycja i efekty**: automatyczna ekspozycja, ekspozycja (EV), bloom (poświata jasnych miejsc),
  kontrast, nasycenie, temperatura barwowa, winieta. Zapisywane w scenie.
- **Światła**: w panelu Wstaw **Lampa** (punktowa) i **Reflektor** (świeci w dół, wzdłuż −Z obiektu) – trafiają
  do zaznaczonego Partu albo Folderu. W widoku 3D mają ikony (kliknięcie zaznacza, reflektor pokazuje kierunek),
  we Właściwościach sekcja **Światło**: włączone, rodzaj, kolor, jasność, zasięg, kąt. Setki lamp w scenie są
  w porządku (clustered forward); materiał z `s.emissive` > 1 daje poświatę – np. klosz latarni w scenie demo.
- **Widok → Grafika**: jakość **Niska / Średnia / Wysoka / Epicka** (MSAA, rozdzielczość renderowania, mapa cieni,
  zasięg cieni, bloom, limit świateł, odbicia SSR, TAA, SSAO; MSAA tylko na Epickiej – niżej krawędzie wygładza TAA)
  oraz osobno MSAA, rozdzielczość renderowania (50–200%; poniżej 100% z TAA – upscaling TAA: obraz składany do
  pełnej rozdzielczości z kolejnych klatek, Średnia ma 75%), mapa cieni, bloom, **Odbicia na wodzie (SSR)**,
  **Wygładzanie czasowe (TAA)**, **Cienie otoczenia (SSAO)**, **Oświetlenie z otoczenia (IBL)** (światło i odbicia
  z nieba z chmurami), **Chmury** (płaskie / niska / wysoka / epicka) i
  **Trawa** (wyłączona / 45 m / 70 m / 110 m – zasięg i gęstość; na Niskiej bez trawy), **Cienie trawy** (źdźbła
  rzucają cień; od Wysokiej), **Drzewa** (wyłączone / 500 m / 900 m / 1,5 km / 2,5 km – zasięg i odległość
  pełnych siatek), **Odrzucanie małych obiektów** (distance culling: Party mniejsze na ekranie niż próg
  nie są rysowane; wyłączone / minimalne / słabe / średnie / mocne), **Odrzucanie zasłoniętych (Hi-Z)** (occlusion
  culling: drzewa za wzgórzami i innymi obiektami nie są rysowane), **Szczegółowość geometrii** (próg błędu wirtualnej
  geometrii: 0,5–4 px), **Szczegółowość geometrii w cieniach** (próg błędu wirtualnej geometrii w mapach cieni: 1–4 teksele kaskady),
  **Szczegółowość liści w cieniach** (mnożnik tego progu dla drzew z liśćmi z trójkątów: 1–8×; liście w mapie cieni
  rozmywa filtr, więc ×2–3 wygląda tak samo, a jest dużo taniej),
  **Bufor widoczności** (wirtualna geometria cieniowana raz na piksel), **Party jako wirtualna geometria**
  (nieruchome Party w potoku klastrów – także z materiałem bez `vertex()`, gdy włączony bufor widoczności), **Raster programowy** (drobne klastry
  rasteryzowane w compute), **Woksele dla daleka** (dalekie drzewa z wypieczonych wokseli – pełne korony z bryłą
  zamiast trójkątów mniejszych od piksela) i **Próg wokseli** (0,5–4 px: większy = woksele bliżej) oraz **Bliższe woksele**
  (drzewa niezasłonięte przez inne przechodzą na woksele dwa razy bliżej; szybciej, gdy las widać z góry), **Las po horyzont**
  (najdalszy las bez pojedynczych drzew: korony jako kolumny 2–8 m do końca terenu, także poza zasięgiem drzew) i **Próg
  lasu po horyzont** (0,5–4 px: większy = kolumny zamiast drzew bliżej), **Wirtualna mapa cieni** (ostre cienie słońca
  liczone tylko tam, gdzie je widać, i pamiętane między klatkami; wyłączona = cztery kaskady, wtedy działa **Mapa cieni
  (kaskady)**), **Cienie do końca terenu** (z wirtualną mapą cieni: słońce rzuca cień także daleko poza zasięgiem cieni
  sceny; daleki las z kolumn koron) i **Ostrość cieni** (0,5–3 px: mniejsza = ostrzej i drożej) (wtedy jakość = Własna). Zmiana od razu; to
  ustawienia komputera, nie sceny. W statystykach widoku: liczba świateł, Partów odrzuconych z odległości, drzew
  w zasięgu i drzew odrzuconych jako zasłonięte oraz czas GPU klatki z podziałem na etapy (cienie, teren, trawa,
  drzewa, niebo, TAA…; `docs/PERFORMANCE.md`).
- **Widok → Wirtualna geometria** – narzędzia potoku klastrów (`docs/ARCHITECTURE.md`):
  - **Podgląd**: Materiał / Klastry (każdy klaster w innym kolorze) / Poziomy hierarchii (LOD) / Raster
    (niebieski – sprzętowy, czerwony – programowy) / Trójkąty / Overdraw (ile razy piksel był rasteryzowany:
    niebieski 1, zielony 2–3, żółty 4–7, czerwony 8+; wymaga bufora widoczności).
  - **Las testowy**: posadź 1 000 / 20 000 drzew wokół kamery, usuń (drzewa geometryczne – 8 gatunków z liśćmi
    z trójkątów – jako wirtualna geometria; nie zapisuje się w scenie – do sprawdzania wydajności i podglądów).
  - W statystykach widoku (gdy są klastry): instancje w kadrze, klastry i trójkąty po odrzuceniu (w tym z rastra
    programowego), w cieniach, zasłonięte (Hi-Z) i tryb (bufor widoczności / rysowanie bezpośrednie). Linia
    „Party” pokazuje, ile Partów idzie wirtualną geometrią, a ile klasycznie.
  - Z linii poleceń: `kaputstudio.exe --cluster-forest 2000 --cluster-debug 5`.

## Materiały (własne shadery)

- **Wstaw → Materiał** tworzy materiał w folderze `Materialy` (zaznaczony Part od razu go dostaje) i otwiera kod GLSL.
  Także: Właściwości Partu → Materiał → „+ Nowy materiał...”, PPM na Parcie → Wstaw do środka → Nowy materiał.
- Kod kompiluje się w tle po chwili bez pisania; widok 3D przełącza się na nową wersję od razu (hot reload).
  Błędy: znacznik przy linii i pasek stanu; w Konsoli `[Shader] Nazwa:linia:` (klik → kod).
- Właściwości materiału: parametry z linii `uniform` (suwaki, próbnik koloru; PPM → wartość z kodu),
  tekstury (`sampler2D`: pole ze ścieżką + „...” z listą obrazów projektu), Przezroczysty, Dwustronny,
  liczba Partów, które go używają, przycisk **Zapisz w bibliotece** (`materials/<Nazwa>.kmat`).
- Właściwości Partu: wybór materiału + przycisk „Kod” oraz sekcja **Parametry materiału (ten Part)** – wartości
  tylko dla tego Partu (niebieskie z `*`; PPM → „Jak w materiale”).
- Panel Wstaw → **Biblioteka materiałów**: pliki `.kmat` z `materials/` projektu i wbudowane z `assets/materials/`;
  klik = kopia w folderze `Materialy`, przypisana zaznaczonemu Partowi.
- Menu **Test → Symuluj utratę GPU (TDR)** sprawdza odtworzenie renderera; podejrzane materiały są wtedy wyłączane.
- Język shaderów i API: [SHADERS.md](SHADERS.md).

## Cofanie

`UndoStack` zapisuje migawkę sceny (JSON) **przed** każdą zmianą: na początku edycji pola we Właściwościach
(`ImGui::IsItemActivated`), przy chwyceniu gizmo, przy wstawianiu, usuwaniu, duplikowaniu i zmianie rodzica.
Dlatego każda funkcja zmieniająca scenę musi najpierw wywołać `ctx.beginEdit()`.
Limit: 100 kroków. Przy bardzo dużych scenach można przejść na komendy (Command pattern) bez zmiany interfejsu.

## Co dalej w edytorze

Zob. [ROADMAP.md](ROADMAP.md): zaznaczanie wielu obiektów, kopiuj/wklej, natywne okna plików, ikony.
