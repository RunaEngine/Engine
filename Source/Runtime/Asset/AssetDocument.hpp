#pragma once

// CPU-side representation of an engine asset file.
//
// The engine's native asset format is glTF 2.0 (".gltf" text + ".bin", or ".glb" binary).
// Objects, scenes, maps and widgets are all glTF documents; engine-specific data lives in
// the "extras" of each glTF element, under the "runa" key, so the files stay valid glTF and
// any user data in "extras" (e.g. Blender custom properties) is preserved.
//
// This module only depends on Core: no RHI / GPU types here.

#include "Engine/Core/Object.hpp"
#include "Runtime/Core/Json/Json.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Key under "extras" reserved for engine data.
inline constexpr std::string_view ASSET_EXTRAS_KEY = "runa";
// Bumped when the meaning of engine extras changes.
inline constexpr int ASSET_FORMAT_VERSION = 1;

enum class EAssetType : uint8_t
{
    Unknown = 0,
    Model,
    Scene,
    Map,
    Widget,
};

inline std::string_view AssetTypeToString(EAssetType type)
{
    switch (type)
    {
    case EAssetType::Model: return "Model";
    case EAssetType::Scene: return "Scene";
    case EAssetType::Map: return "Map";
    case EAssetType::Widget: return "Widget";
    default: return "Unknown";
    }
}

inline EAssetType AssetTypeFromString(std::string_view name)
{
    if (name == "Model") return EAssetType::Model;
    if (name == "Scene") return EAssetType::Scene;
    if (name == "Map") return EAssetType::Map;
    if (name == "Widget") return EAssetType::Widget;
    return EAssetType::Unknown;
}

struct MeshVertex
{
    glm::vec3 Position = glm::vec3(0.0f);
    glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec2 TexCoord = glm::vec2(0.0f);
};

// One glTF primitive. Indices are absolute into MeshData::Vertices.
struct SubMesh
{
    uint32_t IndexOffset = 0;
    uint32_t IndexCount = 0;
    int32_t MaterialIndex = -1;
    Json Extras;
};

struct MeshData
{
    std::string Name;
    std::vector<MeshVertex> Vertices;
    std::vector<uint32_t> Indices;
    std::vector<SubMesh> SubMeshes;
    Json Extras;
};

// Default shader for materials that do not set "runa.shader".
inline constexpr std::string_view DEFAULT_MATERIAL_SHADER = "Shaders/Standard.slang";

// glTF sampler, using the glTF/OpenGL enum values (0 = undefined, let the engine choose).
struct SamplerData
{
    enum : int
    {
        NEAREST = 9728,
        LINEAR = 9729,
        NEAREST_MIPMAP_NEAREST = 9984,
        LINEAR_MIPMAP_NEAREST = 9985,
        NEAREST_MIPMAP_LINEAR = 9986,
        LINEAR_MIPMAP_LINEAR = 9987,
        CLAMP_TO_EDGE = 33071,
        MIRRORED_REPEAT = 33648,
        REPEAT = 10497,
    };

    std::string Name;
    int MagFilter = 0;
    int MinFilter = 0;
    int WrapS = REPEAT;
    int WrapT = REPEAT;
    Json Extras;
};

// An image is either external (Uri, relative to the asset file) or embedded (Data + MimeType).
struct ImageData
{
    std::string Name;
    std::string Uri;
    std::string MimeType;
    std::vector<uint8_t> Data;
    Json Extras;

    bool IsEmbedded() const { return Uri.empty(); }
};

// ImageIndex is the regular glTF "source" (PNG/JPEG). BasisuImageIndex is the KTX2 image from the
// KHR_texture_basisu extension; when both are set the engine prefers the KTX2 one and the other is the fallback.
struct TextureData
{
    std::string Name;
    int32_t ImageIndex = -1;
    int32_t SamplerIndex = -1;
    Json Extras;
    int32_t BasisuImageIndex = -1;
};

inline constexpr const char* KHR_TEXTURE_BASISU = "KHR_texture_basisu";

