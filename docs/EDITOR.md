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
| Wstaw | `panels/Toolbox.cpp` | Blok, Kula, Walec, Klin, Płyta, Folder – wstawiane przed kamerą, do zaznaczonego Folderu |
| Konsola | `panels/Output.cpp` | logi silnika i edytora (także `print` z Lua), filtr, poziomy |
| Edytor kodu | `panels/ScriptEditor.cpp` | kod skryptu Lua (czcionka o stałej szerokości, Tab), obok ściągawka API (przycisk **API**); w trakcie gry tylko do odczytu |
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
- We Właściwościach sekcja **Fizyka**: zakotwiczenie, kolizja, a w trakcie gry – prędkość obiektu.
- Eksplorator → **Physics**: grawitacja i wysokość usuwania spadłych obiektów; **Player**: prędkość chodzenia
  i skoku, wymiary postaci, nachylenie. Zapisywane w scenie; zmiany w trakcie gry działają od razu.
- Sekcja **Atrybuty** we Właściwościach: własne pola obiektu (liczba, tak/nie, tekst, vec3, kolor), w Lua
  `obj.attrs.nazwa`.
  Nakładka widoku pokazuje liczbę ciał, aktywne ciała, chunki kolizji terenu i pozycję gracza.
- Szybki test z linii poleceń: `kaputstudio.exe scena.kscene --play`.
- API skryptów (Kaput Lua API): [SCRIPTING.md](SCRIPTING.md), podpowiedzi dla VS Code: [api/kaput.lua](api/kaput.lua).

## Cofanie

`UndoStack` zapisuje migawkę sceny (JSON) **przed** każdą zmianą: na początku edycji pola we Właściwościach
(`ImGui::IsItemActivated`), przy chwyceniu gizmo, przy wstawianiu, usuwaniu, duplikowaniu i zmianie rodzica.
Dlatego każda funkcja zmieniająca scenę musi najpierw wywołać `ctx.beginEdit()`.
Limit: 100 kroków. Przy bardzo dużych scenach można przejść na komendy (Command pattern) bez zmiany interfejsu.

## Co dalej w edytorze

Zob. [ROADMAP.md](ROADMAP.md): edytor materiałów i shaderów
([SHADERS.md](SHADERS.md)), zaznaczanie wielu obiektów, kopiuj/wklej, natywne okna plików, podświetlanie składni.
