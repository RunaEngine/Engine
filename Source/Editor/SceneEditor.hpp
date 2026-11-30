#pragma once

// In-viewport scene editing with ImGui + ImGuizmo:
//   - left click selects a model (ray cast) or a light (its icon); clicking empty space clears the selection
//   - gizmo always in WORLD space for move/rotate (ImGuizmo keeps scale on the object's axes: a world-axis
//     scale of a rotated object would need shear, which a TRS transform cannot hold)
//   - W / E / R switch move / rotate / scale (while the right mouse button is not flying the camera), Esc deselects
//   - panels: tools, scene outliner, properties (transform, light, renderer settings)
// Call Draw() between ImGui::NewFrame and ImGui::Render (RHI::OnImgui).

#include "Runtime/RHI/NRI/NRICamera.hpp"
#include "Runtime/Renderer/ModelRenderer.hpp"
#include "Runtime/Scene/Scene.hpp"
#include <imgui.h>
#include <ImGuizmo.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <cstdio>

class SceneEditor
{
private:
    Scene& EditedScene;
    ModelRenderer& Renderer;
    uint32_t SelectedId = 0;
    ImGuizmo::OPERATION Operation = ImGuizmo::TRANSLATE;
    bool bSnap = false;
    float TranslateSnap = 0.5f;
    float RotateSnap = 15.0f;
    float ScaleSnap = 0.1f;

    static constexpr float LIGHT_ICON_RADIUS = 11.0f;

public:
    SceneEditor(Scene& scene, ModelRenderer& renderer) : EditedScene(scene), Renderer(renderer) {}

    void Draw(const NRICamera& camera)
    {
        ImGuiIO& io = ImGui::GetIO();
        const glm::mat4 view = camera.GetViewMatrix();
        const glm::mat4 projection = camera.GetProjectionMatrix();

        ImGuizmo::BeginFrame();
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
        ImGuizmo::SetRect(0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y);

        HandleShortcuts(io);
        DrawToolbar();
        DrawOutliner();
        DrawProperties();
        DrawLightIcons(view, projection, io);

        SceneObject* selected = EditedScene.Find(SelectedId);
        if (selected)
            DrawGizmo(*selected, view, projection);

        HandleClick(view, projection, io);
    }

