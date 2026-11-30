#include "Runtime/RHI/RHI.hpp"
#include "Runtime/RHI/NRI/NRIShader.hpp"
#include "Runtime/RHI/NRI/NRIVertexBuffer.hpp"
#include "Runtime/RHI/NRI/NRITexture.hpp"
#include "Runtime/RHI/NRI/NRIMaterial.hpp"
#include "Runtime/RHI/NRI/NRIMesh.hpp"
#include <iostream>


int main(int argc, char** argv)
{
    const std::vector<NRIVertex> vertices =
    {
        NRIVertex {.Position = {-100.0f, 0.0f, 100.0f }, .TexCoord = {0.0f, 100.0f} },
        NRIVertex {.Position = { 100.0f, 0.0f, 100.0f }, .TexCoord = {100.0f, 100.0f} },
        NRIVertex {.Position = {-100.0f, 0.0f, -100.0f }, .TexCoord = {0.0f, 0.0f} },
        NRIVertex {.Position = { 100.0f, 0.0f, -100.0f }, .TexCoord = {100.0f, 0.0f} },
    };
    const std::vector<uint32_t> indices =
    {
        0, 1, 2,
        2, 1, 3,
    };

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

    SharedPtr<NRIShader> vertexShader = MakeShared<NRIShader>(rhi->ICore, rhi->Device.Get());
    if (!vertexShader->Init(GetBaseDir().string() + "Resources/Shaders/Default.hlsl", SLANG_STAGE_VERTEX))
        return -1;

    SharedPtr<NRIShader> fragmentShader = MakeShared<NRIShader>(rhi->ICore, rhi->Device.Get());
    if (!fragmentShader->Init(GetBaseDir().string() + "Resources/Shaders/Default.hlsl", SLANG_STAGE_FRAGMENT))
        return -1;

    SharedPtr<NRITexture> texture = MakeShared<NRITexture>(rhi->ICore, rhi->IHelper, rhi->IStreamer, rhi->Streamer, &rhi->StreamerCopyBatch, rhi->Device.Get());
	if (!texture->Init(GetBaseDir().string() + "Resources/Textures/UVCheck.png", nri::AddressMode::REPEAT, nri::Filter::LINEAR, true))
        return -1;

	SharedPtr<NRIMaterial> material = MakeShared<NRIMaterial>(rhi->ICore, rhi->Device.Get(), rhi->SwapChainFormat, rhi->DepthFormat, vertexShader, fragmentShader);
    if (!material->Init(rhi->GCamera, { texture }))
        return -1;

    SharedPtr<NRIVertexBuffer> vertexBuffer = MakeShared<NRIVertexBuffer>(rhi->ICore, rhi->Device.Get());
    if (!vertexBuffer->Init(vertices, indices))
        return -1;

    auto mesh = MakeShared<NRIMesh>(vertexBuffer, material);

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
        mesh->Material->UpdatePipeline();
    };
    rhi->OnBarrier = [&](nri::CommandBuffer* cmdBuf)
    {
        for (auto& texture : mesh->Material->Textures)
        {
            if (texture->NeedsMipmapGeneration())
                rhi->GMipmapPipeline->GenerateMipmaps(cmdBuf, texture);
            else
                texture->Barrier(cmdBuf);
        }
    };
    rhi->OnUploadBarrier = [&](nri::CommandBuffer* cmdBuf)
    {
        for (auto& texture : mesh->Material->Textures)
            texture->PrepareUploadBarrier(cmdBuf);
    };
    rhi->OnImgui = [&](nri::CommandBuffer* cmdBuf)
    {
        ImGui::Begin("Visualizador da Scene");
        ImGui::Text("FPS: %.2f", ImGui::GetIO().Framerate);
        ImGui::End();
    };
    rhi->OnRender = [&](nri::CommandBuffer* cmdBuf)
    {
        mesh->Draw(rhi->ICore, cmdBuf);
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
