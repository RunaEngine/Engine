#pragma once

// Transcodes KTX2 (Basis Universal ETC1S / UASTC) images into GPU-ready mip levels.
// Runtime side of the texture pipeline: links basisu_transcoder, never the encoder.

#include <transcoder/basisu_transcoder.h>
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

enum class ETexturePixelFormat : uint8_t
{
    RGBA8 = 0,  // 4 bytes per pixel, raster order
    BC7,        // 16 bytes per 4x4 block
};

struct TextureMip
{
    uint32_t Width = 0;         // texels (not rounded to blocks)
    uint32_t Height = 0;
    uint32_t RowPitch = 0;      // bytes per row of pixels (RGBA8) or of blocks (BC7)
    uint32_t SlicePitch = 0;
    std::vector<uint8_t> Data;
};

struct DecodedTexture
{
    ETexturePixelFormat Format = ETexturePixelFormat::RGBA8;
    uint32_t Width = 0;
    uint32_t Height = 0;
    bool bSrgb = false;         // KTX2 transfer function; informative (shaders decode sRGB themselves)
    std::vector<TextureMip> Mips;
};

class Ktx2Decoder
{
public:
    static bool IsKtx2(const uint8_t* data, size_t size)
    {
        static const uint8_t magic[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n' };
        return size >= sizeof(magic) && std::equal(magic, magic + sizeof(magic), data);
    }

    // allowBC7: the device can sample BC7; otherwise the texture is transcoded to RGBA8.
    static bool Decode(const uint8_t* data, size_t size, bool allowBC7, DecodedTexture& out, std::string& error)
    {
        out = DecodedTexture();
        static std::once_flag initFlag;
        std::call_once(initFlag, [] { basist::basisu_transcoder_init(); });

        if (!IsKtx2(data, size))
        {
            error = "not a KTX2 file";
            return false;
        }

        basist::ktx2_transcoder transcoder;
        if (!transcoder.init(data, (uint32_t)size))
        {
            error = "invalid KTX2 file";
            return false;
        }
        if (!transcoder.is_etc1s() && !transcoder.is_uastc())
        {
            error = "unsupported Basis format (only ETC1S and UASTC LDR 4x4)";
            return false;
        }
        if (transcoder.get_layers() > 1 || transcoder.get_faces() > 1)
        {
            error = "texture arrays and cube maps are not supported";
            return false;
        }
        if (!transcoder.start_transcoding())
        {
            error = "failed to start transcoding";
            return false;
        }

        out.Format = allowBC7 ? ETexturePixelFormat::BC7 : ETexturePixelFormat::RGBA8;
        out.Width = transcoder.get_width();
        out.Height = transcoder.get_height();
        out.bSrgb = transcoder.is_srgb();

        const uint32_t levels = std::max(1u, transcoder.get_levels());
        out.Mips.resize(levels);
        for (uint32_t level = 0; level < levels; ++level)
        {
            basist::ktx2_image_level_info info;
            if (!transcoder.get_image_level_info(info, level, 0, 0))
            {
                error = "missing mip level " + std::to_string(level);
                return false;
            }

            TextureMip& mip = out.Mips[level];
            mip.Width = info.m_orig_width;
            mip.Height = info.m_orig_height;

            bool ok;
            if (out.Format == ETexturePixelFormat::BC7)
            {
                mip.RowPitch = info.m_num_blocks_x * 16;
                mip.SlicePitch = mip.RowPitch * info.m_num_blocks_y;
                mip.Data.resize(mip.SlicePitch);
                ok = transcoder.transcode_image_level(level, 0, 0, mip.Data.data(), info.m_total_blocks,
                    basist::transcoder_texture_format::cTFBC7_RGBA);
            }
            else
            {
                mip.RowPitch = mip.Width * 4;
                mip.SlicePitch = mip.RowPitch * mip.Height;
                mip.Data.resize(mip.SlicePitch);
                ok = transcoder.transcode_image_level(level, 0, 0, mip.Data.data(), mip.Width * mip.Height,
                    basist::transcoder_texture_format::cTFRGBA32, 0, mip.Width, mip.Height);
            }
            if (!ok)
            {
                error = "failed to transcode mip level " + std::to_string(level);
                return false;
            }
        }
        return true;
    }
};
