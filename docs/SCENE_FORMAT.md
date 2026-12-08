# Format sceny `.kscene` (wersja 1)

JSON z wcięciami (czytelny w `git diff`). Zapis i odczyt: `scene::SceneSerializer`.

```json
{
  "format": "kaputengin.scene",
  "version": 1,
  "name": "Demo",
  "lighting": { "sunDirection": [0.4, 0.8, 0.3], "skyColor": [0.62, 0.75, 0.9], "fogDensity": 0.00038, "ambient": 0.35 },
  "terrain":  { "enabled": true, "seed": 20261206, "viewDistance": 12 },
  "camera":   { "position": [10.0, 18.0, 40.0], "yaw": -100.0, "pitch": -20.0 },
  "physics":  { "gravity": [0, -9.81, 0], "fallenPartsDestroyHeight": -1000 },
  "player":   { "walkSpeed": 7, "jumpSpeed": 7.5, "height": 1.8, "radius": 0.4, "maxSlope": 50 },
  "post":     { "autoExposure": true, "exposure": 0, "bloom": 0.6, "contrast": 1, "saturation": 1, "temperature": 0, "vignette": 0.25 },
  "entities": [
    {
      "id": 1234567890123,
      "name": "Domek",
      "parent": 0,
      "transform": { "position": [0, 12, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1] }
    },
    {
      "id": 9876543210987,
      "name": "Dach",
      "parent": 1234567890123,
      "transform": { "position": [0, 8.5, -2.75], "rotation": [1, 0, 0, 0], "scale": [14, 3, 6.5] },
      "part": { "shape": "Wedge", "color": [0.7, 0.22, 0.18] },
      "attrs": { "hp": 100, "zamek": true, "opis": "dach", "cel": { "vec3": [0, 5, 0] }, "barwa": { "color": [1, 0, 0] } }
    }
  ]
}
```

## Pola

| Pole | Typ | Opis |
|---|---|---|
| `format` | string | zawsze `kaputengin.scene` – inne pliki są odrzucane |
| `version` | int | wersja formatu; plik z nowszą wersją niż obsługiwana jest odrzucany |
| `lighting.sunDirection` | vec3 | kierunek **do** słońca (normalizowany w shaderze) |
| `lighting.fogDensity` | float | gęstość mgły wykładniczej (1/m) |
| `lighting.shadows` | bool | cienie słońca (domyślnie `true`) |
| `lighting.shadowDistance` | float | zasięg cieni od kamery w metrach (domyślnie 350) |
| `lighting.cloudCover` | float | zachmurzenie 0–1 (0 = bezchmurnie, domyślnie 0.4) |
| `lighting.cloudSpeed` | float | prędkość wiatru niosącego chmury w m/s (domyślnie 10) |
| `terrain.water` | bool | morze na wysokości 0 (domyślnie `true`) |
| `terrain.waterColor` | vec3 | kolor głębokiej wody |
| `terrain.waterOpacity` | float | mętność wody 0–1 (0 = krystalicznie czysta; im wyżej, tym szybciej głębia przechodzi w `waterColor`) |
| `terrain.waterWaves` | float | stan morza 0–1 (0 = gładko, 0.35 = domyślnie, 1 = sztorm: fale do kilku metrów, białe grzywy) |
| `terrain.grass` | bool | trawa na łąkach (domyślnie `true`; zasięg i gęstość to ustawienia grafiki komputera) |
| `terrain.grassHeight` | float | średnia wysokość źdźbła w m (domyślnie 0.5) |
| `terrain.wind` | float | wiatr w trawie i koronach drzew 0–1 (0 = cisza, 0.4 = domyślnie, 1 = wichura) |
| `terrain.trees` | bool | drzewa i krzewy na terenie (domyślnie `true`; zasięg i szczegółowość to ustawienia grafiki) |
| `terrain.forestDensity` | float | gęstość lasu 0–2 (0 = bez drzew, 1 = naturalna – domyślnie, 2 = gęsty las) |
| `terrain.seed` | uint32 | ziarno generatora – ten sam seed = ten sam świat |
| `terrain.viewDistance` | int | zasięg streamingu w chunkach (256 m) |
| `camera` | – | ostatni widok kamery edytora |
| `physics.gravity` | dvec3 | grawitacja (m/s²), Eksplorator → Physics |
| `physics.fallenPartsDestroyHeight` | double | obiekty poniżej tej wysokości są usuwane w trakcie gry |
| `player.walkSpeed`, `player.jumpSpeed` | double | prędkość chodzenia i skoku postaci gracza (m/s), Eksplorator → Player |
| `player.height`, `player.radius` | double | wymiary kapsuły gracza (m) |
| `player.maxSlope` | double | maksymalne nachylenie, po którym da się wejść (stopnie) |
| `entities[].id` | uint64 | trwały UUID (≠ 0) |
| `entities[].parent` | uint64 | UUID rodzica, `0` = bezpośrednio w Workspace |
| `transform.position` | dvec3 | pozycja lokalna (względem rodzica), pełna precyzja double |
| `transform.rotation` | `[w, x, y, z]` | kwaternion |
| `transform.scale` | dvec3 | rozmiar w metrach (prymitywy mają rozmiar 1×1×1) |
| `part.shape` | string | `Block`, `Sphere`, `Cylinder`, `Wedge`, `Plane` |
| `part.color` | vec3 | kolor RGB 0–1 |
| `part.anchored` | bool | zakotwiczony (domyślnie `true`); `false` = fizyka w trybie Graj ([PHYSICS.md](PHYSICS.md)) |
| `part.canCollide` | bool | czy zderza się z innymi (domyślnie `true`) |
| `part.drawDistance` | float | odległość rysowania w m (zapisywana, gdy > 0; brak = bez limitu) |
| `part.material` | uint64 | UUID obiektu klasy Material; brak / `0` = zwykłe oświetlenie ([SHADERS.md](SHADERS.md)) |
| `part.materialParams` | obiekt | wartości parametrów materiału tylko dla tego Partu: nazwa → `[x, y, z, w]` (zapisywane gdy niepuste) |
| `attrs` | obiekt | własne dane obiektu (Lua `obj.attrs`, Właściwości → Atrybuty): liczba, bool, tekst, `{"vec3": [x,y,z]}`, `{"color": [r,g,b]}`; zapisywane tylko gdy niepuste |
| `script.source` | string | kod Lua skryptu (zob. [SCRIPTING.md](SCRIPTING.md)) |
| `script.enabled` | bool | czy skrypt uruchamia się w trybie Graj |
| `material.source` | string | kod GLSL materiału (shader „surface”) |
| `material.params` | obiekt | wartości parametrów: nazwa → `[x, y, z, w]` (tylko te zmienione względem kodu) |
| `material.textures` | obiekt | tekstury (`sampler2D`) zmienione względem kodu: nazwa → ścieżka (względna) |
| `material.transparent` | bool | mieszanie wg `s.alpha` |
| `material.doubleSided` | bool | rysowanie tylnych ścian |
| `light.type` | string | `Point` (we wszystkie strony) albo `Spot` (reflektor wzdłuż −Z obiektu) |
| `light.color` | vec3 | kolor RGB 0–1 |
| `light.brightness` | number | jasność (1 m od lampy: 1 = pełne słońce) |
| `light.range` | number | zasięg w metrach |
| `light.angle` | number | pełny kąt stożka reflektora w stopniach (1–179) |
| `light.enabled` | bool | czy świeci |

