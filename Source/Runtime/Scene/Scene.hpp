#pragma once

// Runtime scene: a flat list of objects, each with a transform, an optional model and an optional light.
// Gathers what the renderer needs each frame and answers ray casts against model triangles (selection).
// Hierarchies and components loaded from glTF maps come later; documents added here are flattened.

#include "Engine/Core/Object.hpp"
#include "Runtime/Asset/AssetDocument.hpp"
#include "Runtime/Renderer/ModelRenderer.hpp"
#include "Runtime/Scene/SceneRayCast.hpp"
#include "Runtime/Scene/Transform.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <optional>
#include <string>
#include <vector>

struct LightComponent
{
    ELightType Type = ELightType::Point;
    glm::vec3 Color = glm::vec3(1.0f);
    float Intensity = 1.0f;         // directional: lux, point/spot: candela (KHR_lights_punctual)
    float Range = 0.0f;             // 0 = infinite
    float InnerConeAngle = 0.0f;    // radians
    float OuterConeAngle = 0.7853981634f;
    bool bCastShadows = true;       // only the first directional light renders a shadow map
};

struct SceneObject
{
    uint32_t Id = 0;
    std::string Name;
    ::Transform Transform;
    SharedPtr<RenderModel> Model;
    std::optional<LightComponent> Light;

    // Lights shine along their local -Z (glTF convention).
    glm::vec3 GetLightDirection() const { return glm::normalize(Transform.Rotation * glm::vec3(0.0f, 0.0f, -1.0f)); }
};

struct RayHit
{
    SceneObject* Object = nullptr;
    float Distance = std::numeric_limits<float>::max();
};

class Scene : public Object
{
private:
    std::vector<UniquePtr<SceneObject>> Objects;
    uint32_t NextId = 1;

public:
    Scene() = default;

    SceneObject& AddModel(const std::string& name, SharedPtr<RenderModel> model, const Transform& transform = {})
    {
        SceneObject& object = Add(name, transform);
        object.Model = std::move(model);
        return object;
    }

    SceneObject& AddLight(const std::string& name, const LightComponent& light, const Transform& transform = {})
    {
        SceneObject& object = Add(name, transform);
        object.Light = light;
        return object;
    }

    // Adds the model and one light object per KHR_lights_punctual node of the document's default scene.
    SceneObject& AddDocument(const std::string& name, SharedPtr<RenderModel> model, const Transform& transform = {})
    {
        const glm::mat4 root = transform.ToMatrix();
        const AssetDocument& doc = *model->Document;
        SceneObject& object = AddModel(name, model, transform);
        const uint32_t modelId = object.Id;

        if (const SceneData* scene = doc.GetDefaultScene())
        {
            doc.ForEachNode(*scene, [&](const NodeData& node, const glm::mat4& nodeWorld)
            {
                if (node.LightIndex < 0) return;
                const LightData& data = doc.Lights[node.LightIndex];
                LightComponent light;
                light.Type = data.Type;
                light.Color = data.Color;
                light.Intensity = data.Intensity;
                light.Range = data.Range;
                light.InnerConeAngle = data.InnerConeAngle;
                light.OuterConeAngle = data.OuterConeAngle;
                light.bCastShadows = data.bCastShadows;
                Transform lightTransform;
                lightTransform.FromMatrix(root * nodeWorld);
                lightTransform.Scale = glm::vec3(1.0f);
                AddLight(data.Name.empty() ? node.Name : data.Name, light, lightTransform);
            });
        }
        return *Find(modelId);
    }

    void Remove(uint32_t id)
    {
        std::erase_if(Objects, [id](const UniquePtr<SceneObject>& o) { return o->Id == id; });
    }

    SceneObject* Find(uint32_t id)
    {
        for (auto& object : Objects)
            if (object->Id == id) return object.get();
        return nullptr;
    }

    const std::vector<UniquePtr<SceneObject>>& GetObjects() const { return Objects; }

    void Gather(std::vector<RenderObject>& outObjects, std::vector<RenderLight>& outLights) const
    {
        outObjects.clear();
        outLights.clear();
        for (const auto& object : Objects)
        {
            if (object->Model)
                outObjects.push_back({ object->Model.get(), object->Transform.ToMatrix() });
            if (object->Light)
            {
                const LightComponent& c = *object->Light;
                RenderLight light;
                light.Type = c.Type;
                light.Position = object->Transform.Position;
                light.Direction = object->GetLightDirection();
                light.Color = c.Color;
                light.Intensity = c.Intensity;
                light.Range = c.Range;
                light.InnerConeAngle = c.InnerConeAngle;
                light.OuterConeAngle = c.OuterConeAngle;
                light.bCastShadows = c.bCastShadows;
                outLights.push_back(light);
            }
        }
    }

    // Closest model hit by the ray (world space, direction normalized). Lights have no geometry.
    RayHit RayCast(const glm::vec3& origin, const glm::vec3& direction) const
    {
        RayHit best;
        for (const auto& object : Objects)
        {
            if (!object->Model) continue;
            const AssetDocument& doc = *object->Model->Document;
            const SceneData* scene = doc.GetDefaultScene();
            if (!scene) continue;

            const glm::mat4 root = object->Transform.ToMatrix();
            doc.ForEachNode(*scene, [&](const NodeData& node, const glm::mat4& nodeWorld)
            {
                if (node.MeshIndex < 0) return;
                const glm::mat4 world = root * nodeWorld;
                const float distance = SceneRayCast::Mesh(doc.Meshes[node.MeshIndex], world, origin, direction);
                if (distance < best.Distance)
                {
                    best.Distance = distance;
                    best.Object = object.get();
                }
            });
        }
        return best;
    }

private:
    SceneObject& Add(const std::string& name, const Transform& transform)
    {
        auto object = MakeUnique<SceneObject>();
        object->Id = NextId++;
        object->Name = name;
        object->Transform = transform;
        Objects.push_back(std::move(object));
        return *Objects.back();
    }
};
