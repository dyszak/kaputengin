# Skrypty Lua – Kaput Lua API

Skrypty piszemy w **Lua 5.4**. Interfejs edytora przypomina Roblox Studio, ale API skryptów jest własne.
Najważniejsze różnice:

- **Krótko i spójnie:** wszystkie nazwy w `lowerCamelCase`, właściwości zwykłymi polami (`obj.position`),
  jedna metoda zdarzeń `obj:on("touch", fn)` zamiast osobnych obiektów-sygnałów.
- **Prawdziwa matematyka 3D:** wartości `vec3`, `quat` (obroty bez problemów kątów Eulera), `color` (hex, HSV).
  Pozycje mają pełną precyzję `double`, więc działają tysiące kilometrów od środka świata.
- **Bogate zdarzenia:** `touch` podaje punkt styku, normalną i prędkość uderzenia, jest też `touchEnd` i `destroy`.
- **Czas bez pułapek:** `wait`, `delay` i `every` liczą czas gry, a każdy timer można zatrzymać.
- **Dane obiektów:** `obj.attrs` to własne pola zapisywane w pliku sceny i edytowalne we Właściwościach.
- **Zapytania:** `scene.raycast` (dokładne kształty fizyki i teren), ścieżki `scene.find("Domek/Ściana")`.
- **Edytor kodu w Kaput Studio:** kolorowanie składni, podpowiedzi API, sygnatury, sprawdzanie składni na bieżąco,
  a **Ctrl+klik** (lub F1) na funkcji otwiera jej dokumentację w zakładce **Dokumentacja API** (zob. [EDITOR.md](EDITOR.md)).
  Dla VS Code: definicje typów [api/kaput.lua](api/kaput.lua) dla rozszerzenia Lua (LuaLS).

```lua
-- self = obiekt, w którym leży skrypt
self.color = color.hex("#ff8040")

self:on("touch", function(other, contact)
    if other and player and player:owns(other) and contact.speed > 3 then
        log.info("Gracz uderzył w", self, "z prędkością", contact.speed)
    end
end)

scene.on("update", function(dt)
    self:rotate(vec3.up, 90 * dt)          -- 90°/s wokół osi Y
end)

every(2, function()
    scene.create("Part", {
        position = self.position + vec3(0, 6, 0),
        color = color.hsv(math.random(0, 360), 0.8, 1),
        attrs = { punkty = 10 },
    })
end)
```

Skrypty działają tylko w trybie **Graj** (F5) albo **Uruchom** (F8). Edytor ich nie wykonuje.

## Zmienne globalne

| Nazwa | Opis |
|---|---|
| `self` | obiekt, w którym leży skrypt (jego rodzic), albo `nil` dla skryptu w korzeniu sceny |
| `script` | sam obiekt skryptu |
| `scene` | scena: wyszukiwanie, tworzenie, raycast, zdarzenie `update`, grawitacja |
| `player` | postać gracza (tylko w trybie Graj; w trybie Uruchom `nil`) |
| `input` | klawiatura i mysz |
| `time` | `time.now` (s od startu), `time.delta` (czas ostatniej klatki), `time.frame` (numer klatki) |
| `vec3`, `quat`, `color` | typy wartości |
| `log` | `log.info(...)`, `log.warn(...)`, `log.error(...)` do Konsoli; `print` = `log.info` |

### Czas i współbieżność

Każdy skrypt i każde wywołanie zdarzenia działa we własnej korutynie, więc wszędzie można czekać.

| Funkcja | Opis |
|---|---|
| `wait(s)` | czeka `s` sekund czasu gry i zwraca faktyczny czas czekania; `wait()` czeka do następnej klatki |
| `spawn(fn, ...)` | uruchamia `fn` od razu w nowej korutynie |
| `delay(s, fn)` | wywołuje `fn` raz, po `s` sekundach; zwraca `Connection` (`:off()` anuluje) |
| `every(s, fn)` | wywołuje `fn` co `s` sekund; zwraca `Connection` (`:off()` zatrzymuje) |

Pętla bez `wait()` jest przerywana po ok. 1 s z błędem, a edytor się nie zawiesza.

## scene