struct TextureRef
{
    int32_t TextureIndex = -1;
    uint32_t TexCoord = 0;
    float Scale = 1.0f; // normalTexture.scale / occlusionTexture.strength; unused for other slots

    bool IsSet() const { return TextureIndex >= 0; }
};

enum class EAlphaMode : uint8_t
{
    Opaque = 0,
    Mask,
    Blend,
};

// glTF metallic-roughness material. The engine shader and its custom parameters are stored in
// extras as "runa.shader" / "runa.params" and lifted into Shader / Params on load.
struct MaterialData
{
    std::string Name;
    std::string Shader = std::string(DEFAULT_MATERIAL_SHADER);
    Json Params;

    glm::vec4 BaseColorFactor = glm::vec4(1.0f);
    TextureRef BaseColorTexture;
    float MetallicFactor = 1.0f;
    float RoughnessFactor = 1.0f;
    TextureRef MetallicRoughnessTexture;
    TextureRef NormalTexture;
    TextureRef OcclusionTexture;
    TextureRef EmissiveTexture;
    glm::vec3 EmissiveFactor = glm::vec3(0.0f);
    EAlphaMode AlphaMode = EAlphaMode::Opaque;
    float AlphaCutoff = 0.5f;
    bool DoubleSided = false;

    // Everything in glTF extras except "runa.shader" and "runa.params".
    Json Extras;
};

// KHR_lights_punctual. Lights point down their node's local -Z. Units follow the extension:
// directional intensity in lux, point/spot in candela. Range 0 = infinite.
inline constexpr const char* KHR_LIGHTS_PUNCTUAL = "KHR_lights_punctual";

enum class ELightType : uint8_t
{
    Directional = 0,
    Point,
    Spot,
};

struct LightData
{
    std::string Name;
    ELightType Type = ELightType::Point;
    glm::vec3 Color = glm::vec3(1.0f);
    float Intensity = 1.0f;
    float Range = 0.0f;
    float InnerConeAngle = 0.0f;                // radians, spot only
    float OuterConeAngle = 0.7853981634f;       // pi/4, spot only
    bool bCastShadows = true;                   // engine data: "runa.castShadows" in extras
    Json Extras;                                // without "runa.castShadows"
};

struct NodeData
{
    std::string Name;
    glm::vec3 Translation = glm::vec3(0.0f);
    glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::vec3 Scale = glm::vec3(1.0f);
    int32_t MeshIndex = -1;
    int32_t LightIndex = -1;
    std::vector<uint32_t> Children;
    Json Extras;

    glm::mat4 GetLocalMatrix() const;
};

struct SceneData
{
    std::string Name;
    std::vector<uint32_t> RootNodes;
    Json Extras;
};

class AssetDocument : public Object
{
public:
    EAssetType Type = EAssetType::Model;
    std::vector<MeshData> Meshes;
    std::vector<MaterialData> Materials;
    std::vector<TextureData> Textures;
    std::vector<ImageData> Images;
    std::vector<SamplerData> Samplers;
    std::vector<LightData> Lights;
    std::vector<NodeData> Nodes;
    std::vector<SceneData> Scenes;
    int32_t DefaultScene = -1;

    // glTF "asset.extras". Engine metadata ("runa.type", "runa.version") is written on save.
    Json Extras;

    // Folder the document was loaded from; external image URIs are relative to it. Empty for new documents.
    std::filesystem::path SourceDirectory;

    AssetDocument() = default;

    const SceneData* GetDefaultScene() const
    {
        if (DefaultScene >= 0 && DefaultScene < (int32_t)Scenes.size()) return &Scenes[DefaultScene];
        return Scenes.empty() ? nullptr : &Scenes[0];
    }

    // Calls fn(node, worldMatrix) for every node reachable from the scene, parents before children.
    template <typename Fn>
    void ForEachNode(const SceneData& scene, Fn&& fn) const
    {
        for (uint32_t root : scene.RootNodes)
            VisitNode(root, glm::mat4(1.0f), fn, 0);
    }

