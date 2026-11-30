#include "Runtime/RHI/RHI.hpp"
#include "Runtime/Asset/GltfSerializer.hpp"
#include "Runtime/Renderer/ModelRenderer.hpp"
#include "Runtime/Scene/Scene.hpp"
#include "Editor/SceneEditor.hpp"
#include <glm/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/quaternion.hpp>

// 200x200 floor with the UV checker repeated 100 times, built in code as an asset document.
static SharedPtr<AssetDocument> CreateFloorDocument()
{
    auto doc = MakeShared<AssetDocument>();
    doc->SourceDirectory = GetBaseDir() / "Resources";

    MeshData mesh;
    mesh.Name = "Floor";
    mesh.Vertices = {
        { { -100.0f, 0.0f, 100.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 100.0f } },
        { { 100.0f, 0.0f, 100.0f }, { 0.0f, 1.0f, 0.0f }, { 100.0f, 100.0f } },
        { { -100.0f, 0.0f, -100.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f } },
        { { 100.0f, 0.0f, -100.0f }, { 0.0f, 1.0f, 0.0f }, { 100.0f, 0.0f } },
    };
    mesh.Indices = { 0, 1, 2, 2, 1, 3 };
    mesh.SubMeshes.push_back({ 0, 6, 0, {} });
    doc->Meshes.push_back(std::move(mesh));

    doc->Images.push_back({ "UVCheck", "Textures/UVCheck.png", "image/png", {}, {} });
    doc->Textures.push_back({ "UVCheck", 0, -1, {} });

    MaterialData material;
    material.Name = "Floor";
    material.BaseColorTexture.TextureIndex = 0;
    material.MetallicFactor = 0.0f;
    material.RoughnessFactor = 0.9f;
    doc->Materials.push_back(std::move(material));

    NodeData node;
    node.Name = "Floor";
    node.MeshIndex = 0;
    doc->Nodes.push_back(std::move(node));
    doc->Scenes.push_back({ "Floor", { 0 }, {} });
    doc->DefaultScene = 0;
    return doc;
}

// cube.glb with a single material assigned to every submesh.
static SharedPtr<AssetDocument> LoadCube(const MaterialData& material)
{
    auto doc = MakeShared<AssetDocument>();
    if (!GltfSerializer::Load(GetBaseDir() / "Resources/Cube/cube.glb", *doc))
        return nullptr;
    doc->Materials.push_back(material);
    for (MeshData& mesh : doc->Meshes)
        for (SubMesh& sub : mesh.SubMeshes)
            sub.MaterialIndex = 0;
    return doc;
}

static MaterialData MakeMaterial(const char* name, const glm::vec4& color, float metallic, float roughness)
{
    MaterialData material;
    material.Name = name;
    material.BaseColorFactor = color;
    material.MetallicFactor = metallic;
    material.RoughnessFactor = roughness;
    return material;
}

static Transform MakeTransform(const glm::vec3& position, const glm::vec3& scale = glm::vec3(1.0f))
{
    Transform transform;
    transform.Position = position;
    transform.Scale = scale;
    return transform;
}

// Rotation that makes a light (which shines along local -Z) travel along `direction`.
static Transform MakeLightTransform(const glm::vec3& position, const glm::vec3& direction)
{
    Transform transform;
    transform.Position = position;
    transform.Rotation = glm::rotation(glm::vec3(0.0f, 0.0f, -1.0f), glm::normalize(direction));
    return transform;
}