| Funkcja / pole | Opis |
|---|---|
| `scene.find(ścieżka)` | obiekt po ścieżce od korzenia: `"Domek/Ściana"`, albo `nil` |
| `scene.findAll(nazwa)` | tablica wszystkich obiektów o tej nazwie (w całej scenie) |
| `scene.children()` | obiekty w korzeniu sceny |
| `scene.create(klasa, pola?)` | nowy obiekt: `"Part"`, `"Folder"`, `"Material"` (z kodem przykładowym) albo `"Light"` (`lightType = "spot"` świeci w dół), a `pola` to dowolne zapisywalne pola obiektu (także `parent`, `attrs`). Nowy Part ma rozmiar 2×2×2 i `anchored = false`, więc spada |
| `scene.raycast(skąd, kierunek, zasięg?, pomiń?)` | promień (domyślny zasięg 1000 m); `pomiń` = obiekt albo tablica obiektów. Zwraca `nil` albo `{ object, terrain, position, normal, distance }` (`object = nil` przy trafieniu w teren) |
| `scene.on("update", fn(dt))` | `fn` co klatkę; zwraca `Connection` |
| `scene.gravity` | `vec3`, zapis zmienia grawitację w trakcie gry |
| `scene.name` | nazwa sceny |

## Obiekty

Obiekt to uchwyt do encji sceny. Po `:destroy()` pola `alive` i `id` dalej działają, a pozostałe zgłaszają błąd.

### Pola wszystkich obiektów

| Pole | Typ | Zapis | Opis |
|---|---|---|---|
| `name` | string | tak | nazwa (może się powtarzać) |
| `class` | string | – | `"Part"`, `"Folder"`, `"Script"`, `"Material"`, `"Light"` |
| `id` | string | – | trwały identyfikator (16 znaków hex), taki sam po zapisie i odczycie sceny |
| `alive` | boolean | – | `false` po usunięciu |
| `parent` | obiekt / nil | tak | rodzic (`nil` = korzeń sceny); pozycja w świecie zostaje |
| `position` | vec3 | tak | pozycja **w świecie** |
| `rotation` | quat | tak | obrót w świecie |
| `localPosition`, `localRotation` | vec3, quat | tak | względem rodzica |
| `size` | vec3 | tak | rozmiar w metrach (skala lokalna) |
| `attrs` | tabela | tak | własne dane: `obj.attrs.hp = 100`; wartości: number, boolean, string, vec3, color; `nil` usuwa; `pairs(obj.attrs)` działa |

### Pola Partów

| Pole | Typ | Zapis | Opis |
|---|---|---|---|
| `color` | color | tak | kolor (przyjmuje też tekst `"#rrggbb"`) |
| `shape` | string | tak | `"block"`, `"sphere"`, `"cylinder"`, `"wedge"`, `"plane"` |
| `anchored` | boolean | tak | zakotwiczony = stoi; `false` = fizyka |
| `collide` | boolean | tak | czy zderza się z innymi i z graczem |
| `drawDistance` | number | tak | odległość rysowania w m (dalej Part i jego cień znikają); `0` = bez limitu |
| `velocity` | vec3 | tak | prędkość liniowa (m/s) |
| `angularVelocity` | vec3 | tak | prędkość obrotowa (rad/s, wokół osi wektora) |
| `mass` | number | – | masa w kg (0 dla zakotwiczonych i przed pierwszą klatką fizyki) |
| `material` | Object? | tak | materiał z własnym shaderem ([SHADERS.md](SHADERS.md)); `nil` = zwykłe oświetlenie |

Skrypt ma pole `enabled` (zapisywalne). Zmiana działa przy następnym starcie gry.

### Materiały

Materiał (klasa `Material`) to obiekt z kodem GLSL – zob. [SHADERS.md](SHADERS.md). Zmiany widać od razu.

| Pole / metoda | Opis |
|---|---|
| `source` | kod shadera (string, zapisywalny – nowy kod kompiluje się w tle) |
| `transparent`, `doubleSided` | boolean: mieszanie wg `s.alpha`; rysowanie tylnych ścian |
| `:setParam(nazwa, wartość)` | wartość parametru `uniform`: number (`float`/`int`), boolean, `color`, `vec3`, tabela `{x, y}` / `{x, y, z, w}` (`vec2`/`vec4`), string (`sampler2D` – ścieżka obrazu); `nil` = wartość z kodu; nieznana nazwa albo zły typ = błąd |
| `:param(nazwa)` | aktualna wartość parametru (domyślna z kodu, jeśli nie ustawiono); tekstura = ścieżka |

Na **Parcie z materiałem** `part:setParam(nazwa, wartość)` ustawia wartość tylko dla tego Partu
(`nil` = jak w materiale), a `part:param(nazwa)` zwraca wartość Partu > materiału > z kodu. Tekstur nie da się
ustawić per Part (błąd); Part bez materiału = błąd.

```lua
local lawa = scene.find("Materialy/Lawa")
scene.find("Kostka").material = lawa
scene.on("update", function(dt)
    lawa:setParam("Speed", 0.25 + math.sin(time()) * 0.2)
end)
```

```lua
for _, sciana in ipairs(scene.find("Domek"):children()) do
    sciana:setParam("Odcien", color(math.random(), 1, 1))   -- każda ściana inna, jeden materiał
end
```

### Światła