    bool Validate(std::string& outError) const;

private:
    template <typename Fn>
    void VisitNode(uint32_t index, const glm::mat4& parentWorld, Fn& fn, uint32_t depth) const
    {
        // Guards against cycles in malformed files.
        if (index >= Nodes.size() || depth > Nodes.size()) return;
        const NodeData& node = Nodes[index];
        glm::mat4 world = parentWorld * node.GetLocalMatrix();
        fn(node, world);
        for (uint32_t child : node.Children)
            VisitNode(child, world, fn, depth + 1);
    }
};

inline glm::mat4 NodeData::GetLocalMatrix() const
{
    glm::mat4 m = glm::mat4_cast(Rotation);
    m[0] *= Scale.x;
    m[1] *= Scale.y;
    m[2] *= Scale.z;
    m[3] = glm::vec4(Translation, 1.0f);
    return m;
}

inline bool AssetDocument::Validate(std::string& outError) const
{
    for (size_t m = 0; m < Meshes.size(); ++m)
    {
        const MeshData& mesh = Meshes[m];
        for (const SubMesh& sub : mesh.SubMeshes)
        {
            if ((uint64_t)sub.IndexOffset + sub.IndexCount > mesh.Indices.size())
            {
                outError = "mesh " + std::to_string(m) + ": submesh index range out of bounds";
                return false;
            }
            if (sub.MaterialIndex >= (int32_t)Materials.size())
            {
                outError = "mesh " + std::to_string(m) + ": invalid material index";
                return false;
            }
        }
        for (uint32_t index : mesh.Indices)
        {
            if (index >= mesh.Vertices.size())
            {
                outError = "mesh " + std::to_string(m) + ": vertex index out of bounds";
                return false;
            }
        }
    }
    auto validTextureRef = [&](const TextureRef& ref) { return ref.TextureIndex < (int32_t)Textures.size(); };
    for (size_t m = 0; m < Materials.size(); ++m)
    {
        const MaterialData& mat = Materials[m];
        if (!validTextureRef(mat.BaseColorTexture) || !validTextureRef(mat.MetallicRoughnessTexture) ||
            !validTextureRef(mat.NormalTexture) || !validTextureRef(mat.OcclusionTexture) || !validTextureRef(mat.EmissiveTexture))
        {
            outError = "material " + std::to_string(m) + ": invalid texture index";
            return false;
        }
    }
    for (size_t t = 0; t < Textures.size(); ++t)
    {
        if (Textures[t].ImageIndex >= (int32_t)Images.size() || Textures[t].SamplerIndex >= (int32_t)Samplers.size() ||
            Textures[t].BasisuImageIndex >= (int32_t)Images.size())
        {
            outError = "texture " + std::to_string(t) + ": invalid image or sampler index";
            return false;
        }
    }
    for (size_t i = 0; i < Images.size(); ++i)
    {
        const ImageData& image = Images[i];
        if (image.IsEmbedded() && (image.Data.empty() || image.MimeType.empty()))
        {
            outError = "image " + std::to_string(i) + ": embedded image needs data and a mime type";
            return false;
        }
    }
    for (size_t n = 0; n < Nodes.size(); ++n)
    {
        const NodeData& node = Nodes[n];
        if (node.MeshIndex >= (int32_t)Meshes.size())
        {
            outError = "node " + std::to_string(n) + ": invalid mesh index";
            return false;
        }
        if (node.LightIndex >= (int32_t)Lights.size())
        {
            outError = "node " + std::to_string(n) + ": invalid light index";
            return false;
        }
        for (uint32_t child : node.Children)
        {
            if (child >= Nodes.size() || child == n)
            {
                outError = "node " + std::to_string(n) + ": invalid child index";
                return false;
            }
        }
    }
    for (size_t s = 0; s < Scenes.size(); ++s)
    {
        for (uint32_t root : Scenes[s].RootNodes)
        {
            if (root >= Nodes.size())
            {
                outError = "scene " + std::to_string(s) + ": invalid root node index";
                return false;
            }
        }
    }
    return true;
}
