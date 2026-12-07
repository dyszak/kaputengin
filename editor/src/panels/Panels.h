#pragma once

// Panele edytora. Kazdy panel to jedna funkcja rysujaca w swoim pliku .cpp.
// Nowy panel: dodaj deklaracje tutaj, plik w panels/, wpis w editor/CMakeLists.txt,
// wywolanie w EditorApp::onGui() i (opcjonalnie) miejsce w domyslnym ukladzie (EditorApp::buildDefaultLayout).

#include "EditorContext.h"

namespace kaput::editor {

// Tytuly okien (czesc po ### to staly identyfikator ImGui - nie zmienia sie przy tlumaczeniu).
inline constexpr const char* kExplorerWindow = "Eksplorator###Explorer";
inline constexpr const char* kPropertiesWindow = "Właściwości###Properties";
inline constexpr const char* kToolboxWindow = "Wstaw###Toolbox";
inline constexpr const char* kOutputWindow = "Konsola###Output";

struct PanelVisibility {
    bool explorer = true;
    bool properties = true;
    bool toolbox = true;
    bool output = true;
    bool resetLayout = false; // Widok > Przywroc uklad
};

void drawMenuBar(EditorContext& ctx, PanelVisibility& panels);
void drawFileDialogs(EditorContext& ctx);
// Zwraca wysokosc paska narzedzi (dokowanie zaczyna sie pod nim).
float drawToolbar(EditorContext& ctx);
void drawExplorer(EditorContext& ctx, bool* open);
void drawProperties(EditorContext& ctx, bool* open);
void drawToolbox(EditorContext& ctx, bool* open);
void drawOutput(EditorContext& ctx, bool* open);
struct ViewportRect {
    float x = 0, y = 0, width = 0, height = 0;
};

// Pasek zakladek nad srodkiem okna (Scena | skrypty | Dokumentacja API). Zwraca obszar pod paskiem.
ViewportRect drawDocumentTabs(EditorContext& ctx, const ViewportRect& central);
// Zakladka skryptu: edytor kodu (kolorowanie, podpowiedzi, Ctrl+klik -> dokumentacja) w obszarze rect.
void drawScriptEditor(EditorContext& ctx, const ViewportRect& rect);
// Zakladka Dokumentacja API: spis, wyszukiwarka, opis wpisu ctx.documents.docsEntry.
void drawApiReference(EditorContext& ctx, const ViewportRect& rect);

// Widok 3D: klikanie (picking), gizmo, kamera, nakladka ze statystykami.
// rect = obszar pod paskiem zakladek (tam, gdzie widac scene).
struct ViewportState {
    bool hovered = false;
    bool looking = false; // PPM - rozgladanie sie
};
void drawViewport(EditorContext& ctx, const ViewportRect& rect, ViewportState& state);

// Wspolne skroty klawiszowe (Ctrl+S, Ctrl+Z, Delete, ...).
void handleShortcuts(EditorContext& ctx);

} // namespace kaput::editor
