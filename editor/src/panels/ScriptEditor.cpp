#include "panels/Panels.h"

#include <kaput/ui/ImGuiLayer.h>

#include <algorithm>
#include <imgui.h>
#include <string>

namespace kaput::editor {
namespace {

// InputText na std::string (bufor rosnie razem z tekstem).
int resizeCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

// Sciagawka API pokazywana obok kodu (pelny opis: docs/SCRIPTING.md).
constexpr const char* kCheatSheet = R"api(GLOBALNE
  self            obiekt, w którym leży skrypt
  script          sam skrypt
  scene           find(ścieżka) findAll(nazwa) children()
                  create("Part"|"Folder", {pola})
                  raycast(skąd, kierunek, zasięg?, pomiń?)
                  on("update", fn(dt))   gravity  name
  player          object body position velocity grounded
                  walkSpeed jumpSpeed :owns(obj) :teleport(v)
                  :on("touch", fn)  (nil w trybie Uruchom)
  input           down(k) pressed(k) released(k) axis(-k, +k)
                  "a".."z" "0".."9" space shift ctrl alt
                  enter up down left right f1.. mouse1..3
  time            now delta frame
  wait(s?)  spawn(fn, ...)  delay(s, fn)  every(s, fn)
  log.info/warn/error(...)   print(...)

OBIEKT (obj)
  name class id alive parent attrs
  position rotation localPosition localRotation size
  Part: color shape anchored collide velocity
        angularVelocity mass
  :on("touch"|"touchEnd"|"destroy", fn) -> conn
  :destroy() :clone({pola}?) :child(n) :find(ścieżka)
  :children() :descendants() :isA(klasa)
  :isDescendantOf(obj) :translate(v) :rotate(oś, st)
  :lookAt(cel) :applyImpulse(v) :applyAngularImpulse(v)

TYPY
  vec3(x,y,z)  vec3.up/forward/...  .x .length .normalized
               :dot :cross :lerp :distance :angle :with{y=0}
  quat.euler(x,y,z) quat.axis(oś, st) quat.lookAt(dir)
               q*q  q*v  .euler .forward :inverse :slerp
  color(r,g,b) color.rgb(255,..) color.hex("#ff8800")
               color.hsv(h,s,v) color.red ...  .hex :lerp
  conn:off()  conn.active

ZDARZENIE touch: fn(other, contact)
  other = obiekt albo nil (teren)
  contact.position .normal .speed .terrain
)api";

} // namespace

void drawScriptEditor(EditorContext& ctx) {
    if (!ctx.openScriptId.valid()) return;
    scene::Entity script = ctx.scene.findById(ctx.openScriptId);
    if (!script || !script.has<scene::ScriptComponent>()) {
        ctx.openScriptId = UUID(0); // skrypt usuniety
        return;
    }

    const std::string title = "Skrypt: " + script.name() + kScriptEditorWindow;
    // Za pierwszym razem na srodku ekranu (potem ImGui pamieta pozycje / dokowanie w kaputstudio.ini).
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.45f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(760, 560), ImGuiCond_FirstUseEver);
    bool open = true;
    if (ImGui::Begin(title.c_str(), &open)) {
        auto& component = script.get<scene::ScriptComponent>();
        const scene::Entity parent = script.parent();
        ImGui::TextDisabled("self = %s", parent ? parent.name().c_str() : "nil (skrypt sceny)");
        ImGui::SameLine();
        if (ImGui::Checkbox("Włączony", &component.enabled)) ctx.dirty = true;
        if (ImGui::IsItemActivated()) ctx.beginEdit();
        ImGui::SameLine();
        const auto lines = std::count(component.source.begin(), component.source.end(), '\n') + 1;
        ImGui::TextDisabled("| %d linii", static_cast<int>(lines));
        static bool showApi = true;
        ImGui::SameLine();
        ImGui::Checkbox("API", &showApi);
        if (ctx.playing) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Gra trwa - kod tylko do odczytu (Stop, aby edytować)");
        }

        ImGuiInputTextFlags flags = ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackResize;
        if (ctx.playing) flags |= ImGuiInputTextFlags_ReadOnly;

        ImGui::PushFont(ImGuiLayer::monoFont());
        const float apiWidth = showApi ? std::min(ImGui::GetContentRegionAvail().x * 0.42f, 430.0f) : 0.0f;
        const float codeWidth = showApi ? -apiWidth - ImGui::GetStyle().ItemSpacing.x : -FLT_MIN;
        std::string& source = component.source;
        if (ImGui::InputTextMultiline("##source", source.data(), source.capacity() + 1, ImVec2(codeWidth, -FLT_MIN),
                                      flags, resizeCallback, &source))
            ctx.dirty = true;
        if (ImGui::IsItemActivated()) ctx.beginEdit(); // jedna migawka cofania na sesje edycji
        if (showApi) {
            ImGui::SameLine();
            ImGui::BeginChild("##api", ImVec2(apiWidth, -FLT_MIN), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::TextUnformatted(kCheatSheet);
            ImGui::EndChild();
        }
        ImGui::PopFont();
    }
    ImGui::End();
    if (!open) ctx.openScriptId = UUID(0);
}

} // namespace kaput::editor