Obiekt klasy Light (panel Wstaw → Lampa / Reflektor albo `scene.create("Light", {...})`). Pozycja i obrót jak
u każdego obiektu – lampa wewnątrz Partu porusza się razem z nim.

| Pole | Typ | Opis |
|---|---|---|
| `lightType` | string | `"point"` (we wszystkie strony) albo `"spot"` (reflektor wzdłuż −Z obiektu, `rotation`) |
| `color` | color | kolor światła |
| `brightness` | number | jasność (1 m od lampy jasność 1 = pełne słońce); duże wartości dają poświatę |
| `range` | number | zasięg w metrach – mniejszy jest tańszy |
| `angle` | number | pełny kąt stożka reflektora w stopniach (1–179) |
| `enabled` | boolean | czy świeci |

```lua
local lampa = scene.create("Light", { parent = self, color = color(1, 0.6, 0.3), brightness = 8, range = 20 })
scene.on("update", function()
    lampa.brightness = 8 + math.sin(time.now * 13) * 0.8 -- migotanie płomienia
end)
```

### Metody

| Metoda | Opis |
|---|---|
| `:on(zdarzenie, fn)` | `"touch"` → `fn(other, contact)`, `"touchEnd"` → `fn(other)`, `"destroy"` → `fn()`; zwraca `Connection` |
| `:destroy()` | usuwa obiekt razem z dziećmi |
| `:clone(pola?)` | głęboka kopia z tym samym rodzicem, z opcjonalnie zmienionymi polami |
| `:child(nazwa)` | bezpośrednie dziecko o nazwie albo `nil` |
| `:find(ścieżka)` | potomek po ścieżce `"a/b/c"` |
| `:children()`, `:descendants()` | tablice obiektów |
| `:isA(klasa)` | `"Part"`, `"Folder"`, `"Script"`, `"Material"` albo `"Object"` (każdy obiekt) |
| `:isDescendantOf(obj)` | czy leży (pośrednio) w `obj` |
| `:translate(v)` | przesunięcie w świecie |
| `:rotate(oś, stopnie)` | obrót wokół osi świata, w miejscu |
| `:lookAt(cel, góra?)` | obraca tak, by przód (−Z) patrzył na punkt `vec3` albo obiekt |
| `:applyImpulse(v)`, `:applyAngularImpulse(v)` | impuls (kg·m/s) dla niezakotwiczonego Partu |

### Zdarzenie touch

```lua
obj:on("touch", function(other, contact)
    -- other:   dotknięty obiekt albo nil, gdy to teren
    -- contact: position (vec3), normal (vec3, od obj w stronę other), speed (m/s), terrain (boolean)
end)
```

`touch` przychodzi raz na początku kontaktu dwóch obiektów, a `touchEnd` przy jego końcu (również gdy obiekt
zostanie usunięty). Kontakty liczy fizyka, więc dotyczą obiektów z kolizją (`collide = true`). Dwa zakotwiczone
Party nie generują kontaktu. Szczegóły: [PHYSICS.md](PHYSICS.md).

## player

Istnieje tylko w trybie **Graj**. Domyślne wartości ustawiasz w Eksploratorze → **Player**.

| Pole / metoda | Opis |
|---|---|
| `player.object` | Folder `Gracz` z częściami wyglądu |
| `player.body` | część, która „dotyka” (kontakty gracza przychodzą od niej) |
| `player.position` | pozycja stóp; zapis = teleport |
| `player.velocity`, `player.grounded` | tylko odczyt |
| `player.walkSpeed`, `player.jumpSpeed` | m/s, zapisywalne w trakcie gry |
| `player:owns(obj)` | czy `obj` jest częścią postaci, np. w `touch` |
| `player:teleport(v)` | teleport z wyzerowaniem prędkości |
| `player:on("touch" \| "touchEnd", fn)` | kontakty postaci |

## input

| Funkcja | Opis |
|---|---|
| `input.down(klawisz)` | wciśnięty teraz |
| `input.pressed(klawisz)`, `input.released(klawisz)` | wciśnięty / puszczony w tej klatce |
| `input.axis(minus, plus)` | `-1`, `0` albo `1`, np. `input.axis("a", "d")` |

Nazwy klawiszy:

- litery `"a"`–`"z"` i cyfry `"0"`–`"9"`;
- `"space"`, `"shift"`, `"ctrl"`, `"alt"`, `"enter"`, `"escape"`, `"tab"`, `"backspace"`;
- strzałki `"up"`, `"down"`, `"left"`, `"right"`;
- `"f1"`–`"f12"`;
- myszka `"mouse1"` (lewy), `"mouse2"` (prawy), `"mouse3"` (środkowy).

Gdy kursor jest w polu tekstowym (np. edytor kodu), gra nie dostaje klawiszy. W trybie Graj klawisze WASD
i Spacja sterują też postacią.