    uint32_t GetSelectedId() const { return SelectedId; }

private:
    void HandleShortcuts(const ImGuiIO& io)
    {
        if (io.WantTextInput || ImGui::IsMouseDown(ImGuiMouseButton_Right)) return;
        if (ImGui::IsKeyPressed(ImGuiKey_W, false)) Operation = ImGuizmo::TRANSLATE;
        if (ImGui::IsKeyPressed(ImGuiKey_E, false)) Operation = ImGuizmo::ROTATE;
        if (ImGui::IsKeyPressed(ImGuiKey_R, false)) Operation = ImGuizmo::SCALE;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) SelectedId = 0;
    }

    void DrawToolbar()
    {
        ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("Ferramentas", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        if (ImGui::RadioButton("Mover (W)", Operation == ImGuizmo::TRANSLATE)) Operation = ImGuizmo::TRANSLATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Rotacionar (E)", Operation == ImGuizmo::ROTATE)) Operation = ImGuizmo::ROTATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Escalar (R)", Operation == ImGuizmo::SCALE)) Operation = ImGuizmo::SCALE;

        ImGui::Checkbox("Snap", &bSnap);
        if (bSnap)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(70.0f);
            if (Operation == ImGuizmo::TRANSLATE) ImGui::DragFloat("##snap", &TranslateSnap, 0.05f, 0.01f, 100.0f, "%.2f m");
            else if (Operation == ImGuizmo::ROTATE) ImGui::DragFloat("##snap", &RotateSnap, 1.0f, 1.0f, 180.0f, "%.0f deg");
            else ImGui::DragFloat("##snap", &ScaleSnap, 0.01f, 0.01f, 10.0f, "%.2f");
        }
        ImGui::TextDisabled("Gizmo no espaco do mundo. Escala segue os eixos do objeto.");
        ImGui::TextDisabled("Botao direito + WASD: voar com a camera");
        ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
        ImGui::End();
    }

    void DrawOutliner()
    {
        ImGui::SetNextWindowPos(ImVec2(10.0f, 140.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(240.0f, 260.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("Cena");
        for (const auto& object : EditedScene.GetObjects())
        {
            const char* kind = object->Light ? "[Luz]" : "[Modelo]";
            char label[160];
            std::snprintf(label, sizeof(label), "%s %s##%u", kind, object->Name.c_str(), object->Id);
            if (ImGui::Selectable(label, object->Id == SelectedId))
                SelectedId = object->Id;
        }
        ImGui::End();
    }

    void DrawProperties()
    {
        ImGui::SetNextWindowPos(ImVec2(10.0f, 410.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(300.0f, 380.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("Propriedades");

        if (SceneObject* object = EditedScene.Find(SelectedId))
        {
            ImGui::Text("%s", object->Name.c_str());
            ImGui::SeparatorText("Transform (mundo)");
            ImGui::DragFloat3("Posicao", glm::value_ptr(object->Transform.Position), 0.05f);

            glm::vec3 euler = glm::degrees(glm::eulerAngles(object->Transform.Rotation));
            if (ImGui::DragFloat3("Rotacao", glm::value_ptr(euler), 0.5f))
                object->Transform.Rotation = glm::quat(glm::radians(euler));

            if (!object->Light)
                ImGui::DragFloat3("Escala", glm::value_ptr(object->Transform.Scale), 0.01f, 0.001f, 1000.0f);

            if (object->Light)
                DrawLightProperties(*object->Light);
        }
        else
        {
            ImGui::TextDisabled("Nenhum objeto selecionado");
        }

        ImGui::SeparatorText("Renderizacao");
        RenderSettings& settings = Renderer.Settings;
        ImGui::ColorEdit3("Ambiente", glm::value_ptr(settings.AmbientColor));
        ImGui::Checkbox("Sombras", &settings.bShadows);
        ImGui::DragFloat("Distancia da sombra", &settings.ShadowDistance, 0.5f, 5.0f, 300.0f, "%.0f m");
        ImGui::DragFloat("Bias de profundidade", &settings.ShadowDepthBias, 0.00005f, 0.0f, 0.01f, "%.5f");
        ImGui::DragFloat("Offset na normal", &settings.ShadowNormalOffset, 0.05f, 0.0f, 10.0f, "%.2f texels");
        ImGui::End();
    }

    static void DrawLightProperties(LightComponent& light)
    {
        ImGui::SeparatorText("Luz");
        int type = (int)light.Type;
        const char* types[] = { "Direcional", "Pontual", "Spot" };
        if (ImGui::Combo("Tipo", &type, types, 3))
            light.Type = (ELightType)type;
        ImGui::ColorEdit3("Cor", glm::value_ptr(light.Color));
        const char* unit = light.Type == ELightType::Directional ? "%.2f lux" : "%.1f cd";
        ImGui::DragFloat("Intensidade", &light.Intensity, light.Type == ELightType::Directional ? 0.05f : 0.5f, 0.0f, 100000.0f, unit);
        if (light.Type != ELightType::Directional)
            ImGui::DragFloat("Alcance", &light.Range, 0.1f, 0.0f, 1000.0f, light.Range > 0.0f ? "%.1f m" : "infinito");
        if (light.Type == ELightType::Spot)
        {
            float inner = glm::degrees(light.InnerConeAngle);
            float outer = glm::degrees(light.OuterConeAngle);
            if (ImGui::DragFloat("Cone interno", &inner, 0.5f, 0.0f, 89.0f, "%.1f deg")) light.InnerConeAngle = glm::radians(std::min(inner, glm::degrees(light.OuterConeAngle)));
            if (ImGui::DragFloat("Cone externo", &outer, 0.5f, 1.0f, 89.0f, "%.1f deg")) light.OuterConeAngle = glm::radians(std::max(outer, glm::degrees(light.InnerConeAngle)));
        }
        ImGui::Checkbox("Projeta sombra", &light.bCastShadows);
        if (light.Type != ELightType::Directional)
            ImGui::TextDisabled("Sombras: so a primeira luz direcional");
    }

    void DrawGizmo(SceneObject& object, const glm::mat4& view, const glm::mat4& projection)
    {
        ImGuizmo::OPERATION operation = Operation;
        if (object.Light && operation == ImGuizmo::SCALE) return; // lights have no size

        glm::mat4 matrix = object.Transform.ToMatrix();
        glm::vec3 snap = glm::vec3(operation == ImGuizmo::TRANSLATE ? TranslateSnap : operation == ImGuizmo::ROTATE ? RotateSnap : ScaleSnap);
        ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(projection), operation, ImGuizmo::WORLD,
            glm::value_ptr(matrix), nullptr, bSnap ? glm::value_ptr(snap) : nullptr);

        if (ImGuizmo::IsUsing())
        {
            object.Transform.FromMatrix(matrix);
            if (object.Light) object.Transform.Scale = glm::vec3(1.0f);
        }
    }

    // Screen position of a world point; false when behind the camera.
    static bool WorldToScreen(const glm::vec3& world, const glm::mat4& viewProjection, const ImVec2& displaySize, ImVec2& out)
    {
        const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0f);
        if (clip.w <= 0.001f) return false;
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        out = ImVec2((ndc.x * 0.5f + 0.5f) * displaySize.x, (0.5f - ndc.y * 0.5f) * displaySize.y);
        return true;
    }

    void DrawLightIcons(const glm::mat4& view, const glm::mat4& projection, const ImGuiIO& io)
    {
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        const glm::mat4 viewProjection = projection * view;
        for (const auto& object : EditedScene.GetObjects())
        {
            if (!object->Light) continue;
            ImVec2 screen;
            if (!WorldToScreen(object->Transform.Position, viewProjection, io.DisplaySize, screen)) continue;

            const LightComponent& light = *object->Light;
            const glm::vec3 c = glm::clamp(light.Color, glm::vec3(0.0f), glm::vec3(1.0f));
            const ImU32 color = IM_COL32((int)(c.r * 255), (int)(c.g * 255), (int)(c.b * 255), 255);
            const bool selected = object->Id == SelectedId;

            if (light.Type != ELightType::Point)
            {
                ImVec2 tip;
                if (WorldToScreen(object->Transform.Position + object->GetLightDirection() * 1.5f, viewProjection, io.DisplaySize, tip))
                    draw->AddLine(screen, tip, color, 2.0f);
            }
            draw->AddCircleFilled(screen, LIGHT_ICON_RADIUS, IM_COL32(20, 20, 20, 200));
            draw->AddCircle(screen, LIGHT_ICON_RADIUS, selected ? IM_COL32(255, 200, 0, 255) : color, 0, selected ? 3.0f : 2.0f);
            const char* letter = light.Type == ELightType::Directional ? "D" : light.Type == ELightType::Spot ? "S" : "P";
            const ImVec2 textSize = ImGui::CalcTextSize(letter);
            draw->AddText(ImVec2(screen.x - textSize.x * 0.5f, screen.y - textSize.y * 0.5f), color, letter);
        }
    }

    void HandleClick(const glm::mat4& view, const glm::mat4& projection, const ImGuiIO& io)
    {
        if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || io.WantCaptureMouse) return;
        if (ImGuizmo::IsOver() || ImGuizmo::IsUsing()) return;

        const ImVec2 mouse = io.MousePos;
        const glm::mat4 viewProjection = projection * view;

        // Light icons first: they sit on top of the geometry.
        float bestIconDistance = LIGHT_ICON_RADIUS + 2.0f;
        uint32_t iconHit = 0;
        for (const auto& object : EditedScene.GetObjects())
        {
            if (!object->Light) continue;
            ImVec2 screen;
            if (!WorldToScreen(object->Transform.Position, viewProjection, io.DisplaySize, screen)) continue;
            const float dx = screen.x - mouse.x, dy = screen.y - mouse.y;
            const float distance = std::sqrt(dx * dx + dy * dy);
            if (distance < bestIconDistance)
            {
                bestIconDistance = distance;
                iconHit = object->Id;
            }
        }
        if (iconHit)
        {
            SelectedId = iconHit;
            return;
        }

        // Camera ray through the cursor. The projection is OpenGL-style (glm::perspective): NDC z in [-1, 1].
        const glm::vec2 ndc((mouse.x / io.DisplaySize.x) * 2.0f - 1.0f, 1.0f - (mouse.y / io.DisplaySize.y) * 2.0f);
        const glm::mat4 inverse = glm::inverse(viewProjection);
        glm::vec4 nearPoint = inverse * glm::vec4(ndc, -1.0f, 1.0f);
        glm::vec4 farPoint = inverse * glm::vec4(ndc, 1.0f, 1.0f);
        nearPoint /= nearPoint.w;
        farPoint /= farPoint.w;
        const glm::vec3 origin = glm::vec3(nearPoint);
        const glm::vec3 direction = glm::normalize(glm::vec3(farPoint - nearPoint));

        const RayHit hit = EditedScene.RayCast(origin, direction);
        SelectedId = hit.Object ? hit.Object->Id : 0;
    }
};
