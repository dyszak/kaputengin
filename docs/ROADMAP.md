# Plan rozwoju

## Zrobione

- [x] Otwarty świat: streaming chunków w wątkach, LOD z „spódniczkami”, floating origin (double), teren proceduralny
- [x] Renderer Vulkan 1.3 (dynamic rendering, sync2, volk, VMA), reverse-Z, uniformy klatki, mgła i oświetlenie
- [x] Scena: encje EnTT, hierarchia, UUID, Party (blok, kula, walec, klin, płyta), raycast
- [x] Zapis/odczyt scen `.kscene` (JSON)
- [x] Dear ImGui (docking) na Vulkanie
- [x] Edytor Kaput Studio: Eksplorator, Właściwości, Wstaw, Konsola, gizmo, przyciąganie, cofanie/ponawianie
- [x] Skrypty Lua 5.4, tryb Graj/Stop, edytor kodu
- [x] Własne Kaput Lua API: `vec3`/`quat`/`color`, `obj:on("touch")` z punktem i siłą uderzenia, `touchEnd`,
      `destroy`, `delay`/`every` z `:off()`, `scene.find("a/b")`, `scene.raycast`, atrybuty obiektów, `player`, `input`;
      definicje typów dla VS Code (`docs/api/kaput.lua`)
- [x] Edytor kodu: zakładki Scena/skrypty/Dokumentacja, kolorowanie, podpowiedzi API, sygnatury, sprawdzanie składni,
      Ctrl+klik → dokumentacja, automatyczne `end` i wcięcia
- [x] Własne shadery i materiały: GLSL kompilowany w locie (glslang), shadery „surface” + `vertex`, parametry
      `uniform` we Właściwościach i z Lua (`mat:setParam`), hot reload, przezroczystość, edytor kodu GLSL
      z podpowiedziami i błędami w liniach (zob. SHADERS.md)
- [x] Shadery, ciąg dalszy: tekstury (`sampler2D`, hot reload obrazów) i UV prymitywów (`s.uv`, `s.tiledUv`,
      `triplanar`), pełny `fragment()`, parametry per Part (Właściwości i `part:setParam`), strażnik pętli,
      przetrwanie TDR (odtworzenie renderera, blokada podejrzanych materiałów), biblioteka `.kmat` (import/eksport)
- [x] Grafika: przebiegi klatki (cienie → scena → UI), MSAA 1–8x przełączane w locie, cienie kaskadowe słońca (CSM,
      stabilne, PCF), niebo z tarczą słońca i barwami wieczoru, mgła w kolorze nieba, woda morska (fale, odbicie,
      odblask, cienie), tekstury terenu (splatting wg wysokości i nachylenia, triplanar na skałach), oświetlenie PBR
      (`s.roughness`, `s.metallic`, odbicie nieba) także w materiałach użytkownika
- [x] Grafika, ciąg dalszy: obraz sceny w HDR, bloom, automatyczna ekspozycja, tonemapping ACES i korekcja barw
      (ustawienia w scenie: Lighting → Ekspozycja i efekty), światła punktowe i reflektory (klasa Light, clustered
      forward – setki lamp), skalowalność grafiki (presety Niska–Epicka, rozdzielczość renderowania, cienie, limit
      świateł; Widok → Grafika)
- [x] Woda i teren: kopia sceny dla przezroczystych (refrakcja, głębia), woda z falami Gerstnera, pochłanianiem
      światła wg głębokości, pianą przy brzegu, odbiciami SSR i odblaskami lamp; teren z mieszaniem warstw wg
      wysokości tekstur, bez powtarzania tekstur, z reliefem, mokrym piaskiem i kaustykami; normal mapy
      w materiałach (`normalMap`, `bumpNormal`) i `sceneColor`/`sceneDepth` dla szkła
- [x] Ocean: siatka LOD przypięta do świata (bez przeskoków przy ruchu kamery), 32 fale liczone w pikselu,
      białe grzywy z jakobianu, prześwit turkusu w grzbietach, stan morza (gładko–sztorm) w scenie i w edytorze
