#include "panels/Panels.h"

#include <kaput/Engine.h>
#include <kaput/core/Log.h>

#include <cmath>
#include <string>
#include <utility>

#include <cstring>
#include <imgui.h>

namespace kaput::editor {

namespace {

// Widok > Wirtualna geometria: podglady potoku klastrow (ROADMAP 1.7e) i las testowy (do czasu Partow
// w klastrach, 1.8, jedyna zawartosc rysowana klastrami).
void drawVirtualGeometryMenu(EditorContext& ctx) {
    if (!ImGui::BeginMenu("Wirtualna geometria")) return;
    ImGui::SeparatorText("Podgląd");
    const std::pair<int, const char*> views[] = {
        {0, "Materiał"}, {1, "Klastry"}, {2, "Poziomy hierarchii (LOD)"}, {3, "Raster: sprzętowy / programowy"},
        {4, "Trójkąty"}, {5, "Overdraw"}};
    const char* tips[] = {
        "Zwykły obraz.",
        "Każdy klaster (do 128 trójkątów) w innym kolorze – widać, jak siatka dzieli się na klastry.",
        "Kolor = poziom hierarchii uproszczeń: z daleka klastry z wyższych (prostszych) poziomów.",
        "Niebieskie klastry rysuje karta graficzna, czerwone – raster programowy (małe, dalekie klastry).",
        "Każdy trójkąt w innym kolorze – gęstość siatki na ekranie (przy dobrym cięciu trójkąty mają\npodobną "
        "wielkość niezależnie od odległości).",
        "Ile razy piksel został zrasteryzowany: niebieski 1, zielony 2–3, żółty 4–7, czerwony 8+.\nWymaga bufora "
        "widoczności."};
    for (const auto& [mode, label] : views) {
        if (ImGui::MenuItem(label, nullptr, ctx.clusterDebugView == mode)) ctx.clusterDebugView = mode;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tips[mode]);
    }
    ImGui::SeparatorText("Las testowy");
    const world::WorldPos center = ctx.camera.position;
    if (ImGui::MenuItem("Posadź 1 000 drzew wokół kamery")) ctx.clusterForest.plant(*ctx.sceneRenderer, center, 1000, 150.0);
    if (ImGui::MenuItem("Posadź 20 000 drzew wokół kamery"))
        ctx.clusterForest.plant(*ctx.sceneRenderer, center, 20000, 1200.0);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Pełne siatki drzew (9 gatunków/wariantów) rysowane wirtualną geometrią.\n"
                          "Nie zapisują się w scenie – służą do sprawdzania wydajności i podglądów.");
    if (ImGui::MenuItem("Usuń las testowy", nullptr, false, !ctx.clusterForest.empty()))
        ctx.clusterForest.clear(*ctx.sceneRenderer);
    if (!ctx.clusterForest.empty())
        ImGui::TextDisabled("%zu drzew (czeka na teren: %zu)", ctx.clusterForest.planted(), ctx.clusterForest.pending());
    ImGui::EndMenu();
}

} // namespace
namespace {

// Bufor sciezki dla okien "Otworz" / "Zapisz jako".
char g_pathBuffer[512] = "scenes/demo.kscene";

void setPathBuffer(const std::string& path) {
    std::strncpy(g_pathBuffer, path.c_str(), sizeof(g_pathBuffer) - 1);
    g_pathBuffer[sizeof(g_pathBuffer) - 1] = '\0';
}

std::string defaultScenePath(const EditorContext& ctx) {
    if (!ctx.scenePath.empty()) return ctx.scenePath.generic_string();
    return "scenes/" + ctx.scene.settings().name + ".kscene";
}

bool pathPopup(const char* id, const char* button, bool* confirmed) {
    bool open = true;
    *confirmed = false;
    ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(id, &open, ImGuiWindowFlags_AlwaysAutoResize)) return false;