## Typy wartości

Wartości są niezmienne: `v.x = 1` nie działa, zamiast tego zapisz `v = v:with{x = 1}`.

**vec3**

- tworzenie: `vec3(x, y, z)`, `vec3(s)` (wszystkie składowe równe), `vec3()` (zero);
- stałe: `vec3.zero`, `one`, `up`, `down`, `right`, `left`, `forward` (−Z), `back`;
- pola: `x y z length lengthSquared normalized`;
- metody: `:dot(b)`, `:cross(b)`, `:lerp(b, t)`, `:distance(b)`, `:angle(b)` (w stopniach), `:with{x=?, y=?, z=?}`;
- operatory: `+ - * /` (także z liczbą), jednoargumentowy `-`, `==`.

**quat** (obrót)

- tworzenie: `quat.euler(x, y, z)` (stopnie), `quat.axis(oś, stopnie)`, `quat.lookAt(kierunek, góra?)`;
- stała: `quat.identity`;
- operatory: `q1 * q2` (złożenie obrotów), `q * v` (obrót wektora), `==`;
- pola: `euler` (vec3 w stopniach), `forward`, `up`, `right`;
- metody: `:inverse()`, `:slerp(b, t)`.

**color** (składowe 0–1)

- tworzenie: `color(r, g, b)`, `color.rgb(255, 128, 0)`, `color.hex("#ff8000")`, `color.hsv(h°, s, v)`;
- gotowe kolory: `white black gray red green blue yellow orange purple`;
- pola: `r g b hex`;
- metoda: `:lerp(b, t)`.

**Connection** (wynik `:on`, `scene.on`, `delay`, `every`)

- `:off()` odłącza;
- `active` mówi, czy połączenie jeszcze działa.

## Zachowanie

- Każdy skrypt ma własne zmienne globalne (osobne `_ENV`). Odczyt nieznanych nazw trafia do wspólnych globalnych,
  a wspólny stan między skryptami trzymaj jawnie w `_G` albo w `attrs` obiektów.
- Błąd w skrypcie trafia do Konsoli (`Rodzic.Skrypt:linia: komunikat`) i **nie zatrzymuje gry**.
- Kolejność w klatce: fizyka → `touch`/`touchEnd` → wznowienie `wait` → `delay`/`every` → `destroy` → `update`.
- Piaskownica: dostępne `math`, `string`, `table`, `coroutine`, `utf8`. **Brak** `io`, `os`, `require`, `dofile`,
  `loadfile` i `debug`.
- Kierunki: oś Y w górę, przód obiektu to −Z (`vec3.forward`), obroty w stopniach (poza `angularVelocity`).

## Dla osób znających Roblox

| Roblox (Luau) | kaputengin |
|---|---|
| `script.Parent` | `self` |
| `Instance.new("Part")` + ustawianie pól | `scene.create("Part", { ... })` |
| `part.Touched:Connect(fn(hit))` | `obj:on("touch", fn(other, contact))` z punktem, normalną i prędkością |
| `TouchEnded`, `Destroying` | `"touchEnd"`, `"destroy"` |
| `RunService.Heartbeat:Connect` | `scene.on("update", fn)` |
| `task.wait`, `task.delay` | `wait`, `delay`; do tego `every` z `:off()` |
| `CFrame` | `position` + `rotation` (`quat`), `:lookAt`, `:rotate` |
| `Vector3.new`, `Color3.fromRGB` | `vec3(...)`, `color.rgb(...)`, `color.hex`, `color.hsv` |
| `workspace:FindFirstChild("A"):FindFirstChild("B")` | `scene.find("A/B")` |
| `workspace:Raycast(o, dir * len, params)` | `scene.raycast(o, dir, len, pomiń)` |
| `:SetAttribute` / `:GetAttribute` | `obj.attrs.nazwa` |
| `hit.Parent:FindFirstChild("Humanoid")` | `player:owns(other)` |
| `UserInputService` | `input.down("w")`, `input.axis("a", "d")` |

## Implementacja

Kod jest w `engine/src/scripting/ScriptEngine.cpp` (biblioteka `kaput_core`), a testy w `tests/engine_tests.cpp`
(`luaScripts`, `luaPhysics`, `deleteDuringPlay`). Lua jest kompilowana jako C++, więc błędy Lua są wyjątkami
i nie omijają destruktorów. Jak dodać pole lub funkcję: [CONTRIBUTING.md](CONTRIBUTING.md#nowe-api-lua).
Każda zmiana API wymaga też aktualizacji tego pliku, [api/kaput.lua](api/kaput.lua) i bazy dokumentacji edytora
`engine/src/scripting/ApiDocs.cpp` (test `apiDocs` pilnuje, żeby baza zgadzała się z silnikiem).