- [x] Chmury wolumetryczne (raymarching, światło słońca przez chmurę, perspektywa powietrzna), cienie chmur na
      terenie i wodzie, chmury w odbiciach wody; zachmurzenie i wiatr w Lighting, jakość chmur w Widok → Grafika
- [x] TAA (jitter Haltona, przerzutowanie historii, przycinanie wariancją) i SSAO (z głębi, rozmycie z zachowaniem
      krawędzi); presety: TAA od Średniej, SSAO od Wysokiej, MSAA tylko na Epickiej
- [x] Trawa GPU-driven: compute wybiera źdźbła (maska łąki, zasięg wg rangi, kadr), rysowanie pośrednie w 3 LOD,
      wiatr, kolor z tekstury terenu; wysokość/wiatr w Terrain, zasięg/gęstość w Widok → Grafika
- [x] Odrzucanie: frustum culling (teren, trawa, Party, światła, kaskady cieni) i distance culling Partów
      (`drawDistance` per Part, próg wielkości na ekranie w presetach)
- [x] Fizyka Jolt (double precision): `Anchored`/`CanCollide`, kolizje terenu per chunk, kontakty, prędkość,
      impulsy, raycast; postać gracza (WASD, skok, kamera z trzeciej osoby) w trybie Graj, tryb Uruchom bez postaci

## Następne kroki (w kolejności)

