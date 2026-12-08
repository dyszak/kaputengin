---@meta
-- Definicje typow Kaput Lua API dla Lua Language Server (rozszerzenie "Lua" w VS Code).
-- Uzycie: w ustawieniach dodaj ten katalog do "Lua.workspace.library", np. w .luarc.json:
--   { "runtime.version": "Lua 5.4", "workspace.library": ["<repo>/docs/api"] }
-- Opis: docs/SCRIPTING.md. Ten plik nie jest wykonywany przez silnik.

---@class vec3
---@field x number
---@field y number
---@field z number
---@field length number
---@field lengthSquared number
---@field normalized vec3
---@operator add(vec3): vec3
---@operator sub(vec3): vec3
---@operator mul(vec3|number): vec3
---@operator div(vec3|number): vec3
---@operator unm: vec3
local vec3_value = {}
---@param b vec3
---@return number
function vec3_value:dot(b) end
---@param b vec3
---@return vec3
function vec3_value:cross(b) end
---@param b vec3
---@param t number
---@return vec3
function vec3_value:lerp(b, t) end
---@param b vec3
---@return number
function vec3_value:distance(b) end
---Kat miedzy wektorami w stopniach.
---@param b vec3
---@return number
function vec3_value:angle(b) end
---Kopia z podmienionymi skladowymi: v:with{y = 0}
---@param parts {x?: number, y?: number, z?: number}
---@return vec3
function vec3_value:with(parts) end

---@class vec3lib
---@field zero vec3
---@field one vec3
---@field up vec3
---@field down vec3
---@field right vec3
---@field left vec3
---@field forward vec3 -Z
---@field back vec3
---@overload fun(x: number, y: number, z: number): vec3
---@overload fun(s: number): vec3
---@overload fun(): vec3
vec3 = {}

---@class quat
---@field euler vec3 katy w stopniach
---@field forward vec3
---@field up vec3
---@field right vec3
---@operator mul(quat): quat
---@operator mul(vec3): vec3
local quat_value = {}
---@return quat
function quat_value:inverse() end
---@param b quat
---@param t number
---@return quat
function quat_value:slerp(b, t) end

quat = {}
---@type quat
quat.identity = nil
---@param x number stopnie
---@param y number stopnie
---@param z number stopnie
---@return quat
function quat.euler(x, y, z) end
---@param axis vec3
---@param degrees number
---@return quat
function quat.axis(axis, degrees) end
---@param direction vec3
---@param up? vec3
---@return quat
function quat.lookAt(direction, up) end

---@class color
---@field r number
---@field g number
---@field b number
---@field hex string "#rrggbb"
local color_value = {}
---@param b color
---@param t number
---@return color
function color_value:lerp(b, t) end

---@class colorlib
---@field white color
---@field black color
---@field gray color
---@field red color
---@field green color
---@field blue color
---@field yellow color
---@field orange color
---@field purple color
---@overload fun(r: number, g: number, b: number): color
color = {}
---@param r number 0-255
---@param g number 0-255
---@param b number 0-255
---@return color
function color.rgb(r, g, b) end
---@param hex string "#rrggbb"
---@return color
function color.hex(hex) end
---@param h number stopnie 0-360
---@param s? number 0-1
---@param v? number 0-1
---@return color
function color.hsv(h, s, v) end

---@class Connection
---@field active boolean
local Connection = {}
function Connection:off() end

---@class Contact
---@field position vec3 punkt styku
---@field normal vec3 od obiektu w strone drugiego
---@field speed number predkosc uderzenia (m/s)
---@field terrain boolean

---@alias ObjectClass "Part"|"Folder"|"Script"|"Material"|"Light"
---@alias LightType "point"|"spot"
---@alias Shape "block"|"sphere"|"cylinder"|"wedge"|"plane"
---@alias AttrValue number|boolean|string|vec3|color

