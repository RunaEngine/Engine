#include "Runtime/RHI/RHI.hpp"
#include "Runtime/Asset/GltfSerializer.hpp"
#include "Runtime/Renderer/ModelRenderer.hpp"
#include <glm/gtc/matrix_transform.hpp>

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

    // Model loaded from glTF; it has no material, so give it one before creating the GPU model.
    auto cubeAsset = MakeShared<AssetDocument>();
    if (!GltfSerializer::Load(GetBaseDir() / "Resources/Cube/cube.glb", *cubeAsset))
        return -1;
    MaterialData cubeMaterial;
    cubeMaterial.Name = "Red Plastic";
    cubeMaterial.BaseColorFactor = glm::vec4(0.8f, 0.1f, 0.08f, 1.0f);
    cubeMaterial.MetallicFactor = 0.0f;
    cubeMaterial.RoughnessFactor = 0.35f;
    cubeAsset->Materials.push_back(std::move(cubeMaterial));
    for (MeshData& mesh : cubeAsset->Meshes)
        for (SubMesh& sub : mesh.SubMeshes)
            sub.MaterialIndex = 0;

    SharedPtr<RenderModel> cube = renderer->CreateModel(cubeAsset);
    if (!cube)
        return -1;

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
        ImGui::Begin("Visualizador da Scene");
        ImGui::Text("FPS: %.2f", ImGui::GetIO().Framerate);
        ImGui::End();
    };
    rhi->OnRender = [&](nri::CommandBuffer* cmdBuf)
    {
        // The cube spins: its world matrix is sent per draw, not baked into the vertices.
        const float seconds = (float)SDL_GetTicks() / 1000.0f;
        cube->Transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 4.0f, -6.0f)) *
            glm::rotate(glm::mat4(1.0f), seconds * 0.6f, glm::normalize(glm::vec3(0.3f, 1.0f, 0.1f))) *
            glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));

        renderer->Draw(cmdBuf, *floor);
        renderer->Draw(cmdBuf, *cube);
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
