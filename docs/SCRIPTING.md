# Skrypty Lua

Skrypty piszesz w **Lua 5.4**, z API wzorowanym na Roblox (Luau) – większość prostych skryptów z Robloxa
przeniesiesz po drobnych zmianach. Skrypt to obiekt klasy `Script` w Eksploratorze (zwykle dziecko Partu)
i działa tylko w trybie **Graj** (F5). **Stop** (Shift+F5) przywraca scenę sprzed gry.

```lua
-- Skrypt w Parcie: kula podskakuje i zmienia kolor.
local part = script.Parent
local start = part.Position
local t = 0

RunService.Heartbeat:Connect(function(dt)
    t = t + dt
    part.Position = start + Vector3.new(0, math.abs(math.sin(t * 3)) * 4, 0)
    part.Color = Color3.new(0.2, 0.55 + 0.4 * math.sin(t), 0.95)
end)

task.wait(2)
print("minęły 2 sekundy")
```

## API

### Globalne

| Nazwa | Opis |
|---|---|
| `script` | obiekt tego skryptu; `script.Parent` to obiekt, w którym leży |
| `workspace` | korzeń sceny (`workspace:FindFirstChild("Domek")`) |
| `game:GetService("RunService")`, `RunService` | `RunService.Heartbeat:Connect(function(dt) ... end)` – co klatkę |
| `task.wait(s)` | czeka `s` sekund (czasu gry), zwraca faktyczny czas czekania |
| `task.spawn(fn, ...)` | uruchamia funkcję w nowym wątku (może używać `task.wait`) |
| `print(...)`, `warn(...)` | do Konsoli edytora |
| `time()` | sekundy od naciśnięcia Graj |
| `Instance.new("Part" \| "Folder", parent?)` | tworzy obiekt (bez rodzica – w workspace) |

Dostępne biblioteki standardowe: `math`, `string`, `table`, `coroutine`, `utf8`. **Brak** `io`, `os`, `require`,
`dofile`, `loadfile`, `debug` (piaskownica – skrypty z sieci nie mają dostępu do dysku).

### Obiekty (Instance)

| Pole | Klasy | Odczyt/zapis | Opis |
|---|---|---|---|
| `Name` | wszystkie | rw | nazwa |
| `ClassName` | wszystkie | r | `Part`, `Script`, `Folder`, `Workspace` |
| `Parent` | wszystkie | rw | rodzic (`nil` przy zapisie = workspace) |
| `Position` | wszystkie | rw | pozycja **w świecie** (`Vector3`) |
| `Rotation` | wszystkie | rw | obrót lokalny w stopniach (`Vector3`, kąty Eulera) |
| `Size` | wszystkie | rw | rozmiar (skala lokalna) w metrach |
| `Color` | Part | rw | `Color3` |
| `Shape` | Part | rw | `"Block"`, `"Sphere"`, `"Cylinder"`, `"Wedge"`, `"Plane"` |
| `Enabled` | Script | rw | czy skrypt jest włączony (działa przy następnym Graj) |

Metody: `:Destroy()`, `:Clone()` (kopia z tym samym rodzicem), `:FindFirstChild(nazwa)`, `:GetChildren()`,
`:IsA(klasa)` (`"BasePart"` pasuje do Part).

### Typy

- `Vector3.new(x, y, z)`, `Vector3.zero`, `Vector3.one`; pola `X Y Z Magnitude Unit`; metody `:Dot(v)`, `:Cross(v)`,
  `:Lerp(v, t)`; operatory `+ - * /` (także z liczbą), `-v`, `==`.
- `Color3.new(r, g, b)` (0–1), `Color3.fromRGB(r, g, b)` (0–255); pola `R G B`.
- Połączenie z `Connect` ma `:Disconnect()` i pole `Connected`.

## Zachowanie

- Każdy skrypt ma własne zmienne globalne (osobne `_ENV`); odczyt nieznanych nazw trafia do wspólnych globalnych.
- Błąd w skrypcie trafia do Konsoli (`Nazwa.Skryptu:linia: komunikat`) i **nie zatrzymuje gry** – inne skrypty działają dalej.
- Pętla bez `task.wait()` jest przerywana po ~1 s z komunikatem błędu (edytor się nie zawiesi).
- Każde wywołanie Heartbeat działa w osobnym wątku, więc może użyć `task.wait`.
- Obiekty w skrypcie to „uchwyty” przez UUID: po `Destroy()` dostęp do pól zgłasza błąd.

### Różnice względem Roblox

| Roblox | kaputengin |
|---|---|
| Luau (typy, `+=`) | Lua 5.4 (bez `+=`, bez adnotacji typów) |
| `CFrame` | na razie `Position` + `Rotation` (stopnie) |
| `part.Parent = nil` usuwa ze świata | przenosi do workspace (użyj `:Destroy()`) |
| `:Clone()` bez rodzica | kopia trafia do tego samego rodzica |
| `wait()` | `task.wait()` |

## Implementacja

`engine/src/scripting/ScriptEngine.cpp` (biblioteka `kaput_core`, testy w `tests/engine_tests.cpp`).
Lua jest kompilowana jako C++, więc błędy Lua są wyjątkami i nie omijają destruktorów C++.
Jak dodać nowe pole lub funkcję: zob. [CONTRIBUTING.md](CONTRIBUTING.md#nowe-api-lua).
