#pragma once
#include "Engine/Core/Object.hpp"
#include "Runtime/Utils/Logs.hpp"
#include "Runtime/Settings.hpp"
#include <NRI.h>
#include <Extensions/NRIStreamer.h>
#include <Extensions/NRIHelper.h>
#include <stb_image.h>
#include <stb_image_resize2.h>
#include <filesystem>
#include <vector>

// One level of a pre-built mip chain. Pitches are in bytes; for block formats a row is a row of blocks.
struct NRITextureMip
{
    const void* Data = nullptr;
    uint32_t Width = 0;
    uint32_t Height = 0;
    uint32_t RowPitch = 0;
    uint32_t SlicePitch = 0;
};

class NRITexture : public Object
{
private:
    nri::CoreInterface& ICore;
    nri::StreamerInterface& IStreamer;
    nri::HelperInterface& IHelper;
    nri::Device* Device = nullptr;
    nri::Streamer* Streamer = nullptr;
    nri::StreamerCopyBatch* CopyBatch = nullptr;
    std::vector<nri::Memory*> Memory;
    std::vector<nri::Descriptor*> StorageViews;

    int TexWidth = 0, TexHeight = 0;
    uint32_t MipLevels = 1;
    nri::AddressMode AddrMode = nri::AddressMode::REPEAT;   // U
    nri::AddressMode AddrModeV = nri::AddressMode::REPEAT;
    // Legacy path: mips regenerated on the GPU by NRIMipmap. New textures upload the CPU-built mip chain.
    bool bGpuMipmaps = false;
    nri::Format TexFormat = nri::Format::RGBA8_UNORM;
    nri::Filter FilterMode = nri::Filter::LINEAR;

    bool bIsDirty = false;

public:
    nri::Texture* Texture = nullptr;
    nri::Descriptor* TextureView = nullptr;
    nri::Descriptor* Sampler = nullptr;

    NRITexture(nri::CoreInterface& core, nri::HelperInterface& helper,
        nri::StreamerInterface& istreamer, nri::Streamer* streamer, nri::StreamerCopyBatch* copyBatch, nri::Device* device)
        : ICore(core), IHelper(helper), IStreamer(istreamer), Streamer(streamer), CopyBatch(copyBatch), Device(device)
    {
    }

    ~NRITexture() override { Deinit(); }