Brak `physics` / `player` / `post` w starszych plikach = wartości domyślne (jak w przykładzie). `post` to ekspozycja
(`exposure` w EV, przy `autoExposure` jako korekta) i efekty (bloom, kontrast, nasycenie, temperatura −1..1, winieta).

Obiekt ma `part` (klasa Part), `script` (klasa Script), `material` (klasa Material), `light` (klasa Light) albo
żadne z nich (Folder). Przykład skryptu:

```json
{ "id": 555, "name": "Obrot", "parent": 9876543210987, "transform": { "position": [0,0,0], "rotation": [1,0,0,0], "scale": [1,1,1] },
  "script": { "source": "print('hej')\n", "enabled": true } }
```

Encje są zapisywane **w głąb** (rodzic przed dziećmi, dzieci w kolejności z Eksploratora), więc odczyt może
od razu podpiąć dziecko do rodzica. Brakujące pola przyjmują wartości domyślne.

Zapis → odczyt → zapis daje identyczny tekst (sprawdza to test `sceneSerialization`).

## Plik materiału `.kmat`

Jeden materiał poza sceną (biblioteka, [SHADERS.md](SHADERS.md)): obiekt JSON z polami jak `material` powyżej
oraz `"kmat": 1` (wersja) i `"name"`. Wymagane jest tylko `source`. Odczyt/zapis:
`SceneSerializer::materialFromKmat` / `materialToKmat` (test `materialData`).

```json
{ "kmat": 1, "name": "Cegla", "source": "uniform sampler2D Tekstura = \"assets/textures/cegla.png\";\n...",
  "params": {}, "textures": {}, "transparent": false, "doubleSided": false }
```

## Zmiany formatu

1. Nowe opcjonalne pole: dodaj z wartością domyślną, wersja bez zmian.
2. Zmiana znaczenia lub usunięcie pola: zwiększ `SceneSerializer::kFormatVersion`, dodaj konwersję starych plików
   w `fromJson` i opisz zmianę tutaj.
