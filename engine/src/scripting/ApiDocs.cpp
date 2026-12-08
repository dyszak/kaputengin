#include "kaput/scripting/ApiDocs.h"

#include "CompletionUtil.h"

#include "kaput/scripting/LuaLexer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace kaput::scripting {
namespace {

using K = ApiKind;
using detail::matchScore;
using detail::sortAndTrim;

// clang-format off
// Kolejnosc: grupy w kolejnosci wyswietlania w dokumentacji edytora.
const ApiEntry kEntries[] = {
    // ---------------------------------------------------------------- globalne
    {"", "self", K::Field, "Object", "", "self: Object?",
     "Obiekt, w którym leży skrypt (jego rodzic). nil dla skryptu w korzeniu sceny.",
     "Najczęściej używana zmienna w skryptach. Skrypt wstawiony do Partu steruje tym Partem.\n\n"
     "self.color = color.red\n"
     "self:on(\"touch\", function(other) log.info(\"dotknięto\", self) end)"},
    {"", "script", K::Field, "Object", "", "script: Object",
     "Sam obiekt skryptu (klasa Script).",
     "Przydatne np. do wyłączenia skryptu: script.enabled = false (działa przy następnym starcie gry)."},
    {"", "scene", K::Module, "scene", "", "scene",
     "Scena: wyszukiwanie i tworzenie obiektów, raycast, zdarzenie update, grawitacja.", ""},
    {"", "player", K::Module, "Player", "", "player: Player?",
     "Postać gracza. Istnieje tylko w trybie Graj (F5); w trybie Uruchom (F8) jest nil.",
     "if player then\n    player.walkSpeed = 12\nend"},
    {"", "input", K::Module, "input", "", "input", "Klawiatura i mysz.", ""},
    {"", "time", K::Module, "time", "", "time", "Czas gry: time.now, time.delta, time.frame.", ""},
    {"", "log", K::Module, "log", "", "log", "Komunikaty w Konsoli: log.info, log.warn, log.error.", ""},
    {"", "vec3", K::Function, "vec3lib", "vec3", "vec3(x: number, y: number, z: number) -> vec3",
     "Tworzy wektor 3D. vec3(s) = wszystkie składowe równe, vec3() = zero.",
     "local cel = self.position + vec3(0, 5, 0)\n"
     "local kierunek = (cel - self.position).normalized"},
    {"", "quat", K::Module, "quatlib", "", "quat",
     "Obroty (kwaterniony): quat.euler, quat.axis, quat.lookAt, quat.identity.",
     "Kwaterniony nie mają problemu blokady osi (gimbal lock) i dobrze się interpolują (:slerp).\n\n"
     "self.rotation = quat.euler(0, 45, 0)"},
    {"", "color", K::Function, "colorlib", "color", "color(r: number, g: number, b: number) -> color",
     "Tworzy kolor ze składowych 0-1. Zobacz też color.rgb, color.hex, color.hsv.",
     "self.color = color(1, 0.5, 0)\nself.color = color.hex(\"#ff8000\")"},
    {"", "wait", K::Function, "", "number", "wait(seconds: number?) -> number",
     "Czeka podaną liczbę sekund czasu gry; bez argumentu - do następnej klatki. Zwraca faktyczny czas czekania.",
     "Każdy skrypt i każde wywołanie zdarzenia działa we własnej korutynie, więc wait() można wywołać wszędzie.\n\n"
     "while true do\n    self.color = color.red\n    wait(0.5)\n    self.color = color.blue\n    wait(0.5)\nend"},
    {"", "spawn", K::Function, "", "", "spawn(fn: function, ...)",
     "Uruchamia funkcję od razu w nowej korutynie (nie blokuje bieżącego kodu).", ""},
    {"", "delay", K::Function, "", "Connection", "delay(seconds: number, fn: function) -> Connection",
     "Wywołuje funkcję raz, po podanym czasie. :off() na wyniku anuluje.",
     "local c = delay(3, function() self:destroy() end)\n-- c:off() anuluje"},
    {"", "every", K::Function, "", "Connection", "every(seconds: number, fn: function) -> Connection",
     "Wywołuje funkcję co podany czas. :off() na wyniku zatrzymuje.",
     "local timer = every(1, function() log.info(time.now) end)\n"
     "delay(5, function() timer:off() end)"},
    {"", "print", K::Function, "", "", "print(...)", "Wypisuje wartości w Konsoli (to samo co log.info).", ""},
    // Lua
    {"", "pairs", K::Function, "", "", "pairs(t: table)", "Iteracja po wszystkich parach klucz-wartość tabeli.",
     "for nazwa, wartosc in pairs(self.attrs) do\n    log.info(nazwa, wartosc)\nend"},
    {"", "ipairs", K::Function, "", "", "ipairs(t: table)", "Iteracja po elementach tablicy (1, 2, 3...).",
     "for i, dziecko in ipairs(self:children()) do\n    dziecko.color = color.red\nend"},
    {"", "next", K::Function, "", "", "next(t: table, key?) -> key, value", "Następna para tabeli (next(t) == nil - tabela pusta).", ""},
    {"", "select", K::Function, "", "", "select(n, ...)", "Argumenty od n-tego; select(\"#\", ...) - liczba argumentów.", ""},
    {"", "type", K::Function, "", "string", "type(v) -> string", "Typ wartości Lua: \"nil\", \"number\", \"string\", \"table\", \"userdata\"...", ""},
    {"", "tostring", K::Function, "", "string", "tostring(v) -> string", "Zamienia wartość na tekst.", ""},
    {"", "tonumber", K::Function, "", "number", "tonumber(v, base?) -> number?", "Zamienia tekst na liczbę (nil, gdy się nie da).", ""},
    {"", "pcall", K::Function, "", "", "pcall(fn, ...) -> ok, ...", "Wywołuje funkcję i łapie błąd: zwraca false i komunikat zamiast przerywać skrypt.", ""},
    {"", "error", K::Function, "", "", "error(message, level?)", "Zgłasza błąd (trafia do Konsoli z numerem linii).", ""},
    {"", "assert", K::Function, "", "", "assert(v, message?)", "Zgłasza błąd, gdy v jest false lub nil.", ""},
    {"", "setmetatable", K::Function, "", "table", "setmetatable(t, mt) -> table", "Ustawia metatabelę tabeli (klasy, operatory).", ""},
    {"", "getmetatable", K::Function, "", "table", "getmetatable(t) -> table?", "Metatabela wartości.", ""},
    {"", "math", K::Module, "math", "", "math", "Funkcje matematyczne Lua.", ""},
    {"", "string", K::Module, "string", "", "string", "Operacje na tekście (także jako metody: s:upper()).", ""},
    {"", "table", K::Module, "table", "", "table", "Operacje na tablicach.", ""},
    {"", "coroutine", K::Module, "coroutine", "", "coroutine", "Korutyny Lua (zwykle wystarczą spawn/wait).", ""},
    {"", "utf8", K::Module, "utf8", "", "utf8", "Operacje na tekście UTF-8 (polskie znaki): utf8.len, utf8.char...", ""},

    // ---------------------------------------------------------------- scene
    {"scene", "find", K::Function, "", "Object", "scene.find(path: string) -> Object?",
     "Obiekt po ścieżce od korzenia sceny, np. \"Domek/Ściana\". nil, gdy nie ma.",
     "local drzwi = scene.find(\"Domek/Drzwi\")\nif drzwi then drzwi.collide = false end"},
    {"scene", "findAll", K::Function, "", "Object[]", "scene.findAll(name: string) -> Object[]",
     "Wszystkie obiekty o podanej nazwie w całej scenie.",
     "for _, moneta in ipairs(scene.findAll(\"Moneta\")) do\n    moneta:rotate(vec3.up, 45)\nend"},
    {"scene", "children", K::Function, "", "Object[]", "scene.children() -> Object[]", "Obiekty w korzeniu sceny.", ""},
    {"scene", "create", K::Function, "", "Object", "scene.create(class: \"Part\"|\"Folder\"|\"Material\"|\"Light\", props: table?) -> Object",
     "Tworzy nowy obiekt. props = dowolne zapisywalne pola (także parent i attrs).",
     "Nowy Part ma rozmiar 2x2x2 i anchored = false, więc od razu spada.\n"
     "Light z lightType = \"spot\" od razu świeci w dół.\n\n"
     "scene.create(\"Light\", { parent = self, color = color(1, 0.6, 0.3), brightness = 8, range = 20 })\n\n"
     "scene.create(\"Part\", {\n    position = self.position + vec3(0, 10, 0),\n    color = color.hsv(200, 0.8, 1),\n"
     "    shape = \"sphere\",\n    attrs = { punkty = 10 },\n})"},
    {"scene", "raycast", K::Function, "", "RayHit",
     "scene.raycast(origin: vec3, direction: vec3, maxDistance: number?, ignore: Object|Object[]?) -> RayHit?",
     "Promień: najbliższe trafienie w Part z kolizją albo teren (domyślny zasięg 1000 m).",
     "W trybie gry używa dokładnych kształtów fizyki i terenu.\n\n"
     "local hit = scene.raycast(self.position, vec3.down, 50, self)\n"
     "if hit then log.info(\"pod spodem:\", hit.object or \"teren\", hit.distance) end"},
    {"scene", "on", K::Function, "", "Connection", "scene.on(\"update\", fn(dt: number)) -> Connection",
     "Funkcja wywoływana co klatkę (dt = czas klatki w sekundach).",
     "scene.on(\"update\", function(dt)\n    self:rotate(vec3.up, 90 * dt)\nend)"},
    {"scene", "gravity", K::Field, "vec3", "", "scene.gravity: vec3",
     "Grawitacja (m/s²); zapis zmienia ją w trakcie gry. Domyślnie (0, -9.81, 0).", ""},
    {"scene", "name", K::Field, "string", "", "scene.name: string", "Nazwa sceny (tylko odczyt).", ""},
    {"scene", "update", K::Event, "", "", "\"update\" -> fn(dt: number)", "Zdarzenie co klatkę (scene.on).", ""},

    // ---------------------------------------------------------------- Object
    {"Object", "name", K::Field, "string", "", "obj.name: string", "Nazwa obiektu (może się powtarzać).", ""},
    {"Object", "class", K::Field, "string", "", "obj.class: string", "Klasa: \"Part\", \"Folder\" albo \"Script\" (tylko odczyt).", ""},
    {"Object", "id", K::Field, "string", "", "obj.id: string",
     "Trwały identyfikator (16 znaków hex) - taki sam po zapisie i odczycie sceny. Działa też po usunięciu.", ""},
    {"Object", "alive", K::Field, "boolean", "", "obj.alive: boolean", "false po usunięciu obiektu (:destroy albo usunięcie rodzica).", ""},
    {"Object", "parent", K::Field, "Object", "", "obj.parent: Object?",
     "Rodzic (nil = korzeń sceny). Zmiana przenosi obiekt w drzewie, pozycja w świecie zostaje.", ""},
    {"Object", "position", K::Field, "vec3", "", "obj.position: vec3", "Pozycja w świecie (pełna precyzja double).",
     "self.position = self.position + vec3(0, 1, 0)"},
    {"Object", "rotation", K::Field, "quat", "", "obj.rotation: quat", "Obrót w świecie.", "self.rotation = quat.euler(0, 90, 0)"},
    {"Object", "localPosition", K::Field, "vec3", "", "obj.localPosition: vec3", "Pozycja względem rodzica.", ""},
    {"Object", "localRotation", K::Field, "quat", "", "obj.localRotation: quat", "Obrót względem rodzica.", ""},
    {"Object", "size", K::Field, "vec3", "", "obj.size: vec3", "Rozmiar w metrach (skala lokalna).", ""},
    {"Object", "attrs", K::Field, "attrs", "", "obj.attrs: table",
     "Własne dane obiektu, zapisywane w scenie i edytowalne we Właściwościach (sekcja Atrybuty).",
     "Wartości: number, boolean, string, vec3, color. Przypisanie nil usuwa atrybut.\n\n"
     "self.attrs.hp = (self.attrs.hp or 100) - 10\nfor k, v in pairs(self.attrs) do log.info(k, v) end"},
    {"Object", "color", K::Field, "color", "", "obj.color: color", "Kolor Partu albo światła (przyjmuje też tekst \"#rrggbb\").", ""},
    {"Object", "brightness", K::Field, "number", "", "light.brightness: number",
     "Światło: jasność (1 m od lampy jasność 1 = pełne słońce). Duże wartości dają poświatę (bloom).",
     "-- migotanie płomienia\nscene.on(\"update\", function()\n    self.brightness = 6 + math.sin(time.now * 13) * 0.8\nend)"},
    {"Object", "range", K::Field, "number", "", "light.range: number",
     "Światło: zasięg w metrach - dalej światło gaśnie do zera. Mniejszy zasięg = szybciej.", ""},
    {"Object", "angle", K::Field, "number", "", "light.angle: number",
     "Reflektor: pełny kąt stożka w stopniach (1-179). Świeci wzdłuż osi -Z obiektu (obj.rotation).", ""},
    {"Object", "lightType", K::Field, "string", "", "light.lightType: string",
     "Rodzaj światła: \"point\" (we wszystkie strony) albo \"spot\" (reflektor).", ""},
    {"Object", "shape", K::Field, "string", "", "obj.shape: string",
     "Kształt Partu: \"block\", \"sphere\", \"cylinder\", \"wedge\", \"plane\".", ""},
    {"Object", "anchored", K::Field, "boolean", "", "obj.anchored: boolean",
     "Zakotwiczony Part stoi w miejscu; false = podlega fizyce (spada, toczy się).", ""},
    {"Object", "collide", K::Field, "boolean", "", "obj.collide: boolean", "Czy Part zderza się z innymi i z graczem.", ""},
    {"Object", "drawDistance", K::Field, "number", "", "obj.drawDistance: number",
     "Odległość rysowania Partu w metrach: dalej od kamery nie jest rysowany (ani jego cień); 0 = bez limitu.",
     "kamyk.drawDistance = 80"},
    {"Object", "velocity", K::Field, "vec3", "", "obj.velocity: vec3", "Prędkość liniowa Partu (m/s).",
     "kula.velocity = vec3.forward * 20"},
    {"Object", "angularVelocity", K::Field, "vec3", "", "obj.angularVelocity: vec3",
     "Prędkość obrotowa (rad/s, wokół osi wektora).", ""},
    {"Object", "mass", K::Field, "number", "", "obj.mass: number",
     "Masa w kg (tylko odczyt; 0 dla zakotwiczonych i przed pierwszą klatką fizyki).", ""},
    {"Object", "enabled", K::Field, "boolean", "", "obj.enabled: boolean",
     "Skrypt: czy uruchamia się przy starcie gry. Światło: czy świeci.", "lampa.enabled = not lampa.enabled"},
    {"Object", "material", K::Field, "Object", "", "part.material: Object?",
     "Part: materiał z własnym shaderem (obiekt klasy Material) albo nil = wygląd domyślny.",
     "local lawa = scene.find(\"Materialy/Lawa\")\nself.material = lawa\n\n-- powrót do zwykłego koloru\nself.material = nil"},
    {"Object", "setParam", K::Method, "", "", "material:setParam(name: string, value)",
     "Materiał albo Part z materiałem: ustawia parametr shadera (linia uniform w kodzie).",
     "Typ wartości zależy od parametru: float/int - liczba, bool - true/false, color - color, vec3 - vec3,\n"
     "vec2/vec4 - tabela {x, y[, z, w]}, sampler2D - ścieżka obrazu (tylko na materiale).\n"
     "Na Parcie wartość dotyczy tylko tego Partu (nil = jak w materiale).\n\n"
     "self:setParam(\"Tint\", color(1, 0, 0)) -- tylko ten Part\n"
     "local lawa = scene.find(\"Materialy/Lawa\")\nscene.on(\"update\", function()\n"
     "    lawa:setParam(\"Speed\", 1 + math.sin(time.now))\nend)"},
    {"Object", "param", K::Method, "", "", "material:param(name: string) -> value",
     "Materiał albo Part z materiałem: aktualna wartość parametru (Part > materiał > domyślna z kodu).", ""},
    {"Object", "source", K::Field, "string", "", "material.source: string",
     "Materiał: kod GLSL shadera. Zmiana z Lua kompiluje się w tle, do tego czasu działa poprzednia wersja.", ""},
    {"Object", "transparent", K::Field, "boolean", "", "material.transparent: boolean",
     "Materiał: przezroczystość (Surface.alpha), rysowany po obiektach nieprzezroczystych.", ""},
    {"Object", "doubleSided", K::Field, "boolean", "", "material.doubleSided: boolean",
     "Materiał: widoczne obie strony ścian (bez odrzucania tylnych).", ""},
    {"Object", "on", K::Method, "", "Connection", "obj:on(event: \"touch\"|\"touchEnd\"|\"destroy\", fn) -> Connection",
     "Podłącza funkcję do zdarzenia obiektu.",
     "self:on(\"touch\", function(other, contact)\n    if other and player and player:owns(other) then\n"
     "        log.info(\"gracz uderzył z prędkością\", contact.speed)\n    end\nend)"},
    {"Object", "destroy", K::Method, "", "", "obj:destroy()", "Usuwa obiekt razem z dziećmi (wywołuje zdarzenie destroy).", ""},
    {"Object", "clone", K::Method, "", "Object", "obj:clone(props: table?) -> Object",
     "Głęboka kopia (z dziećmi i atrybutami) z tym samym rodzicem; props zmienia pola kopii.",
     "local kopia = self:clone({ position = self.position + vec3(4, 0, 0) })"},
    {"Object", "child", K::Method, "", "Object", "obj:child(name: string) -> Object?", "Bezpośrednie dziecko o podanej nazwie.", ""},
    {"Object", "find", K::Method, "", "Object", "obj:find(path: string) -> Object?", "Potomek po ścieżce \"a/b/c\".", ""},
    {"Object", "children", K::Method, "", "Object[]", "obj:children() -> Object[]", "Bezpośrednie dzieci.", ""},
    {"Object", "descendants", K::Method, "", "Object[]", "obj:descendants() -> Object[]", "Wszyscy potomkowie (w głąb).", ""},
    {"Object", "isA", K::Method, "", "boolean", "obj:isA(class: string) -> boolean",
     "Czy obiekt jest danej klasy: \"Part\", \"Folder\", \"Script\", \"Material\", \"Light\" albo \"Object\" (każdy).", ""},
    {"Object", "isDescendantOf", K::Method, "", "boolean", "obj:isDescendantOf(ancestor: Object) -> boolean",
     "Czy obiekt leży (pośrednio) w podanym.", ""},
    {"Object", "translate", K::Method, "", "", "obj:translate(offset: vec3)", "Przesuwa obiekt w świecie.", ""},
    {"Object", "rotate", K::Method, "", "", "obj:rotate(axis: vec3, degrees: number)", "Obraca wokół osi świata, w miejscu.",
     "scene.on(\"update\", function(dt) self:rotate(vec3.up, 90 * dt) end)"},
    {"Object", "lookAt", K::Method, "", "", "obj:lookAt(target: vec3|Object, up: vec3?)",
     "Obraca obiekt tak, by przód (-Z) patrzył na punkt lub obiekt.", ""},
    {"Object", "applyImpulse", K::Method, "", "", "obj:applyImpulse(impulse: vec3)",
     "Pchnięcie niezakotwiczonego Partu (kg·m/s; wynik zależy od masy).", "self:applyImpulse(vec3.up * self.mass * 8)"},
    {"Object", "applyAngularImpulse", K::Method, "", "", "obj:applyAngularImpulse(impulse: vec3)",
     "Obrotowe pchnięcie niezakotwiczonego Partu.", ""},
    {"Object", "touch", K::Event, "", "", "\"touch\" -> fn(other: Object?, contact: Contact)",
     "Początek kontaktu z innym obiektem albo terenem (other = nil).",
     "contact: position, normal (od obiektu w stronę other), speed (m/s), terrain. Kontakty liczy fizyka, "
     "więc dotyczą obiektów z kolizją; dwa zakotwiczone Party nie generują kontaktu."},
    {"Object", "touchEnd", K::Event, "", "", "\"touchEnd\" -> fn(other: Object?)",
     "Koniec kontaktu (także gdy któryś obiekt zostanie usunięty).", ""},
    {"Object", "destroy", K::Event, "", "", "\"destroy\" -> fn()", "Obiekt został usunięty.", ""},

    // ---------------------------------------------------------------- Player
    {"Player", "object", K::Field, "Object", "", "player.object: Object", "Folder \"Gracz\" z częściami wyglądu postaci.", ""},
    {"Player", "body", K::Field, "Object", "", "player.body: Object", "Część postaci, która dotyka (od niej przychodzą kontakty).", ""},
    {"Player", "position", K::Field, "vec3", "", "player.position: vec3", "Pozycja stóp; zapis = teleport.", ""},
    {"Player", "velocity", K::Field, "vec3", "", "player.velocity: vec3", "Prędkość postaci (tylko odczyt).", ""},
    {"Player", "grounded", K::Field, "boolean", "", "player.grounded: boolean", "Czy postać stoi na ziemi (tylko odczyt).", ""},
    {"Player", "walkSpeed", K::Field, "number", "", "player.walkSpeed: number",
     "Prędkość chodzenia (m/s). Domyślna wartość: Eksplorator -> Player.", ""},
    {"Player", "jumpSpeed", K::Field, "number", "", "player.jumpSpeed: number", "Prędkość wybicia przy skoku (m/s).", ""},
    {"Player", "owns", K::Method, "", "boolean", "player:owns(obj: Object?) -> boolean",
     "Czy obiekt jest częścią postaci gracza - typowo w zdarzeniu touch.",
     "self:on(\"touch\", function(other)\n    if player and player:owns(other) then self:destroy() end\nend)"},
    {"Player", "teleport", K::Method, "", "", "player:teleport(position: vec3)", "Przenosi postać i zeruje jej prędkość.", ""},
    {"Player", "on", K::Method, "", "Connection", "player:on(event: \"touch\"|\"touchEnd\", fn) -> Connection",
     "Kontakty postaci gracza.", ""},
    {"Player", "touch", K::Event, "", "", "\"touch\" -> fn(other: Object?, contact: Contact)", "Postać dotknęła obiektu lub terenu.", ""},
    {"Player", "touchEnd", K::Event, "", "", "\"touchEnd\" -> fn(other: Object?)", "Koniec kontaktu postaci.", ""},

    // ---------------------------------------------------------------- input
    {"input", "down", K::Function, "", "boolean", "input.down(key: string) -> boolean", "Czy klawisz jest teraz wciśnięty.",
     "Klawisze: \"a\"-\"z\", \"0\"-\"9\", \"space\", \"shift\", \"ctrl\", \"alt\", \"enter\", \"escape\", \"tab\", "
     "\"backspace\", \"up\", \"down\", \"left\", \"right\", \"f1\"-\"f12\", \"mouse1\"-\"mouse3\".\n\n"
     "if input.down(\"e\") then self:applyImpulse(vec3.up * 10) end"},
    {"input", "pressed", K::Function, "", "boolean", "input.pressed(key: string) -> boolean", "Czy klawisz został wciśnięty w tej klatce.", ""},
    {"input", "released", K::Function, "", "boolean", "input.released(key: string) -> boolean", "Czy klawisz został puszczony w tej klatce.", ""},
    {"input", "axis", K::Function, "", "number", "input.axis(negative: string, positive: string) -> number",
     "-1, 0 albo 1 zależnie od wciśniętych klawiszy.", "local x = input.axis(\"a\", \"d\")"},

    // ---------------------------------------------------------------- time
    {"time", "now", K::Field, "number", "", "time.now: number", "Sekundy od startu gry.", ""},
    {"time", "delta", K::Field, "number", "", "time.delta: number", "Czas ostatniej klatki w sekundach.", ""},
    {"time", "frame", K::Field, "number", "", "time.frame: integer", "Numer klatki od startu gry.", ""},

    // ---------------------------------------------------------------- log
    {"log", "info", K::Function, "", "", "log.info(...)", "Komunikat w Konsoli.", ""},
    {"log", "warn", K::Function, "", "", "log.warn(...)", "Ostrzeżenie (żółte) w Konsoli.", ""},
    {"log", "error", K::Function, "", "", "log.error(...)", "Błąd (czerwony) w Konsoli - nie przerywa skryptu.", ""},

    // ---------------------------------------------------------------- vec3
    {"vec3lib", "zero", K::Constant, "vec3", "", "vec3.zero", "(0, 0, 0)", ""},
    {"vec3lib", "one", K::Constant, "vec3", "", "vec3.one", "(1, 1, 1)", ""},
    {"vec3lib", "up", K::Constant, "vec3", "", "vec3.up", "(0, 1, 0) - w górę.", ""},
    {"vec3lib", "down", K::Constant, "vec3", "", "vec3.down", "(0, -1, 0)", ""},
    {"vec3lib", "right", K::Constant, "vec3", "", "vec3.right", "(1, 0, 0)", ""},
    {"vec3lib", "left", K::Constant, "vec3", "", "vec3.left", "(-1, 0, 0)", ""},
    {"vec3lib", "forward", K::Constant, "vec3", "", "vec3.forward", "(0, 0, -1) - przód obiektów i kamery.", ""},
    {"vec3lib", "back", K::Constant, "vec3", "", "vec3.back", "(0, 0, 1)", ""},
    {"vec3", "x", K::Field, "number", "", "v.x: number", "Składowa X.", ""},
    {"vec3", "y", K::Field, "number", "", "v.y: number", "Składowa Y (wysokość).", ""},
    {"vec3", "z", K::Field, "number", "", "v.z: number", "Składowa Z.", ""},
    {"vec3", "length", K::Field, "number", "", "v.length: number", "Długość wektora.", ""},
    {"vec3", "lengthSquared", K::Field, "number", "", "v.lengthSquared: number", "Kwadrat długości (szybszy do porównań).", ""},
    {"vec3", "normalized", K::Field, "vec3", "", "v.normalized: vec3", "Wektor o długości 1 w tym samym kierunku.", ""},
    {"vec3", "dot", K::Method, "", "number", "v:dot(b: vec3) -> number", "Iloczyn skalarny.", ""},
    {"vec3", "cross", K::Method, "", "vec3", "v:cross(b: vec3) -> vec3", "Iloczyn wektorowy.", ""},
    {"vec3", "lerp", K::Method, "", "vec3", "v:lerp(b: vec3, t: number) -> vec3", "Interpolacja liniowa (t = 0..1).", ""},
    {"vec3", "distance", K::Method, "", "number", "v:distance(b: vec3) -> number", "Odległość między punktami.", ""},
    {"vec3", "angle", K::Method, "", "number", "v:angle(b: vec3) -> number", "Kąt między wektorami w stopniach.", ""},
    {"vec3", "with", K::Method, "", "vec3", "v:with{x?, y?, z?} -> vec3",
     "Kopia z podmienionymi składowymi (wektory są niezmienne).", "local naZiemi = self.position:with{y = 0}"},

    // ---------------------------------------------------------------- quat
    {"quatlib", "identity", K::Constant, "quat", "", "quat.identity", "Brak obrotu.", ""},
    {"quatlib", "euler", K::Function, "", "quat", "quat.euler(x: number, y: number, z: number) -> quat",
     "Obrót z kątów w stopniach.", ""},
    {"quatlib", "axis", K::Function, "", "quat", "quat.axis(axis: vec3, degrees: number) -> quat", "Obrót wokół osi.", ""},
    {"quatlib", "lookAt", K::Function, "", "quat", "quat.lookAt(direction: vec3, up: vec3?) -> quat",
     "Obrót, w którym przód (-Z) patrzy w podanym kierunku.", ""},
    {"quat", "euler", K::Field, "vec3", "", "q.euler: vec3", "Kąty Eulera w stopniach.", ""},
    {"quat", "forward", K::Field, "vec3", "", "q.forward: vec3", "Kierunek przodu (-Z) po obrocie.", ""},
    {"quat", "up", K::Field, "vec3", "", "q.up: vec3", "Kierunek góry po obrocie.", ""},
    {"quat", "right", K::Field, "vec3", "", "q.right: vec3", "Kierunek prawej strony po obrocie.", ""},
    {"quat", "inverse", K::Method, "", "quat", "q:inverse() -> quat", "Obrót odwrotny.", ""},
    {"quat", "slerp", K::Method, "", "quat", "q:slerp(b: quat, t: number) -> quat", "Płynna interpolacja obrotów (t = 0..1).", ""},

    // ---------------------------------------------------------------- color
    {"colorlib", "rgb", K::Function, "", "color", "color.rgb(r: number, g: number, b: number) -> color", "Kolor ze składowych 0-255.", ""},
    {"colorlib", "hex", K::Function, "", "color", "color.hex(hex: string) -> color", "Kolor z zapisu \"#rrggbb\".", ""},
    {"colorlib", "hsv", K::Function, "", "color", "color.hsv(h: number, s: number?, v: number?) -> color",
     "Kolor z odcienia (0-360°), nasycenia i jasności (0-1).", "self.color = color.hsv(time.now * 60 % 360, 0.8, 1)"},
    {"colorlib", "white", K::Constant, "color", "", "color.white", "Biały.", ""},
    {"colorlib", "black", K::Constant, "color", "", "color.black", "Czarny.", ""},
    {"colorlib", "gray", K::Constant, "color", "", "color.gray", "Szary.", ""},
    {"colorlib", "red", K::Constant, "color", "", "color.red", "Czerwony.", ""},
    {"colorlib", "green", K::Constant, "color", "", "color.green", "Zielony.", ""},
    {"colorlib", "blue", K::Constant, "color", "", "color.blue", "Niebieski.", ""},
    {"colorlib", "yellow", K::Constant, "color", "", "color.yellow", "Żółty.", ""},
    {"colorlib", "orange", K::Constant, "color", "", "color.orange", "Pomarańczowy.", ""},
    {"colorlib", "purple", K::Constant, "color", "", "color.purple", "Fioletowy.", ""},
    {"color", "r", K::Field, "number", "", "c.r: number", "Składowa czerwona (0-1).", ""},
    {"color", "g", K::Field, "number", "", "c.g: number", "Składowa zielona (0-1).", ""},
    {"color", "b", K::Field, "number", "", "c.b: number", "Składowa niebieska (0-1).", ""},
    {"color", "hex", K::Field, "string", "", "c.hex: string", "Zapis \"#rrggbb\".", ""},
    {"color", "lerp", K::Method, "", "color", "c:lerp(b: color, t: number) -> color", "Płynne przejście między kolorami.", ""},

    // ---------------------------------------------------------------- Connection, Contact, RayHit
    {"Connection", "off", K::Method, "", "", "conn:off()", "Odłącza zdarzenie / zatrzymuje timer.", ""},
    {"Connection", "active", K::Field, "boolean", "", "conn.active: boolean", "Czy połączenie nadal działa.", ""},
    {"Contact", "position", K::Field, "vec3", "", "contact.position: vec3", "Punkt styku w świecie.", ""},
    {"Contact", "normal", K::Field, "vec3", "", "contact.normal: vec3", "Normalna styku - od obiektu w stronę drugiego.", ""},
    {"Contact", "speed", K::Field, "number", "", "contact.speed: number", "Prędkość uderzenia (m/s).", ""},
    {"Contact", "terrain", K::Field, "boolean", "", "contact.terrain: boolean", "Czy dotknięto terenu.", ""},
    {"RayHit", "object", K::Field, "Object", "", "hit.object: Object?", "Trafiony obiekt (nil = teren).", ""},
    {"RayHit", "terrain", K::Field, "boolean", "", "hit.terrain: boolean", "Czy trafiono teren.", ""},
    {"RayHit", "position", K::Field, "vec3", "", "hit.position: vec3", "Punkt trafienia.", ""},
    {"RayHit", "normal", K::Field, "vec3", "", "hit.normal: vec3", "Normalna powierzchni w punkcie trafienia.", ""},
    {"RayHit", "distance", K::Field, "number", "", "hit.distance: number", "Odległość od początku promienia.", ""},

    // ---------------------------------------------------------------- Lua: math, string, table
    {"math", "pi", K::Constant, "number", "", "math.pi", "Liczba pi.", ""},
    {"math", "huge", K::Constant, "number", "", "math.huge", "Nieskończoność.", ""},
    {"math", "random", K::Function, "", "number", "math.random(m?, n?) -> number",
     "Losowa liczba: bez argumentów 0..1, z (m, n) - całkowita z przedziału.", ""},
    {"math", "floor", K::Function, "", "number", "math.floor(x) -> integer", "Zaokrąglenie w dół.", ""},
    {"math", "ceil", K::Function, "", "number", "math.ceil(x) -> integer", "Zaokrąglenie w górę.", ""},
    {"math", "abs", K::Function, "", "number", "math.abs(x) -> number", "Wartość bezwzględna.", ""},
    {"math", "min", K::Function, "", "number", "math.min(x, ...) -> number", "Najmniejsza z wartości.", ""},
    {"math", "max", K::Function, "", "number", "math.max(x, ...) -> number", "Największa z wartości.", ""},
    {"math", "sqrt", K::Function, "", "number", "math.sqrt(x) -> number", "Pierwiastek kwadratowy.", ""},
    {"math", "sin", K::Function, "", "number", "math.sin(x) -> number", "Sinus (radiany).", ""},
    {"math", "cos", K::Function, "", "number", "math.cos(x) -> number", "Cosinus (radiany).", ""},
    {"math", "tan", K::Function, "", "number", "math.tan(x) -> number", "Tangens (radiany).", ""},
    {"math", "atan", K::Function, "", "number", "math.atan(y, x?) -> number", "Arcus tangens (z dwoma argumentami jak atan2).", ""},
    {"math", "rad", K::Function, "", "number", "math.rad(degrees) -> number", "Stopnie na radiany.", ""},
    {"math", "deg", K::Function, "", "number", "math.deg(radians) -> number", "Radiany na stopnie.", ""},
    {"math", "fmod", K::Function, "", "number", "math.fmod(x, y) -> number", "Reszta z dzielenia.", ""},
    {"string", "format", K::Function, "", "string", "string.format(fmt, ...) -> string",
     "Formatowanie tekstu: %d, %.2f, %s.", "log.info(string.format(\"%.1f m/s\", contact.speed))"},
    {"string", "sub", K::Function, "", "string", "string.sub(s, i, j?) -> string", "Fragment tekstu.", ""},
    {"string", "len", K::Function, "", "number", "string.len(s) -> integer", "Długość w bajtach (utf8.len - w znakach).", ""},
    {"string", "upper", K::Function, "", "string", "string.upper(s) -> string", "Wielkie litery.", ""},
    {"string", "lower", K::Function, "", "string", "string.lower(s) -> string", "Małe litery.", ""},
    {"string", "rep", K::Function, "", "string", "string.rep(s, n, sep?) -> string", "Powtórzenie tekstu.", ""},
    {"string", "find", K::Function, "", "number", "string.find(s, pattern, init?, plain?) -> start, end", "Szukanie wzorca.", ""},
    {"string", "match", K::Function, "", "string", "string.match(s, pattern) -> string?", "Dopasowanie wzorca.", ""},
    {"string", "gmatch", K::Function, "", "", "string.gmatch(s, pattern)", "Iterator po dopasowaniach.", ""},
    {"string", "gsub", K::Function, "", "string", "string.gsub(s, pattern, repl) -> string, count", "Zamiana wzorca.", ""},
    {"table", "insert", K::Function, "", "", "table.insert(t, [pos,] value)", "Dodaje element (domyślnie na końcu).", ""},
    {"table", "remove", K::Function, "", "", "table.remove(t, pos?) -> value", "Usuwa element (domyślnie ostatni).", ""},
    {"table", "sort", K::Function, "", "", "table.sort(t, comp?)", "Sortuje tablicę w miejscu.", ""},
    {"table", "concat", K::Function, "", "string", "table.concat(t, sep?) -> string", "Łączy elementy w tekst.", ""},
    {"table", "unpack", K::Function, "", "", "table.unpack(t) -> ...", "Elementy tablicy jako osobne wartości.", ""},
};

const ApiType kTypes[] = {
    {"", "Globalne", "Zmienne i funkcje dostępne w każdym skrypcie."},
    {"scene", "scene", "Scena: wyszukiwanie, tworzenie obiektów, raycast, zdarzenie update, grawitacja."},
    {"Object", "Obiekt (Part, Folder, Script, Material, Light)",
     "Uchwyt do obiektu sceny. Po :destroy() pola alive i id dalej działają, pozostałe zgłaszają błąd."},
    {"Player", "player", "Postać gracza (tylko tryb Graj). Domyślne ustawienia: Eksplorator -> Player."},
    {"input", "input", "Klawiatura i mysz. Gdy kursor jest w polu tekstowym, gra nie dostaje klawiszy."},
    {"time", "time", "Czas gry, aktualizowany co klatkę."},
    {"log", "log", "Komunikaty w Konsoli."},
    {"vec3lib", "vec3 (tworzenie i stałe)", "vec3(x, y, z) oraz stałe kierunków. Oś Y w górę, przód to -Z."},
    {"vec3", "vec3 (wartość)", "Wektor 3D. Niezmienny: zamiast v.x = 1 użyj v = v:with{x = 1}. Operatory + - * / i ==."},
    {"quatlib", "quat (tworzenie)", "Obroty: z kątów, z osi albo z kierunku patrzenia."},
    {"quat", "quat (wartość)", "Obrót. q1 * q2 składa obroty, q * v obraca wektor."},
    {"colorlib", "color (tworzenie i stałe)", "color(r, g, b) ze składowych 0-1 oraz gotowe kolory."},
    {"color", "color (wartość)", "Kolor RGB 0-1."},
    {"Connection", "Connection", "Wynik :on, scene.on, delay i every."},
    {"Contact", "Contact", "Drugi argument zdarzenia touch."},
    {"RayHit", "RayHit", "Wynik scene.raycast."},
    {"math", "math (Lua)", "Matematyka standardowej biblioteki Lua."},
    {"string", "string (Lua)", "Tekst - standardowa biblioteka Lua."},
    {"table", "table (Lua)", "Tablice - standardowa biblioteka Lua."},
};
// clang-format on

// Nazwy wlascicieli w identyfikatorach i sygnaturach ("vec3lib" -> "vec3").
std::string_view ownerPrefix(std::string_view owner) {
    if (owner == "vec3lib") return "vec3";
    if (owner == "quatlib") return "quat";
    if (owner == "colorlib") return "color";
    // wartosci (v.x, q.euler, c.hex) - inne niz modul o tej samej nazwie (quat.euler, color.hex)
    if (owner == "vec3") return "v";
    if (owner == "quat") return "q";
    if (owner == "color") return "c";
    return owner;
}

constexpr std::array<std::string_view, 50> kKeyNames = {
    "a",     "b",     "c",     "d",     "e",      "f",         "g",     "h",    "i",     "j",
    "k",     "l",     "m",     "n",     "o",      "p",         "q",     "r",    "s",     "t",
    "u",     "v",     "w",     "x",     "y",      "z",         "space", "shift", "ctrl", "alt",
    "enter", "escape", "tab",  "backspace", "up", "down",      "left",  "right", "f1",   "f2",
    "f3",    "f4",    "f5",    "f6",    "0",      "1",         "2",     "mouse1", "mouse2", "mouse3"};

// ---- pomocnicze: przeszukiwanie tekstu ----

std::size_t lineStart(std::string_view text, std::size_t pos) {
    while (pos > 0 && text[pos - 1] != '\n') --pos;
    return pos;
}

bool isMemberSep(std::string_view text, std::size_t i) {
    // text[i] to '.' lub ':' bedacy separatorem czlonka (nie '..' i nie '::').
    if (i >= text.size()) return false;
    const char c = text[i];
    if (c == '.') {
        if (i > 0 && text[i - 1] == '.') return false;
        if (i + 1 < text.size() && text[i + 1] == '.') return false;
        return true;
    }
    if (c == ':') {
        if (i > 0 && text[i - 1] == ':') return false;
        if (i + 1 < text.size() && text[i + 1] == ':') return false;
        return true;
    }
    return false;
}

// Poczatek lancucha "a.b(...):c" konczacego sie na pozycji end (wylacznie).
std::size_t chainStart(std::string_view text, std::size_t end) {
    std::size_t i = end;
    for (int guard = 0; guard < 64 && i > 0; ++guard) {
        const char c = text[i - 1];
        if (c == ')' || c == ']' || c == '}') {
            const char open = c == ')' ? '(' : (c == ']' ? '[' : '{');
            int depth = 0;
            std::size_t j = i;
            bool found = false;
            while (j > 0) {
                --j;
                if (text[j] == c) ++depth;
                else if (text[j] == open && --depth == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) return i;
            if (c == ']') return i; // indeksowanie t[...] - nie sledzimy typu
            i = j;
            continue;
        }
        if (c == '"' || c == '\'') {
            std::size_t j = i - 1;
            while (j > 0 && text[j - 1] != c && text[j - 1] != '\n') --j;
            if (j == 0 || text[j - 1] != c) return i;
            i = j - 1;
            continue;
        }
        if (isIdentChar(c)) {
            while (i > 0 && isIdentChar(text[i - 1])) --i;
            if (i > 0 && isMemberSep(text, i - 1)) {
                --i;
                continue;
            }
            return i;
        }
        return i;
    }
    return i;
}

std::string_view identAt(std::string_view s, std::size_t& pos) {
    const std::size_t start = pos;
    if (pos < s.size() && isIdentStart(s[pos])) {
        while (pos < s.size() && isIdentChar(s[pos])) ++pos;
    }
    return s.substr(start, pos - start);
}

void skipSpaces(std::string_view s, std::size_t& pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) ++pos;
}

// Przeskakuje zbalansowany nawias zaczynajacy sie na pos.
bool skipBalanced(std::string_view s, std::size_t& pos) {
    const char open = s[pos];
    const char close = open == '(' ? ')' : (open == '{' ? '}' : ']');
    int depth = 0;
    for (; pos < s.size(); ++pos) {
        const char c = s[pos];
        if (c == '"' || c == '\'') {
            ++pos;
            while (pos < s.size() && s[pos] != c) {
                if (s[pos] == '\\') ++pos;
                ++pos;
            }
            continue;
        }
        if (c == open) ++depth;
        else if (c == close && --depth == 0) {
            ++pos;
            return true;
        }
    }
    return false;
}

using Locals = std::unordered_map<std::string, std::string>;

std::string typeOfExpr(std::string_view expr, const Locals& locals) {
    std::size_t pos = 0;
    skipSpaces(expr, pos);
    if (pos >= expr.size()) return {};
    const char first = expr[pos];
    if (first == '"' || first == '\'') return "string";
    if (std::isdigit(static_cast<unsigned char>(first))) return "number";
    if (first == '{') return "table";
    const std::string_view name = identAt(expr, pos);
    if (name.empty() || isLuaKeyword(name)) return {};

    std::string type;
    const ApiEntry* pending = nullptr;
    if (auto it = locals.find(std::string(name)); it != locals.end()) {
        type = it->second;
    } else if (const ApiEntry* e = findApiMember("", name)) {
        type = std::string(e->type);
        pending = e;
    } else {
        return {};
    }

    while (pos < expr.size()) {
        const char c = expr[pos];
        if (c == '(' || c == '{') {
            if (!skipBalanced(expr, pos)) return {};
            type = pending ? std::string(pending->returns) : std::string();
            pending = nullptr;
        } else if (c == '"' || c == '\'') { // wywolanie z literalem: obj:find"a"
            ++pos;
            while (pos < expr.size() && expr[pos] != c) ++pos;
            ++pos;
            type = pending ? std::string(pending->returns) : std::string();
            pending = nullptr;
        } else if (isMemberSep(expr, pos)) {
            ++pos;
            const std::string_view member = identAt(expr, pos);
            const ApiEntry* e = member.empty() ? nullptr : findApiMember(type, member, c);
            if (!e) return {};
            type = std::string(e->type);
            pending = e;
        } else {
            break;
        }
    }
    return type;
}

// Typ parametru funkcji po nazwie (np. other -> Object, contact -> Contact).
std::string_view typeFromName(std::string_view name) {
    static const std::unordered_map<std::string_view, std::string_view> hints = {
        {"other", "Object"},    {"obj", "Object"},         {"object", "Object"},     {"part", "Object"},
        {"child", "Object"},    {"target", "Object"},      {"descendant", "Object"}, {"inst", "Object"},
        {"contact", "Contact"}, {"hit", "RayHit"},         {"conn", "Connection"},   {"connection", "Connection"},
        {"timer", "Connection"}, {"dt", "number"},         {"pos", "vec3"},          {"dir", "vec3"},
        {"direction", "vec3"},  {"offset", "vec3"},        {"rot", "quat"},
    };
    if (auto it = hints.find(name); it != hints.end()) return it->second;
    return {};
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// Zmienne lokalne (i parametry funkcji) z typami - z linii zaczynajacych sie przed `at`.
Locals collectLocals(std::string_view text, std::size_t at) {
    Locals locals;
    std::size_t pos = 0;
    while (pos < text.size() && pos <= at) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        if (const std::size_t comment = line.find("--"); comment != std::string_view::npos) line = line.substr(0, comment);
        pos = end + 1;

        // Parametry funkcji: function(a, b) / function nazwa(a, b)
        for (std::size_t f = line.find("function"); f != std::string_view::npos; f = line.find("function", f + 8)) {
            const std::size_t open = line.find('(', f);
            const std::size_t close = open == std::string_view::npos ? open : line.find(')', open);
            if (close == std::string_view::npos) break;
            const std::string_view before = line.substr(0, f);
            const bool touch = before.find("\"touch\"") != std::string_view::npos;
            const bool update = before.find("\"update\"") != std::string_view::npos;
            std::string_view params = line.substr(open + 1, close - open - 1);
            int index = 0;
            while (!params.empty()) {
                const std::size_t comma = params.find(',');
                const std::string_view p = trim(params.substr(0, comma));
                std::string_view type = typeFromName(p);
                if (touch) type = index == 0 ? "Object" : "Contact";
                if (update && index == 0) type = "number";
                if (!p.empty() && !type.empty()) locals[std::string(p)] = std::string(type);
                else if (!p.empty()) locals.erase(std::string(p));
                ++index;
                if (comma == std::string_view::npos) break;
                params.remove_prefix(comma + 1);
            }
        }

        std::string_view s = trim(line);
        // for _, v in ipairs(EXPR) do
        if (s.rfind("for ", 0) == 0) {
            const std::size_t in = s.find(" in ");
            if (in != std::string_view::npos) {
                std::string_view vars = s.substr(4, in - 4);
                const std::size_t comma = vars.rfind(',');
                const std::string_view var = trim(comma == std::string_view::npos ? vars : vars.substr(comma + 1));
                std::string_view rest = trim(s.substr(in + 4));
                for (std::string_view iter : {"ipairs(", "pairs("}) {
                    if (rest.rfind(iter, 0) == 0) {
                        std::size_t p = iter.size() - 1;
                        const std::size_t argStart = p + 1;
                        if (skipBalanced(rest, p)) {
                            const std::string type = typeOfExpr(rest.substr(argStart, p - 1 - argStart), locals);
                            if (type.size() > 2 && type.ends_with("[]"))
                                locals[std::string(var)] = type.substr(0, type.size() - 2);
                        }
                        break;
                    }
                }
            }
            continue;
        }
        // local NAME = EXPR  /  NAME = EXPR
        if (s.rfind("local ", 0) == 0) s = trim(s.substr(6));
        if (s.rfind("function", 0) == 0) continue;
        std::size_t p = 0;
        const std::string_view name = identAt(s, p);
        if (name.empty() || isLuaKeyword(name)) continue;
        skipSpaces(s, p);
        if (p < s.size() && s[p] == '=' && !(p + 1 < s.size() && s[p + 1] == '=')) {
            const std::string type = typeOfExpr(s.substr(p + 1), locals);
            if (!type.empty()) locals[std::string(name)] = type;
            else locals.erase(std::string(name));
        }
    }
    return locals;
}

// Wpis API dla identyfikatora [begin, end) z uwzglednieniem lancucha przed nim.
const ApiEntry* resolveIdent(std::string_view text, std::size_t begin, std::size_t end, const Locals& locals) {
    const std::string_view word = text.substr(begin, end - begin);
    if (begin > 0 && isMemberSep(text, begin - 1)) {
        const char sep = text[begin - 1];
        const std::size_t start = chainStart(text, begin - 1);
        std::string type = typeOfExpr(text.substr(start, begin - 1 - start), locals);
        if (type.empty()) type = "Object";
        if (type == "string" && sep == ':') return findApiMember("string", word);
        return findApiMember(type, word, sep);
    }
    if (locals.contains(std::string(word))) return nullptr;
    const ApiEntry* e = findApiMember("", word);
    return (e && e->kind != ApiKind::Event) ? e : nullptr;
}

// Pozycja otwierajacego '(' wywolania obejmujacego kursor i numer argumentu.
std::optional<std::pair<std::size_t, int>> enclosingCall(std::string_view text, std::size_t cursor) {
    int depth = 0;
    int argument = 0;
    std::size_t i = cursor;
    const std::size_t limit = cursor > 2000 ? cursor - 2000 : 0;
    while (i > limit) {
        --i;
        const char c = text[i];
        if (c == '"' || c == '\'') {
            // przeskok literalu (w obrebie linii)
            std::size_t j = i;
            while (j > 0 && text[j - 1] != c && text[j - 1] != '\n') --j;
            if (j > 0 && text[j - 1] == c) i = j - 1;
            continue;
        }
        if (c == ')' || c == '}' || c == ']') {
            ++depth;
        } else if (c == '(' || c == '{' || c == '[') {
            if (depth > 0) {
                --depth;
            } else if (c == '(') {
                return std::make_pair(i, argument);
            } else {
                argument = 0; // kursor w tabeli - liczymy argumenty wywolania od niej
            }
        } else if (c == ',' && depth == 0) {
            ++argument;
        } else if (depth == 0 && i + 3 <= text.size() && text.substr(i, 3) == "end" &&
                   (i == 0 || !isIdentChar(text[i - 1])) && (i + 3 == text.size() || !isIdentChar(text[i + 3]))) {
            // "end" na zewnatrz nawiasow - kursor nie jest juz w wywolaniu z poprzednich linii
            return std::nullopt;
        }
    }
    return std::nullopt;
}

} // namespace