    // Loads an image file. generateMipmaps uses the legacy GPU mipmap pass (NRIMipmap).
    bool Init(const std::filesystem::path& filepath,
        nri::AddressMode addressMode = nri::AddressMode::REPEAT,
        nri::Filter filterMode = nri::Filter::LINEAR,
        bool generateMipmaps = false)
    {
        Deinit();

        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load(filepath.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
        if (!pixels)
        {
            Logs::Error("NRITexture: failed to load '%s'", filepath.string().c_str());
            return false;
        }

        bool ok = CreateFromPixels(pixels, width, height, addressMode, addressMode, filterMode, generateMipmaps, generateMipmaps);
        stbi_image_free(pixels);
        return ok;
    }

    // Decodes an encoded image (PNG, JPEG, ...) held in memory, e.g. embedded in a .glb.
    bool InitFromMemory(const uint8_t* data, size_t size,
        nri::AddressMode addressU, nri::AddressMode addressV,
        nri::Filter filterMode, bool generateMipmaps)
    {
        Deinit();

        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(data, (int)size, &width, &height, &channels, STBI_rgb_alpha);
        if (!pixels)
        {
            Logs::Error("NRITexture: failed to decode image from memory (%s)", stbi_failure_reason());
            return false;
        }

        bool ok = CreateFromPixels(pixels, width, height, addressU, addressV, filterMode, generateMipmaps, false);
        stbi_image_free(pixels);
        return ok;
    }

    // Tightly packed RGBA8 pixels.
    bool InitFromPixels(const uint8_t* rgba, int width, int height,
        nri::AddressMode addressU = nri::AddressMode::REPEAT, nri::AddressMode addressV = nri::AddressMode::REPEAT,
        nri::Filter filterMode = nri::Filter::LINEAR, bool generateMipmaps = false)
    {
        Deinit();
        return CreateFromPixels(rgba, width, height, addressU, addressV, filterMode, generateMipmaps, false);
    }

    // Pre-built mip chain in any sampleable format (e.g. BC7 transcoded from KTX2), largest level first.
    bool InitFromMips(nri::Format format, uint32_t width, uint32_t height, const std::vector<NRITextureMip>& mips,
        nri::AddressMode addressU, nri::AddressMode addressV, nri::Filter filterMode)
    {
        Deinit();
        if (mips.empty() || width == 0 || height == 0)
        {
            Logs::Error("NRITexture: no mip data");
            return false;
        }

        TexWidth = (int)width;
        TexHeight = (int)height;
        AddrMode = addressU;
        AddrModeV = addressV;
        FilterMode = filterMode;
        bGpuMipmaps = false;
        TexFormat = format;
        MipLevels = (uint32_t)mips.size();

        if (!CreateTextureAndMemory())
            return false;
        for (uint32_t mip = 0; mip < MipLevels; ++mip)
        {
            const NRITextureMip& m = mips[mip];
            StreamMip(mip, m.Data, m.Width, m.Height, m.RowPitch, m.SlicePitch);
        }
        bIsDirty = true;
        return CreateViewsAndSampler();
    }

private:
    bool CreateFromPixels(const uint8_t* pixels, int width, int height,
        nri::AddressMode addressU, nri::AddressMode addressV, nri::Filter filterMode,
        bool generateMipmaps, bool gpuMipmaps)
    {
        if (!pixels || width <= 0 || height <= 0)
        {
            Logs::Error("NRITexture: invalid pixel data");
            return false;
        }

        TexWidth = width;
        TexHeight = height;
        AddrMode = addressU;
        AddrModeV = addressV;
        FilterMode = filterMode;
        bGpuMipmaps = gpuMipmaps && generateMipmaps;
        MipLevels = generateMipmaps
            ? (uint32_t)(std::floor(std::log2(std::max(TexWidth, TexHeight)))) + 1
            : 1;
        TexFormat = nri::Format::RGBA8_UNORM;

        if (!CreateTextureAndMemory())
            return false;

        // Stream texture data to the GPU
        if (!UploadMips(pixels))
        {
            Deinit();
            return false;
        }

        return CreateViewsAndSampler();
    }

    bool CreateTextureAndMemory()
    {
        // Create texture
        nri::TextureDesc texDesc = {};
        texDesc.type = nri::TextureType::TEXTURE_2D;
        texDesc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
        if (bGpuMipmaps)
            texDesc.usage |= nri::TextureUsageBits::SHADER_RESOURCE_STORAGE;
        texDesc.format = TexFormat;
        texDesc.width = (nri::Dim_t)TexWidth;
        texDesc.height = (nri::Dim_t)TexHeight;
        texDesc.mipNum = (nri::Dim_t)MipLevels;
        texDesc.layerNum = 1;
        texDesc.sampleNum = 1;

        if (ICore.CreateTexture(*Device, texDesc, Texture) != nri::Result::SUCCESS)
        {
            Deinit();
            return false;
        }

		// Allocate memory for the texture and bind it
        nri::ResourceGroupDesc groupDesc = {};
        groupDesc.memoryLocation = nri::MemoryLocation::DEVICE;
        groupDesc.textureNum = 1;
        groupDesc.textures = &Texture;
        Memory.resize(IHelper.CalculateAllocationNumber(*Device, groupDesc), nullptr);
        if (IHelper.AllocateAndBindMemory(*Device, groupDesc, Memory.data()) != nri::Result::SUCCESS)
        {
            Deinit();
            return false;
        }
        return true;
    }

    bool CreateViewsAndSampler()
    {
        // 4. View
        nri::TextureViewDesc viewDesc = {};
        viewDesc.texture = Texture;
        viewDesc.type = nri::TextureView::TEXTURE;
        viewDesc.format = TexFormat;
        viewDesc.mipNum = (nri::Dim_t)MipLevels;
        viewDesc.layerNum = 1;
        if (ICore.CreateTextureView(viewDesc, TextureView) != nri::Result::SUCCESS)
        {
            Deinit();
            return false;
        }

        StorageViews.resize(bGpuMipmaps ? MipLevels : 0, nullptr);
        for (uint32_t mip = 0; mip < StorageViews.size(); mip++)
        {
            nri::TextureViewDesc storageViewDesc = {};
            storageViewDesc.texture = Texture;
            storageViewDesc.type = nri::TextureView::STORAGE_TEXTURE;
            storageViewDesc.format = TexFormat;
            storageViewDesc.mipOffset = mip;
            storageViewDesc.mipNum = 1;
            storageViewDesc.layerNum = 1;

            if (ICore.CreateTextureView(storageViewDesc, StorageViews[mip]) != nri::Result::SUCCESS)
            {
                Deinit();
                return false;
            }
        }

        // 5. Sampler
        if (!CreateSampler())
        {
            Deinit();
            return false;
        }

        return true;
    }

public:
    void UpdateSampler()
    {
        if (Sampler) { ICore.DestroyDescriptor(Sampler); Sampler = nullptr; }
        CreateSampler();
    }

    void Barrier(nri::CommandBuffer* cmdBuffer)
    {
        if (!bIsDirty) return;
        if (bGpuMipmaps && MipLevels > 1) return; // NRIMipmap transitions the texture

        nri::TextureBarrierDesc barrier = {};
        barrier.texture = Texture;
        barrier.mipOffset = 0;
        barrier.mipNum = (nri::Dim_t)MipLevels;
        barrier.layerOffset = 0;
        barrier.layerNum = 1;

        barrier.before = {
            .access = nri::AccessBits::COPY_DESTINATION,
            .layout = nri::Layout::COPY_DESTINATION,
            .stages = nri::StageBits::COPY
        };
        barrier.after = {
            .access = nri::AccessBits::SHADER_RESOURCE,
            .layout = nri::Layout::SHADER_RESOURCE,
            .stages = nri::StageBits::FRAGMENT_SHADER
        };

        nri::BarrierDesc barrierDesc = {};
        barrierDesc.textures = &barrier;
        barrierDesc.textureNum = 1;

        ICore.CmdBarrier(*cmdBuffer, barrierDesc);

        bIsDirty = false;
    }

    void PrepareUploadBarrier(nri::CommandBuffer* cmdBuffer)
    {
        if (!bIsDirty) return;

        nri::TextureBarrierDesc barrier = {};
        barrier.texture = Texture;
        barrier.before = {
            .access = nri::AccessBits::NONE,
            .layout = nri::Layout::UNDEFINED,
            .stages = nri::StageBits::NONE
        };
        barrier.after = {
            .access = nri::AccessBits::COPY_DESTINATION,
            .layout = nri::Layout::COPY_DESTINATION,
            .stages = nri::StageBits::COPY
        };
        barrier.mipNum = (nri::Dim_t)MipLevels;
        barrier.layerNum = 1;

        nri::BarrierDesc barrierDesc = {};
        barrierDesc.textures = &barrier;
        barrierDesc.textureNum = 1;
        ICore.CmdBarrier(*cmdBuffer, barrierDesc);
    }

    void Deinit()
    {
        if (Sampler) { ICore.DestroyDescriptor(Sampler);      Sampler = nullptr; }
        if (TextureView) { ICore.DestroyDescriptor(TextureView);  TextureView = nullptr; }
        for (nri::Descriptor* storageView : StorageViews)
            if (storageView) ICore.DestroyDescriptor(storageView);
        StorageViews.clear();
        if (Texture) { ICore.DestroyTexture(Texture);         Texture = nullptr; }
        for (nri::Memory* m : Memory) if (m) ICore.FreeMemory(m);
        Memory.clear();
        TexWidth = TexHeight = 0;
        MipLevels = 1;
        bIsDirty = false;
        bGpuMipmaps = false;
        TexFormat = nri::Format::RGBA8_UNORM;
    }

    bool IsValid() const { return Texture != nullptr; }
    uint32_t GetWidth() const { return (uint32_t)TexWidth; }
    uint32_t GetHeight() const { return (uint32_t)TexHeight; }
    uint32_t GetMipLevels() const { return MipLevels; }
    nri::Descriptor* GetStorageView(uint32_t mip) const
    {
        return mip < StorageViews.size() ? StorageViews[mip] : nullptr;
    }
    bool IsDirty()
    {
        return bIsDirty;
    }
    bool NeedsMipmapGeneration() const { return bIsDirty && bGpuMipmaps && MipLevels > 1; }
    void ClearDirty() { bIsDirty = false; }

private:
    bool UploadMips(const uint8_t* basePixels)
    {
        int mipW = TexWidth, mipH = TexHeight;
        std::vector<uint8_t> prevMip(basePixels, basePixels + mipW * mipH * 4);

        for (uint32_t mip = 0; mip < MipLevels; mip++)
        {
            std::vector<uint8_t> mipData;
            const void* uploadData = nullptr;

            if (mip == 0)
            {
                uploadData = prevMip.data();
            }
            else
            {
                int newW = std::max(1, mipW / 2);
                int newH = std::max(1, mipH / 2);
                mipData.resize(newW * newH * 4);

                stbir_resize_uint8_linear(
                    prevMip.data(), mipW, mipH, mipW * 4,
                    mipData.data(), newW, newH, newW * 4,
                    STBIR_RGBA);

                mipW = newW;
                mipH = newH;
                prevMip = mipData;
                uploadData = mipData.data();
            }

            StreamMip(mip, uploadData, (uint32_t)mipW, (uint32_t)mipH, (uint32_t)(mipW * 4), (uint32_t)(mipW * mipH * 4));
        }

        bIsDirty = true;

        return true;
    }

    // Queues one mip level into the shared copy batch; the copy runs at the start of the next frame.
    void StreamMip(uint32_t mip, const void* data, uint32_t width, uint32_t height, uint32_t rowPitch, uint32_t slicePitch)
    {
        nri::TextureRegionDesc region = {};
        region.mipOffset = (nri::Dim_t)mip;
        region.layerOffset = 0;
        region.width = (nri::Dim_t)width;
        region.height = (nri::Dim_t)height;
        region.depth = 1;

        nri::StreamTextureDataDesc texStreamDesc = {};
        texStreamDesc.data = data;
        texStreamDesc.dataRowPitch = rowPitch;
        texStreamDesc.dataSlicePitch = slicePitch;
        if (*CopyBatch == 0) *CopyBatch = IStreamer.BeginStreamerCopyBatch(*Streamer);
        texStreamDesc.copyBatch = *CopyBatch;
        texStreamDesc.dstTexture = Texture;
        texStreamDesc.dstRegion = region;

        IStreamer.StreamTextureData(*Streamer, texStreamDesc);
    }

    bool CreateSampler()
    {
        bool useAniso = GUserSettings->Anisotropic != ANISOTROPIC_DISABLED;

        nri::SamplerDesc samplerDesc = {};
        samplerDesc.addressModes = { AddrMode, AddrModeV, AddrMode };
        samplerDesc.filters.min = FilterMode;
        samplerDesc.filters.mag = useAniso ? nri::Filter::LINEAR : FilterMode;
        samplerDesc.filters.mip = useAniso ? nri::Filter::LINEAR : FilterMode;
        samplerDesc.anisotropy = (uint8_t)GUserSettings->Anisotropic;
        samplerDesc.mipMin = 0.0f;
        samplerDesc.mipMax = MipLevels > 1 ? (float)(MipLevels - 1) : 0.0f;

        nri::Result result = ICore.CreateSampler(*Device, samplerDesc, Sampler);
        if (result != nri::Result::SUCCESS)
        {
			Logs::Error("NRITexture: failed to create sampler (result: %d)", (int)result);
			return false;
        }

        return true;
    }
};