int main(int argc, char** argv)
{
    GConfig->Init("Sandbox");
    GUserSettings->LoadFromConfig();

    const ConfigFile& engineConfig = GConfig->Get(ConfigCategory::Engine);
    std::string apiName = engineConfig.Get<std::string>("Rendering", "GraphicsAPI", "Auto");
    nri::GraphicsAPI graphicsAPI = nri::GraphicsAPI::NONE;
    if (apiName == "Vulkan") graphicsAPI = nri::GraphicsAPI::VK;
    else if (apiName == "D3D12") graphicsAPI = nri::GraphicsAPI::D3D12;
    else if (apiName != "Auto") Logs::Error("Config: unknown Rendering.GraphicsAPI '%s', using Auto", apiName.c_str());

    auto rhi = MakeUnique<RHI>();
    if (!rhi->Init(graphicsAPI,
            engineConfig.Get<bool>("Rendering", "ImGui", true),
            engineConfig.Get<bool>("Rendering", "Validation", false)))
        return -1;

    auto renderer = MakeUnique<ModelRenderer>(*rhi);
    if (!renderer->Init())
        return -1;

    // Floor cooked at build time (Contents/SourceAssets/Floor.gltf -> KTX2 textures); built in code if missing.
    SharedPtr<RenderModel> floor;
    auto floorAsset = MakeShared<AssetDocument>();
    if (GltfSerializer::Load(GetBaseDir() / "Resources/Cooked/Floor.glb", *floorAsset))
        floor = renderer->CreateModel(floorAsset);
    else
        floor = renderer->CreateModel(CreateFloorDocument());
    if (!floor)
        return -1;

    Scene scene;
    scene.AddDocument("Chao", floor);

    struct CubeSpec { const char* Name; MaterialData Material; glm::vec3 Position; glm::vec3 Scale; };
    const CubeSpec cubes[] = {
        { "Cubo vermelho", MakeMaterial("Red Plastic", glm::vec4(0.8f, 0.1f, 0.08f, 1.0f), 0.0f, 0.35f), glm::vec3(0.0f, 1.0f, -6.0f), glm::vec3(2.0f) },
        { "Cubo metalico", MakeMaterial("Gold", glm::vec4(1.0f, 0.78f, 0.34f, 1.0f), 1.0f, 0.3f), glm::vec3(-3.5f, 0.75f, -8.0f), glm::vec3(1.5f) },
        { "Pilar", MakeMaterial("Concrete", glm::vec4(0.6f, 0.6f, 0.62f, 1.0f), 0.0f, 0.9f), glm::vec3(3.5f, 2.5f, -9.0f), glm::vec3(1.0f, 5.0f, 1.0f) },
    };
    for (const CubeSpec& spec : cubes)
    {
        SharedPtr<AssetDocument> doc = LoadCube(spec.Material);
        SharedPtr<RenderModel> model = doc ? renderer->CreateModel(doc) : nullptr;
        if (!model)
            return -1;
        scene.AddDocument(spec.Name, model, MakeTransform(spec.Position, spec.Scale));
    }

    LightComponent sun;
    sun.Type = ELightType::Directional;
    sun.Color = glm::vec3(1.0f, 0.95f, 0.85f);
    sun.Intensity = 3.0f;
    scene.AddLight("Sol", sun, MakeLightTransform(glm::vec3(0.0f, 8.0f, -4.0f), glm::vec3(-0.5f, -1.0f, -0.35f)));

    LightComponent lamp;
    lamp.Type = ELightType::Point;
    lamp.Color = glm::vec3(1.0f, 0.55f, 0.2f);
    lamp.Intensity = 15.0f;
    lamp.Range = 12.0f;
    scene.AddLight("Lampada", lamp, MakeTransform(glm::vec3(-2.0f, 2.0f, -4.5f)));

    LightComponent spot;
    spot.Type = ELightType::Spot;
    spot.Color = glm::vec3(0.4f, 0.6f, 1.0f);
    spot.Intensity = 120.0f;
    spot.Range = 20.0f;
    spot.InnerConeAngle = glm::radians(18.0f);
    spot.OuterConeAngle = glm::radians(28.0f);
    scene.AddLight("Holofote", spot, MakeLightTransform(glm::vec3(3.5f, 7.0f, -5.0f), glm::vec3(0.0f, -1.0f, -0.4f)));

    SceneEditor editor(scene, *renderer);

    rhi->GCamera->Position = glm::vec3(0.0f, 5.0f, 0.0f);

    bool shouldClose = false;
    GEvent->OnEvent = [&](SDL_Event& e)
    {
        switch (e.type)
        {
        case SDL_EVENT_QUIT:
            shouldClose = true;
            return;
        default:
            break;
        }
        rhi->UpdateSurface(e);
        GInput->UpdateEvent(e);
        rhi->GCamera->Inputs(e);
    };
    rhi->OnGraphicsSettingsChanged = [&]()
    {
        renderer->OnGraphicsSettingsChanged();
    };
    rhi->OnUploadBarrier = [&](nri::CommandBuffer* cmdBuf)
    {
        renderer->RecordUploadBarriers(cmdBuf);
    };
    rhi->OnBarrier = [&](nri::CommandBuffer* cmdBuf)
    {
        renderer->RecordBarriers(cmdBuf);
    };
    rhi->OnImgui = [&](nri::CommandBuffer* cmdBuf)
    {
        editor.Draw(*rhi->GCamera);
    };
    std::vector<RenderObject> renderObjects;
    std::vector<RenderLight> renderLights;
    rhi->OnPreRender = [&](nri::CommandBuffer* cmdBuf)
    {
        scene.Gather(renderObjects, renderLights);
        renderer->BeginFrame(renderObjects, renderLights);
        renderer->RecordShadowPass(cmdBuf);
    };
    rhi->OnRender = [&](nri::CommandBuffer* cmdBuf)
    {
        renderer->RecordMainPass(cmdBuf);
    };
    while (!shouldClose)
    {
        rhi->Pool();
    }

    rhi->WaitIdle();

    GUserSettings->SaveToConfig();
    GConfig->SaveAll();

    return 0;
}