// Lua + shadery (panel dokumentacji). Podpowiedzi Lua korzystaja tylko z kEntries.
std::span<const ApiEntry> apiEntries() {
    static const std::vector<ApiEntry> all = [] {
        std::vector<ApiEntry> v(std::begin(kEntries), std::end(kEntries));
        v.insert(v.end(), shaderApiEntries().begin(), shaderApiEntries().end());
        return v;
    }();
    return all;
}
std::span<const ApiType> apiTypes() {
    static const std::vector<ApiType> all = [] {
        std::vector<ApiType> v(std::begin(kTypes), std::end(kTypes));
        v.insert(v.end(), shaderApiTypes().begin(), shaderApiTypes().end());
        return v;
    }();
    return all;
}

const ApiType* findApiType(std::string_view id) {
    for (const ApiType& t : apiTypes())
        if (t.id == id) return &t;
    return nullptr;
}

const ApiEntry* findApiMember(std::string_view owner, std::string_view name, char sep) {
    const ApiEntry* fallback = nullptr;
    for (const ApiEntry& e : kEntries) {
        if (e.owner != owner || e.name != name) continue;
        if (sep == ':' && e.kind != ApiKind::Method) continue;
        if (sep == '.' && e.kind == ApiKind::Method) continue;
        if (e.kind == ApiKind::Event) {
            if (!fallback) fallback = &e;
            continue;
        }
        return &e;
    }
    return sep == 0 ? fallback : nullptr;
}