    ImGui::TextUnformatted("Ścieżka pliku sceny (*.kscene):");
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(500);
    const bool enter = ImGui::InputText("##path", g_pathBuffer, sizeof(g_pathBuffer),
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Spacing();
    if (ImGui::Button(button, ImVec2(120, 0)) || enter) {
        *confirmed = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Anuluj", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return true;
}

} // namespace

void drawMenuBar(EditorContext& ctx, PanelVisibility& panels) {
    if (!ImGui::BeginMainMenuBar()) return;

    if (ImGui::BeginMenu("Plik")) {
        if (ImGui::MenuItem("Nowa scena", "Ctrl+N")) ctx.newScene();
        if (ImGui::MenuItem("Scena demo")) ctx.loadDemoScene();
        ImGui::Separator();
        if (ImGui::MenuItem("Otwórz...", "Ctrl+O")) ctx.requestOpenDialog = true;
        if (ImGui::MenuItem("Zapisz", "Ctrl+S")) ctx.save();
        if (ImGui::MenuItem("Zapisz jako...", "Ctrl+Shift+S")) ctx.requestSaveAsDialog = true;
        ImGui::Separator();
        if (ImGui::MenuItem("Wyjdź", "Alt+F4")) ctx.engine->quit();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Edycja")) {
        if (ImGui::MenuItem("Cofnij", "Ctrl+Z", false, ctx.undo.canUndo())) ctx.performUndo();
        if (ImGui::MenuItem("Ponów", "Ctrl+Y", false, ctx.undo.canRedo())) ctx.performRedo();
        ImGui::Separator();
        const bool hasSelection = ctx.selection().valid();
        if (ImGui::MenuItem("Duplikuj", "Ctrl+D", false, hasSelection)) ctx.duplicateSelection();
        if (ImGui::MenuItem("Usuń", "Delete", false, hasSelection)) ctx.deleteSelection();
        if (ImGui::MenuItem("Pokaż zaznaczenie", "F", false, hasSelection)) ctx.focusSelection();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Test")) {
        if (ImGui::MenuItem("Graj (postać)", "F5", false, !ctx.playing)) ctx.startPlay(PlayMode::Play);
        if (ImGui::MenuItem("Uruchom (bez postaci)", "F8", false, !ctx.playing)) ctx.startPlay(PlayMode::Run);
        if (ImGui::MenuItem("Stop", "Shift+F5", false, ctx.playing)) ctx.stopPlay();
        ImGui::Separator();
        if (ImGui::MenuItem("Symuluj utratę GPU (TDR)"))
            ctx.engine->renderer().simulateDeviceLost(); // sprawdza odtwarzanie renderera (docs/SHADERS.md)
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Tak zachowa się edytor, gdy shader zawiesi kartę graficzną:\nrenderer zostanie odtworzony, a podejrzane materiały wyłączone.");
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Widok")) {
        ImGui::MenuItem("Eksplorator", nullptr, &panels.explorer);
        ImGui::MenuItem("Właściwości", nullptr, &panels.properties);
        ImGui::MenuItem("Wstaw", nullptr, &panels.toolbox);
        ImGui::MenuItem("Konsola", nullptr, &panels.output);
        if (ImGui::MenuItem("Przywróć układ paneli")) panels.resetLayout = true;
        ImGui::Separator();
        ImGui::MenuItem("Statystyki", nullptr, &ctx.showStats);
        ImGui::MenuItem("Siatka (wireframe)", "F1", &ctx.wireframe);
        drawVirtualGeometryMenu(ctx);
        if (ImGui::BeginMenu("Grafika")) {
            // Skalowalnosc (jak Scalability w UE): presety i pojedyncze opcje; ustawienia komputera, nie sceny.
            Renderer& r = ctx.engine->renderer();
            GraphicsSettings g = ctx.engine->graphics();
            bool changed = false;
            ImGui::TextDisabled("Jakość: %s", qualityName(g.quality));
            for (GraphicsQuality q : {GraphicsQuality::Low, GraphicsQuality::Medium, GraphicsQuality::High, GraphicsQuality::Epic}) {
                if (ImGui::MenuItem(qualityName(q), nullptr, g.quality == q)) {
                    g = graphicsPreset(q);
                    changed = true;
                }
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Epicka: TAA + MSAA 4x, SSAO, ostre i dalsze cienie, do 1024 świateł.");
            ImGui::Separator();
            GraphicsSettings custom = g;
            if (ImGui::BeginMenu("Antyaliasing (MSAA)")) {
                for (int samples : {1, 2, 4, 8}) {
                    const std::string label = samples == 1 ? std::string("Wyłączony") : std::to_string(samples) + "x";
                    if (ImGui::MenuItem(label.c_str(), nullptr, r.msaa() == samples, samples <= r.maxMsaa())) {
                        custom.msaa = samples;
                    }
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Rozdzielczość sceny")) {
                for (float scale : {0.5f, 0.67f, 0.75f, 1.0f, 1.5f, 2.0f}) {
                    const std::string label = std::to_string(static_cast<int>(scale * 100.0f)) + "%";
                    if (ImGui::MenuItem(label.c_str(), nullptr, std::abs(g.renderScale - scale) < 0.01f)) custom.renderScale = scale;
                }
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Mniej niż 100%% = szybciej: z TAA obraz składany do pełnej rozdzielczości z kolejnych klatek\n(upscaling TAA), bez TAA zwykłe skalowanie. Więcej = ostrzej (supersampling).\nInterfejs zawsze w pełnej rozdzielczości.");
            if (ImGui::BeginMenu("Mapa cieni (kaskady)", !ctx.engine->renderer().virtualShadows())) {
                for (std::uint32_t size : {1024u, 2048u, 4096u}) {
                    const std::string label = std::to_string(size) + " px";
                    if (ImGui::MenuItem(label.c_str(), nullptr, g.shadowMapSize == size)) custom.shadowMapSize = size;
                }
                ImGui::EndMenu();
            }
            ImGui::MenuItem("Wygładzanie czasowe (TAA)", nullptr, &custom.taa);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Gładkie krawędzie i brak migotania (łączy kilka klatek). Można łączyć z MSAA.");
            ImGui::MenuItem("Cienie otoczenia (SSAO)", nullptr, &custom.ssao);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Przyciemnienie zakamarków i miejsc styku obiektów.");
            ImGui::MenuItem("Oświetlenie z otoczenia (IBL)", nullptr, &custom.environmentLighting);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Światło i odbicia z nieba z chmurami (kolor nieba, zachód słońca, odbicia chmur w wodzie i metalu).");
            ImGui::MenuItem("Bloom (poświata)", nullptr, &custom.bloom);
            ImGui::MenuItem("Odbicia na wodzie (SSR)", nullptr, &custom.screenReflections);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Odbicia terenu i obiektów w wodzie i szkle (przestrzeń ekranu).");
            if (ImGui::BeginMenu("Chmury")) {
                const std::pair<int, const char*> levels[] = {{0, "Płaskie (najszybsze)"}, {16, "Niska"}, {32, "Wysoka"}, {48, "Epicka"}, {64, "Najwyższa"}};
                for (const auto& [steps, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.cloudSteps == steps)) custom.cloudSteps = steps;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Jakość chmur wolumetrycznych (liczba kroków na piksel nieba).");
            if (ImGui::BeginMenu("Trawa")) {
                struct Level {
                    float distance, density;
                    const char* label;
                };
                const Level levels[] = {{0.0f, 20.0f, "Wyłączona"}, {45.0f, 30.0f, "Niska (45 m)"},
                                        {70.0f, 45.0f, "Wysoka (70 m)"}, {110.0f, 70.0f, "Epicka (110 m)"}};
                for (const Level& l : levels) {
                    const bool current = g.grassDistance == l.distance && (l.distance == 0.0f || g.grassDensity == l.density);
                    if (ImGui::MenuItem(l.label, nullptr, current)) {
                        custom.grassDistance = l.distance;
                        custom.grassDensity = l.density;
                    }
                }
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Zasięg i gęstość źdźbeł trawy. Trawę w scenie włącza Terrain → Trawa.");
            ImGui::MenuItem("Cienie trawy", nullptr, &custom.grassShadows);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Źdźbła rzucają cień (na siebie i teren) w pobliżu kamery.");
            if (ImGui::BeginMenu("Drzewa")) {
                const std::pair<float, const char*> levels[] = {{0.0f, "Wyłączone"},
                                                                 {500.0f, "Niska (500 m)"},
                                                                 {900.0f, "Średnia (900 m)"},
                                                                 {1500.0f, "Wysoka (1,5 km)"},
                                                                 {2500.0f, "Epicka (2,5 km)"}};
                for (const auto& [distance, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.treeDistance == distance)) custom.treeDistance = distance;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Zasięg drzew (wirtualna geometria: szczegółowość dobiera się sama wg odległości).\n"
                                  "Drzewa w scenie włącza Terrain → Drzewa.");
            if (ImGui::BeginMenu("Odrzucanie małych obiektów")) {
                const std::pair<float, const char*> levels[] = {
                    {0.0f, "Wyłączone"}, {0.0015f, "Minimalne"}, {0.0025f, "Słabe"}, {0.004f, "Średnie"},
                    {0.006f, "Mocne (najszybsze)"}};
                for (const auto& [size, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.minObjectSize == size)) custom.minObjectSize = size;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Distance culling: Party, które z daleka są na ekranie mniejsze niż próg, nie są\n"
                                  "rysowane ani nie rzucają cienia. Odległość dla pojedynczego Partu: Właściwości →\n"
                                  "DrawDistance.");
            ImGui::MenuItem("Odrzucanie zasłoniętych (Hi-Z)", nullptr, &custom.occlusionCulling);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Occlusion culling: drzewa schowane za wzgórzami i innymi obiektami nie są rysowane\n"
                                  "(piramida głębi, sprawdzanie w dwóch przebiegach – nic nie znika przy odsłanianiu).");
            if (ImGui::BeginMenu("Szczegółowość geometrii")) {
                const std::pair<float, const char*> levels[] = {
                    {0.5f, "Najwyższa (0,5 px)"}, {1.0f, "Wysoka (1 px)"}, {1.5f, "Średnia (1,5 px)"}, {2.0f, "Niska (2 px)"},
                    {4.0f, "Najniższa (4 px)"}};
                for (const auto& [px, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.clusterError == px)) custom.clusterError = px;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Wirtualna geometria (klastry): największy dopuszczalny błąd uproszczenia na ekranie.\n"
                                  "Większy = mniej trójkątów z daleka, szybciej.");
            if (ImGui::BeginMenu("Szczegółowość geometrii w cieniach")) {
                const std::pair<float, const char*> levels[] = {
                    {1.0f, "Najwyższa (1 teksel)"}, {1.5f, "Wysoka (1,5 teksela)"}, {2.0f, "Średnia (2 teksele)"},
                    {3.0f, "Niska (3 teksele)"}, {4.0f, "Najniższa (4 teksele)"}};
                for (const auto& [texels, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.clusterShadowError == texels)) custom.clusterShadowError = texels;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Wirtualna geometria w mapach cieni: dopuszczalny błąd uproszczenia w tekselach danej\n"
                                  "kaskady (dalsze kaskady mają większe teksele – prostsze siatki). Nigdy dokładniej niż\n"
                                  "w obrazie.");
            if (ImGui::BeginMenu("Szczegółowość liści w cieniach")) {
                const std::pair<float, const char*> levels[] = {
                    {1.0f, "Jak reszta geometrii"}, {2.0f, "Wysoka (2×)"}, {3.0f, "Średnia (3×)"}, {4.0f, "Niska (4×)"},
                    {8.0f, "Najniższa (8×)"}};
                for (const auto& [factor, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.foliageShadowError == factor)) custom.foliageShadowError = factor;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Drzewa z liśćmi z trójkątów w mapach cieni: mnożnik dopuszczalnego błędu (wyżej).\n"
                                  "Liście w mapie cieni i tak rozmywa filtr – większy = dużo mniej trójkątów w cieniach.");
            ImGui::MenuItem("Bufor widoczności", nullptr, &custom.visibilityBuffer);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Wirtualna geometria: najpierw zapis, który trójkąt jest widoczny w pikselu, potem\n"
                                  "jedno cieniowanie na piksel (gęste liście nie są cieniowane wiele razy).");
            ImGui::MenuItem("Party jako wirtualna geometria", nullptr, &custom.partClusters);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Nieruchome Party bez własnego materiału rysowane potokiem klastrów: odrzucanie (kadr,\n"
                                  "odległość, zasłonięte, cienie) na GPU, koszt prawie nie rośnie z liczbą Partów.\n"
                                  "Ruchome i z materiałem – zawsze klasycznie.");
            ImGui::MenuItem("Raster programowy", nullptr, &custom.softwareRaster);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Wirtualna geometria: drobne, odległe klastry rasteryzowane w compute (karta graficzna\n"
                                  "rysuje małe trójkąty nieefektywnie). Działa razem z buforem widoczności.");
            ImGui::MenuItem("Woksele dla daleka", nullptr, &custom.farVoxels);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Dalekie drzewa rysowane z wypieczonych wokseli (bryła korony, światło z każdej strony)\n"
                                  "zamiast trójkątów mniejszych od piksela. Działa razem z buforem widoczności.");
            if (ImGui::BeginMenu("Próg wokseli")) {
                const std::pair<float, const char*> levels[] = {
                    {0.5f, "0,5 px (dalej)"}, {1.0f, "1 px"}, {1.5f, "1,5 px"}, {2.0f, "2 px"}, {4.0f, "4 px (bliżej)"}};
                for (const auto& [px, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.voxelPixels == px)) custom.voxelPixels = px;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Od jakiej odległości drzewo staje się wokselami: gdy najdrobniejszy woksel ma na ekranie\n"
                                  "najwyżej tyle pikseli. Większy próg = woksele bliżej (mniej szczegółów).");
            ImGui::MenuItem("Bliższe woksele", nullptr, &custom.nearVoxels, custom.farVoxels);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Drzewa niezasłonięte przez inne przechodzą na woksele dwa razy bliżej. Szybciej, gdy las\n"
                                  "widać z góry; w środku lasu bez zmian. Wymaga odrzucania zasłoniętych.");
            ImGui::MenuItem("Las po horyzont", nullptr, &custom.forestProxy, custom.visibilityBuffer);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Najdalszy las bez pojedynczych drzew: korony całych chunków jako kolumny 2–8 m,\n"
                                  "do końca terenu, także poza zasięgiem drzew. Koszt nie zależy od liczby drzew.\n"
                                  "Działa razem z buforem widoczności.");
            if (ImGui::BeginMenu("Próg lasu po horyzont", custom.forestProxy && custom.visibilityBuffer)) {
                const std::pair<float, const char*> levels[] = {
                    {0.5f, "0,5 px (dalej)"}, {1.0f, "1 px"}, {1.5f, "1,5 px"}, {2.0f, "2 px"}, {4.0f, "4 px (bliżej)"}};
                for (const auto& [px, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.forestProxyPixels == px)) custom.forestProxyPixels = px;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Od jakiej odległości las rysują kolumny zamiast drzew: gdy kolumna 2 m ma na ekranie\n"
                                  "najwyżej tyle pikseli (w obrazie 1080p). Większy próg = bliżej (mniej szczegółów).");
            ImGui::MenuItem("Wirtualna mapa cieni", nullptr, &custom.virtualShadows, ctx.engine->renderer().context().clipDistance());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Ostre cienie słońca tylko tam, gdzie je widać: mapa podzielona na strony, które zostają\n"
                                  "w pamięci, dopóki nic się pod nimi nie zmieni. Wyłączone = cztery kaskady.");
            ImGui::MenuItem("Cienie do końca terenu", nullptr, &custom.farShadows, custom.virtualShadows);
            if (ImGui::BeginMenu("Ostrość cieni", custom.virtualShadows)) {
                const std::pair<float, const char*> levels[] = {
                    {0.5f, "0,5 px (najostrzej)"}, {1.0f, "1 px"}, {1.5f, "1,5 px"}, {2.0f, "2 px"}, {3.0f, "3 px (najszybciej)"}};
                for (const auto& [px, label] : levels)
                    if (ImGui::MenuItem(label, nullptr, g.shadowTexels == px)) custom.shadowTexels = px;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Największy rozmiar teksela cienia na ekranie. Mniejszy = ostrzejszy cień, więcej stron.");
            if (!(custom == g)) {
                custom.quality = GraphicsQuality::Custom;
                g = custom;
                changed = true;
            }
            if (changed) {
                ctx.engine->setGraphics(g);
                log::info("Grafika: {} (MSAA {}x, skala {:.0f}%, cienie: {})", qualityName(g.quality), g.msaa, g.renderScale * 100.0f,
                          g.virtualShadows ? "wirtualna mapa" : "kaskady " + std::to_string(g.shadowMapSize) + " px");
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Pomoc")) {
        if (ImGui::MenuItem("Dokumentacja API skryptów")) ctx.openDocs();
        ImGui::Separator();
        ImGui::TextUnformatted("Kaput Studio - edytor kaputengin");
        ImGui::Separator();
        ImGui::TextUnformatted("PPM + mysz       rozglądanie się");
        ImGui::TextUnformatted("W A S D, Q / E   ruch kamery (z PPM lub nad widokiem)");
        ImGui::TextUnformatted("Shift            szybciej, kółko = prędkość");
        ImGui::TextUnformatted("LPM              zaznacz obiekt");
        ImGui::TextUnformatted("Ctrl+1..4        Zaznacz / Przesuń / Skaluj / Obróć");
        ImGui::TextUnformatted("F                pokaż zaznaczony obiekt");
        ImGui::TextUnformatted("F5 / F8          Graj (postać) / Uruchom (bez postaci)");
        ImGui::TextUnformatted("Shift+F5         Stop (przywraca scenę)");
        ImGui::TextUnformatted("W grze: WASD, Spacja - skok, PPM - kamera, kółko - zoom");
        ImGui::Separator();
        ImGui::TextUnformatted("Edytor kodu:");
        ImGui::TextUnformatted("Ctrl+Spacja      podpowiedzi");
        ImGui::TextUnformatted("Ctrl+klik / F1   dokumentacja funkcji");
        ImGui::TextUnformatted("Ctrl+/  Ctrl+D   komentarz / duplikuj linię");
        ImGui::TextUnformatted("Ctrl+W           zamknij zakładkę");
        ImGui::EndMenu();
    }

    ImGui::EndMainMenuBar();
}

void drawFileDialogs(EditorContext& ctx) {
    if (ctx.requestOpenDialog) {
        ctx.requestOpenDialog = false;
        setPathBuffer(defaultScenePath(ctx));
        ImGui::OpenPopup("Otwórz scenę");
    }
    if (ctx.requestSaveAsDialog) {
        ctx.requestSaveAsDialog = false;
        setPathBuffer(defaultScenePath(ctx));
        ImGui::OpenPopup("Zapisz scenę jako");
    }

    bool confirmed = false;
    if (pathPopup("Otwórz scenę", "Otwórz", &confirmed) && confirmed) ctx.openScene(g_pathBuffer);
    if (pathPopup("Zapisz scenę jako", "Zapisz", &confirmed) && confirmed) ctx.saveScene(g_pathBuffer);
}

void handleShortcuts(EditorContext& ctx) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return; // pisanie w polu tekstowym ma pierwszenstwo

    auto chord = [](ImGuiKeyChord c) { return ImGui::IsKeyChordPressed(c); };
    if (chord(ImGuiMod_Ctrl | ImGuiKey_N)) ctx.newScene();
    if (chord(ImGuiMod_Ctrl | ImGuiKey_O)) ctx.requestOpenDialog = true;
    if (chord(ImGuiMod_Ctrl | ImGuiKey_S)) ctx.save();
    if (chord(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S)) ctx.requestSaveAsDialog = true;
    if (chord(ImGuiMod_Ctrl | ImGuiKey_Z)) ctx.performUndo();
    if (chord(ImGuiMod_Ctrl | ImGuiKey_Y) || chord(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) ctx.performRedo();
    if (chord(ImGuiMod_Ctrl | ImGuiKey_D)) ctx.duplicateSelection();
    if (chord(ImGuiKey_Delete)) ctx.deleteSelection();
    if (chord(ImGuiMod_Ctrl | ImGuiKey_1)) ctx.tool = Tool::Select;
    if (chord(ImGuiMod_Ctrl | ImGuiKey_2)) ctx.tool = Tool::Move;
    if (chord(ImGuiMod_Ctrl | ImGuiKey_3)) ctx.tool = Tool::Scale;
    if (chord(ImGuiMod_Ctrl | ImGuiKey_4)) ctx.tool = Tool::Rotate;
    if (chord(ImGuiKey_F1)) ctx.wireframe = !ctx.wireframe;
    if (chord(ImGuiKey_F5)) ctx.startPlay(PlayMode::Play);
    if (chord(ImGuiKey_F8)) ctx.startPlay(PlayMode::Run);
    if (chord(ImGuiMod_Shift | ImGuiKey_F5)) ctx.stopPlay();
}

} // namespace kaput::editor