1. **Grafika** (priorytet; realizujemy po kolei, każda technika z przełącznikiem/presetem w `GraphicsSettings`):
   - [x] 1.1 **Oświetlenie z otoczenia (IBL)** – niebo z chmurami w cubemapie (jedna ściana na klatkę),
     światło rozproszone i przefiltrowane odbicia GGX w `shade()`, woda odbija chmury wolumetryczne (gdy SSR nic nie
     trafi); `environment` / `environmentDiffuse` dla shaderów użytkownika. Dalej: lokalne sondy odbić (wnętrza).
   - [x] 1.2 **Wektory ruchu i TAA dalej** – przebieg ruchu (ruchome Party, trawa na wietrze; reszta z głębi i ruchu
     kamery), ruch bez jittera, upscaling TAA przy `renderScale` < 1 (wynik i postprocess w rozdzielczości okna,
     wyostrzanie), Średnia = 75% z upscalingiem. Dalej: ujemny LOD bias tekstur przy upscalingu, wektory ruchu
     dla wierzchołków przesuwanych w shaderach materiałów.
   - [x] 1.3 **Trawa dalej** (wg „Procedural Grass in Ghost of Tsushima”) – źdźbła jako krzywe Béziera, kępy
     (Voronoi: wysokość, kierunek, odcień), wiatr z powiewami i kołysaniem, cieniowanie wzdłuż źdźbła (prześwit,
     żyłka, AO, mniej połysku w oddali), cienie trawy w bliskich kaskadach (od Wysokiej), uginanie i wycinanie
     trawy przez Party i postać gracza, teren pod trawą przyciemniony bez granicy zasięgu; spokojny wiatr dla
     wysokiej trawy, płynne LOD (geomorfing, stopniowe przerzedzanie), łąka w oddali na terenie (łaty, fale
     powiewów). Dalej: kwiaty/odmiany źdźbeł, kępy na plaży, składanie krótkich źdźbeł, trwałe ślady zgniecenia.
   - [x] 1.4 **Drzewa i krzewy** – proceduralne drzewa (3 gatunki × 3 odmiany: liściaste, iglaste, krzewy; pień
     i gałęzie z rurek, liście/igły na kartach rysowane shaderem), rozmieszczenie per chunk (lasy i polany,
     wyżej iglaste, gęstość lasu w scenie), wybór na GPU (odległość, kadr, kaskady cieni), 2 poziomy siatek
     i impostory (atlas 8 kierunków, kolor + normalne) z przejściami ditherem, wiatr w koronach (te same powiewy
     co trawa), cienie, wektory ruchu, kolizje pni. Dalej: więcej gatunków i opadłe liście, impostory oktaedryczne
     (widok z góry), cienie impostorów w dalekiej kaskadzie, edycja/sadzenie drzew w edytorze.
   - [x] 1.5 **Hi-Z i odrzucanie zasłoniętych** – piramida głębi (compute, najdalsza głębia w mipach) z głębi
     nieprzezroczystych, dostępna shaderom (set 0 / binding 9, `kaputHiZOccluded`); dwa przebiegi: najpierw
     z piramidą poprzedniej klatki, potem kandydaci sprawdzani z piramidą bieżącej klatki (bez znikania przy
     odsłanianiu); drzewa (za wzgórzem ~13 tys. mniej), przełącznik w Widok → Grafika, licznik w statystykach.
     Dalej: Party (instancje na GPU), klastry (1.6), SSGI (1.9); test odrzucania także dla cieni.
   - [ ] 1.6 **Wirtualna geometria (cluster LOD)** – siatki dzielone na klastry (~128 trójkątów) z hierarchią
     uproszczeń (DAG, meshoptimizer `clusterlod`) i błędem geometrycznym; compute wybiera cięcie hierarchii (błąd
     < piksel), odrzuca klastry (kadr, stożek normalnych, Hi-Z) i rysuje jednym poleceniem pośrednim (vertex
     pulling; mesh shadery, gdy GPU je ma). Bez przeskoków LOD i ditheru. Najpierw drzewa – nowy generator
     z tysiącami drobnych liści i koronami z wielu brył, cienie z tej samej hierarchii; potem Party i modele.
   - [ ] 1.7 **Woksele dla daleka** – każdy rodzaj drzewa wypiekany do rzadkiej siatki wokseli (pokrycie, kolor,
     normalna); najwyższe poziomy hierarchii to woksele zamiast trójkątów – korona z daleka ma objętość i wygląda
     dobrze z każdego kąta (także z góry). Zastępuje impostory (zostają dla Niskiej, dopóki trzeba).
   - [ ] 1.8 **Proxy bez danych instancji** – najdalszy las jako jedna bryła na chunk (scalona siatka / woksele
     z kolorem, liczona w wątku z rozmieszczenia jak siatka terenu): kilometry lasu w koszcie terenu.
   - [ ] 1.9 **Hybrydowe GI (ekran + woksele, bez raytracingu)** – clipmapa wokseli wokół kamery (teren, drzewa,
     Party) oświetlona słońcem z mapą cieni; SSGI po Hi-Z, a promienie wychodzące poza ekran lub zasłonięte
     dokańczane w wokselach; akumulacja w czasie i odszumianie. Ciemne wnętrze lasu, światło odbite pod
     koronami, pochmurny dzień bez płaskości.
   - [ ] 1.10 **Łąka i las dalej** – kwiaty i odmiany trawy (kępy, kłosy, plamy), kamienie rozrzucane jak drzewa
     (z kolizją), drobna rzeźba terenu blisko kamery, podszyt na skraju lasu, zachmurzenie całkowite (stratus).
   - [ ] 1.11 **Cienie lamp** – mapy cieni dla reflektorów i lamp punktowych (atlas, budżet wg odległości).
   - [ ] 1.12 **Mgła wolumetryczna** – mgła i promienie słońca (god rays) przez froxele, światła lamp w mgle.
   - [ ] 1.13 **Chmury taniej i ostrzej** – raymarching w niższej rozdzielczości z akumulacją w czasie.
   - [ ] 1.14 **Lepsze AO** – GTAO / AO z normalnych zamiast z samej głębi (część zastąpi GI z 1.9).
   - [ ] 1.15 **Woda dalej** – widok spod wody, fale słabnące na płyciźnie, ocean FFT (widmo fal na GPU,
     łamiące się fale), bryzgi i piana z cząsteczek.
2. **Edytor: wygoda** – zaznaczanie wielu obiektów (Ctrl/ramka), kopiuj/wklej, natywne okna plików, ikony.
3. **Assety** – import modeli glTF, menedżer zasobów, miniatury w panelu Wstaw.
4. **Rozgrywka** – zdrowie i odrodzenie gracza, UI gry z Lua (napisy, przyciski), dźwięki; fizyka: spawy/zawiasy,
   materiały fizyczne, czujniki (strefy), łączenie Partów w jedno ciało.
5. **Świat** – edycja terenu (pędzle) zapisywana per chunk, streaming obiektów razem z chunkami.
6. Audio, sieć (multiplayer) – później.
