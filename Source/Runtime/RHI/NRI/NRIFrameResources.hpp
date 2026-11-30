#pragma once

// Per-frame data shared by every material (descriptor set 1 / space1 in the shaders):
//   b0 camera, b1 lights, t2 shadow map, s3 shadow comparison sampler.
// Like the camera buffer, the light buffer is a single host-visible buffer rewritten every frame.

#include "Engine/Core/Object.hpp"
#include "Runtime/RHI/NRI/NRIBuffer.hpp"
#include "Runtime/RHI/NRI/NRICamera.hpp"
#include "Runtime/RHI/NRI/NRIShadowMap.hpp"
#include "Runtime/RHI/Utils.hpp"
#include <glm/glm.hpp>
#include <cstring>

inline constexpr uint32_t MAX_LIGHTS = 16;

enum : uint32_t
{
    GPU_LIGHT_DIRECTIONAL = 0,
    GPU_LIGHT_POINT = 1,
    GPU_LIGHT_SPOT = 2,
};

// Must match Light in Standard.slang.
struct NRILight
{
    glm::vec4 PositionRange = glm::vec4(0.0f);
    glm::vec4 DirectionType = glm::vec4(0.0f, -1.0f, 0.0f, 0.0f);
    glm::vec4 ColorIntensity = glm::vec4(1.0f);
    glm::vec4 SpotShadow = glm::vec4(0.0f);
};
static_assert(sizeof(NRILight) == 64);

// Must match LightData in Standard.slang.
struct NRILightBufferData
{
    glm::vec4 AmbientColor = glm::vec4(0.0f);
    uint32_t Info[4] = {};                       // x light count, y shadows enabled
    glm::mat4 ShadowViewProj = glm::mat4(1.0f);
    glm::vec4 ShadowParams = glm::vec4(0.0f);
    NRILight Lights[MAX_LIGHTS];
};

class NRIFrameResources : public Object
{
private:
    nri::CoreInterface& ICore;
    nri::Device* Device = nullptr;
    NRIBuffer LightBuffer;
    void* LightMemory = nullptr;

public:
    SharedPtr<NRICamera> Camera;
    NRIShadowMap ShadowMap;
    nri::Descriptor* LightView = nullptr;

    NRIFrameResources(nri::CoreInterface& core, nri::HelperInterface& helper, nri::Device* device)
        : ICore(core), Device(device), LightBuffer(core, device), ShadowMap(core, helper, device) {}

    ~NRIFrameResources() override { Deinit(); }

    bool Init(SharedPtr<NRICamera> camera, uint32_t shadowMapSize)
    {
        Deinit();
        Camera = camera;

        const uint64_t size = NRIUtils::GetAlignedSize(sizeof(NRILightBufferData), 256);
        if (!LightBuffer.Init(size, nri::BufferUsageBits::CONSTANT, nri::MemoryLocation::HOST_UPLOAD))
            return false;
        LightMemory = LightBuffer.Map(0, size);
        if (!LightMemory)
            return false;
        std::memset(LightMemory, 0, size);

        nri::BufferViewDesc view = {};
        view.buffer = LightBuffer.Get();
        view.type = nri::BufferView::CONSTANT_BUFFER;
        view.size = size;
        if (ICore.CreateBufferView(view, LightView) != nri::Result::SUCCESS)
            return false;

        return ShadowMap.Init(shadowMapSize);
    }

    void Deinit()
    {
        ShadowMap.Deinit();
        if (LightView) { ICore.DestroyDescriptor(LightView); LightView = nullptr; }
        if (LightMemory) { LightBuffer.Unmap(); LightMemory = nullptr; }
        LightBuffer.Deinit();
        Camera = nullptr;
    }

    void UpdateLights(const NRILightBufferData& data)
    {
        if (LightMemory) std::memcpy(LightMemory, &data, sizeof(data));
    }
};