std::string apiId(const ApiEntry& entry) {
    if (entry.owner.empty()) return std::string(entry.name);
    std::string id(ownerPrefix(entry.owner));
    if (entry.kind == ApiKind::Event) id += "@";
    else id += entry.kind == ApiKind::Method ? ":" : ".";
    id += entry.name;
    return id;
}

const ApiEntry* findApi(std::string_view id) {
    for (const ApiEntry& e : apiEntries())
        if (apiId(e) == id) return &e;
    return nullptr;
}

bool apiHasParams(const ApiEntry& entry) {
    const std::size_t open = entry.signature.find('(');
    if (open == std::string_view::npos) return entry.signature.find('{') != std::string_view::npos;
    return open + 1 < entry.signature.size() && entry.signature[open + 1] != ')';
}

Completion completeAt(std::string_view text, std::size_t cursor, bool explicitRequest) {
    Completion result;
    cursor = std::min(cursor, text.size());
    const std::size_t ls = lineStart(text, cursor);
    std::size_t j = cursor;
    while (j > ls && isIdentChar(text[j - 1])) --j;
    const std::string_view prefix = text.substr(j, cursor - j);
    result.replaceFrom = j;
    if (!prefix.empty() && std::isdigit(static_cast<unsigned char>(prefix.front()))) return result;

    // Kursor w komentarzu lub w stringu?
    LexState lex;
    std::vector<Token> tokens;
    tokenizeLine(text.substr(ls, cursor - ls), lex, tokens);
    if (!tokens.empty()) {
        const Token& last = tokens.back();
        const std::size_t lastEnd = last.begin + last.length;
        if (lastEnd == cursor - ls && last.kind == TokenKind::Comment) return result;
        if (lastEnd == cursor - ls && last.kind == TokenKind::String) {
            const std::string_view tok = text.substr(ls + last.begin, last.length);
            const bool closed = tok.size() >= 2 && (tok.front() == '"' || tok.front() == '\'') && tok.back() == tok.front() &&
                                tok[tok.size() - 2] != '\\';
            if (closed || (tok.front() != '"' && tok.front() != '\'')) return result;
            // wewnatrz "...": nazwy zdarzen, klawiszy, klas
            result.inString = true;
            const std::size_t contentStart = ls + last.begin + 1;
            result.replaceFrom = contentStart;
            const std::string_view typed = text.substr(contentStart, cursor - contentStart);
            const auto call = callAt(text, cursor);
            if (!call || !call->entry) return result;
            const ApiEntry& fn = *call->entry;
            auto add = [&](std::string_view label, const ApiEntry* entry) {
                result.items.push_back({std::string(label), entry ? entry->kind : ApiKind::Constant, entry});
            };
            if (fn.name == "on" && call->argument == 0) {
                for (const ApiEntry& e : kEntries)
                    if (e.owner == fn.owner && e.kind == ApiKind::Event) add(e.name, &e);
            } else if (fn.owner == "input") {
                for (std::string_view k : kKeyNames) add(k, nullptr);
            } else if (apiId(fn) == "scene.create" && call->argument == 0) {
                add("Part", nullptr);
                add("Folder", nullptr);
                add("Material", nullptr);
                add("Light", nullptr);
            } else if (apiId(fn) == "Object:isA" && call->argument == 0) {
                for (std::string_view k : {"Part", "Folder", "Script", "Material", "Light", "Object"}) add(k, nullptr);
            } else if (apiId(fn) == "color.hex" && typed.empty()) {
                add("#", nullptr);
            }
            sortAndTrim(result.items, typed);
            return result;
        }
    }

    const Locals locals = collectLocals(text, cursor);

    // Czlonek: "obiekt." / "obiekt:"
    if (j > ls && isMemberSep(text, j - 1)) {
        const char sep = text[j - 1];
        const std::size_t start = chainStart(text, j - 1);
        const std::string_view receiver = text.substr(start, j - 1 - start);
        if (receiver.empty()) return result;
        std::string type = typeOfExpr(receiver, locals);
        if (type.empty()) {
            const char first = receiver.front();
            if (!isIdentStart(first)) return result;
            type = "Object"; // nieznany receptor - najczesciej obiekt sceny
        }
        for (const ApiEntry& e : kEntries) {
            const bool sameOwner = e.owner == type || (type == "string" && sep == ':' && e.owner == "string");
            if (!sameOwner || e.kind == ApiKind::Event) continue;
            const bool method = e.kind == ApiKind::Method;
            if (type == "string" && sep == ':') {
                if (e.kind != ApiKind::Function) continue;
            } else if ((sep == ':') != method) {
                continue;
            }
            result.items.push_back({std::string(e.name), e.kind, &e});
        }
        sortAndTrim(result.items, prefix);
        return result;
    }

    if (prefix.empty() && !explicitRequest) return result;

    // Identyfikator: globalne API, slowa kluczowe, zmienne lokalne i slowa z dokumentu.
    std::unordered_set<std::string> seen;
    for (const ApiEntry& e : kEntries) {
        if (!e.owner.empty() || e.kind == ApiKind::Event) continue;
        if (seen.insert(std::string(e.name)).second) result.items.push_back({std::string(e.name), e.kind, &e});
    }
    for (std::string_view kw : {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "if", "in",
                                "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"}) {
        if (seen.insert(std::string(kw)).second) result.items.push_back({std::string(kw), ApiKind::Keyword, nullptr});
    }
    for (const auto& [name, type] : locals) {
        if (seen.insert(name).second) result.items.push_back({name, ApiKind::Field, nullptr});
    }
    // slowa z dokumentu (np. nazwy funkcji i zmiennych bez typu)
    for (std::size_t i = 0; i < text.size();) {
        if (isIdentStart(text[i]) && (i == 0 || !isIdentChar(text[i - 1]))) {
            std::size_t e = i;
            while (e < text.size() && isIdentChar(text[e])) ++e;
            if (e - i >= 3 && i != j) {
                std::string word(text.substr(i, e - i));
                if (seen.insert(word).second) result.items.push_back({std::move(word), ApiKind::Field, nullptr});
            }
            i = e;
        } else {
            ++i;
        }
    }
    sortAndTrim(result.items, prefix);
    return result;
}