---@class Object
---@field name string
---@field class ObjectClass
---@field id string trwaly identyfikator (hex)
---@field alive boolean
---@field parent Object? nil = korzen sceny
---@field position vec3 w swiecie
---@field rotation quat w swiecie
---@field localPosition vec3
---@field localRotation quat
---@field size vec3
---@field attrs table<string, AttrValue> wlasne dane (zapisywane w scenie)
---@field color color Part albo Light
---@field shape Shape Part
---@field anchored boolean Part
---@field collide boolean Part
---@field drawDistance number Part, m (0 = bez limitu)
---@field velocity vec3 Part, m/s
---@field angularVelocity vec3 Part, rad/s
---@field mass number Part, kg (tylko odczyt)
---@field enabled boolean Script (uruchamiany) albo Light (swieci)
---@field brightness number Light: jasnosc (1 m od lampy: 1 = pelne slonce)
---@field range number Light: zasieg (m)
---@field angle number Light (spot): pelny kat stozka w stopniach
---@field lightType LightType Light: "point" albo "spot" (swieci wzdluz -Z obiektu)
---@field material Object? Part: material z wlasnym shaderem (nil = zwykle oswietlenie)
---@field source string Material: kod GLSL (docs/SHADERS.md)
---@field transparent boolean Material: mieszanie wg s.alpha
---@field doubleSided boolean Material: rysuj tylne sciany
local Object = {}
---@overload fun(self: Object, event: "touch", fn: fun(other: Object?, contact: Contact)): Connection
---@overload fun(self: Object, event: "touchEnd", fn: fun(other: Object?)): Connection
---@param event "destroy"
---@param fn fun()
---@return Connection
function Object:on(event, fn) end
function Object:destroy() end
---@param props? table
---@return Object
function Object:clone(props) end
---@param name string
---@return Object?
function Object:child(name) end
---@param path string "a/b/c"
---@return Object?
function Object:find(path) end
---@return Object[]
function Object:children() end
---@return Object[]
function Object:descendants() end
---@param class ObjectClass|"Object"
---@return boolean
function Object:isA(class) end
---@param ancestor Object
---@return boolean
function Object:isDescendantOf(ancestor) end
---@param offset vec3
function Object:translate(offset) end
---@param axis vec3
---@param degrees number
function Object:rotate(axis, degrees) end
---@param target vec3|Object
---@param up? vec3
function Object:lookAt(target, up) end
---@param impulse vec3
function Object:applyImpulse(impulse) end
---@param impulse vec3
function Object:applyAngularImpulse(impulse) end
--- Material albo Part z materialem: wartosc parametru `uniform` (number, boolean, color, vec3,
--- {x,y} / {x,y,z,w}, string = sciezka obrazu dla sampler2D - tylko na materiale).
--- Na Parcie: tylko dla tego Partu; nil = jak w materiale (na materiale: jak w kodzie).
---@param name string
---@param value number|boolean|color|vec3|number[]|string|nil
function Object:setParam(name, value) end
--- Material albo Part z materialem: aktualna wartosc parametru (Part > material > domyslna z kodu).
---@param name string
---@return number|boolean|color|vec3|number[]|string
function Object:param(name) end

---@class RayHit
---@field object Object? nil = teren
---@field terrain boolean
---@field position vec3
---@field normal vec3
---@field distance number

---@class scene
---@field gravity vec3
---@field name string
scene = {}
---@param path string "Domek/Sciana"
---@return Object?
function scene.find(path) end
---@param name string
---@return Object[]
function scene.findAll(name) end
---@return Object[]
function scene.children() end
---@param class "Part"|"Folder"|"Material"|"Light"
---@param props? table
---@return Object
function scene.create(class, props) end
---@param origin vec3
---@param direction vec3
---@param maxDistance? number domyslnie 1000
---@param ignore? Object|Object[]
---@return RayHit?
function scene.raycast(origin, direction, maxDistance, ignore) end
---@param event "update"
---@param fn fun(dt: number)
---@return Connection
function scene.on(event, fn) end

---@class Player
---@field object Object
---@field body Object
---@field position vec3 stopy; zapis = teleport
---@field velocity vec3
---@field grounded boolean
---@field walkSpeed number
---@field jumpSpeed number
local Player = {}
---@param obj Object
---@return boolean
function Player:owns(obj) end
---@param position vec3
function Player:teleport(position) end
---@overload fun(self: Player, event: "touchEnd", fn: fun(other: Object?)): Connection
---@param event "touch"
---@param fn fun(other: Object?, contact: Contact)
---@return Connection
function Player:on(event, fn) end

---@type Player?
player = nil

input = {}
---@param key string
---@return boolean
function input.down(key) end
---@param key string
---@return boolean
function input.pressed(key) end
---@param key string
---@return boolean
function input.released(key) end
---@param negative string
---@param positive string
---@return integer
function input.axis(negative, positive) end

---@class timeinfo
---@field now number
---@field delta number
---@field frame integer
time = {}

log = {}
function log.info(...) end
function log.warn(...) end
function log.error(...) end

---@type Object?
self = nil
---@type Object
script = nil

---@param seconds? number
---@return number
function wait(seconds) end
---@param fn function
function spawn(fn, ...) end
---@param seconds number
---@param fn fun()
---@return Connection
function delay(seconds, fn) end
---@param seconds number
---@param fn fun()
---@return Connection
function every(seconds, fn) end