std::optional<ApiSpan> resolveAt(std::string_view text, std::size_t offset) {
    if (offset > text.size()) return std::nullopt;
    std::size_t begin = offset;
    std::size_t end = offset;
    while (begin > 0 && isIdentChar(text[begin - 1])) --begin;
    while (end < text.size() && isIdentChar(text[end])) ++end;
    if (begin == end || !isIdentStart(text[begin])) return std::nullopt;

    // Nazwa zdarzenia w :on("touch")
    if (begin > 0 && (text[begin - 1] == '"' || text[begin - 1] == '\'') && end < text.size() &&
        text[end] == text[begin - 1]) {
        const auto call = callAt(text, begin);
        if (call && call->entry && call->entry->name == "on") {
            if (const ApiEntry* e = findApiMember(call->entry->owner, text.substr(begin, end - begin));
                e && e->kind == ApiKind::Event)
                return ApiSpan{e, begin, end};
        }
        return std::nullopt;
    }

    // Komentarze i stringi pomijamy.
    const std::size_t ls = lineStart(text, begin);
    LexState lex;
    std::vector<Token> tokens;
    std::size_t le = text.find('\n', begin);
    if (le == std::string_view::npos) le = text.size();
    tokenizeLine(text.substr(ls, le - ls), lex, tokens);
    for (const Token& t : tokens) {
        if (ls + t.begin <= begin && begin < ls + t.begin + t.length && t.kind != TokenKind::Identifier)
            return std::nullopt;
    }

    const Locals locals = collectLocals(text, begin);
    if (const ApiEntry* e = resolveIdent(text, begin, end, locals)) return ApiSpan{e, begin, end};
    return std::nullopt;
}

std::optional<CallInfo> callAt(std::string_view text, std::size_t cursor) {
    cursor = std::min(cursor, text.size());
    const auto call = enclosingCall(text, cursor);
    if (!call) return std::nullopt;
    const std::size_t open = call->first;
    std::size_t nameEnd = open;
    while (nameEnd > 0 && (text[nameEnd - 1] == ' ' || text[nameEnd - 1] == '\t')) --nameEnd;
    std::size_t nameBegin = nameEnd;
    while (nameBegin > 0 && isIdentChar(text[nameBegin - 1])) --nameBegin;
    if (nameBegin == nameEnd) return std::nullopt;
    const Locals locals = collectLocals(text, nameBegin);
    const ApiEntry* e = resolveIdent(text, nameBegin, nameEnd, locals);
    if (!e || (e->kind != ApiKind::Function && e->kind != ApiKind::Method)) return std::nullopt;
    return CallInfo{e, call->second};
}

std::string expressionType(std::string_view text, std::string_view expression, std::size_t at) {
    return typeOfExpr(expression, collectLocals(text, at));
}

} // namespace kaput::scripting
