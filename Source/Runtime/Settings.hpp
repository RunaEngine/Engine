#pragma once

#include "Engine/Core/Object.hpp"
#include "Runtime/Core/Config/Config.hpp"
#include "Runtime/RHI/Utils.hpp"
#include <algorithm>
#include <set>

class RHI;

enum EVSyncMode : uint8_t
{
    VSYNC_OFF = 0,
    VSYNC_ON = 1,
    VSYNC_DOUBLE_BUFFERED = 2,
    VSYNC_TRIPLE_BUFFERED = 3
};

enum EMSAACount : uint8_t
{
	MSAA_DISABLED = 0,
	MSAA_2X = 2,
    MSAA_4X = 4,
    MSAA_8X = 8
};

enum EAnisotropic : uint8_t
{
    ANISOTROPIC_DISABLED = 1,
    ANISOTROPIC_2X = 2,
    ANISOTROPIC_4X = 4,
    ANISOTROPIC_8X = 8,
    ANISOTROPIC_16X = 16,
};

class GameUserSettings : public Object
{
private:
    uint16_t FramerateLimit = 0;

    friend class RHI;
public:
    EVSyncMode VSyncMode = VSYNC_OFF;
    EAnisotropic Anisotropic = ANISOTROPIC_DISABLED;
	EMSAACount MSAACount = MSAA_DISABLED;

    GameUserSettings() = default;

    void SetFramerateLimit(uint16_t value)
    {
        if (value == 0)
        {
            FramerateLimit = 0;
            return;
        }

        FramerateLimit = (uint16_t)std::clamp((int)value, 5, 300);
    }

    uint16_t GetFramerateLimit() const
    {
        return FramerateLimit;
    }

    // Reads [Graphics] from the GameUserSettings config (Base -> Default -> User layers).
    void LoadFromConfig()
    {
        const ConfigFile& config = GConfig->Get(ConfigCategory::GameUserSettings);

        int vsync = config.Get<int>("Graphics", "VSyncMode", VSYNC_OFF);
        VSyncMode = (vsync >= VSYNC_OFF && vsync <= VSYNC_TRIPLE_BUFFERED) ? (EVSyncMode)vsync : VSYNC_OFF;

        int msaa = config.Get<int>("Graphics", "MSAA", MSAA_DISABLED);
        MSAACount = (msaa == MSAA_2X || msaa == MSAA_4X || msaa == MSAA_8X) ? (EMSAACount)msaa : MSAA_DISABLED;

        int aniso = config.Get<int>("Graphics", "Anisotropic", ANISOTROPIC_DISABLED);
        Anisotropic = (aniso == ANISOTROPIC_2X || aniso == ANISOTROPIC_4X || aniso == ANISOTROPIC_8X || aniso == ANISOTROPIC_16X)
            ? (EAnisotropic)aniso : ANISOTROPIC_DISABLED;

        SetFramerateLimit((uint16_t)std::clamp(config.Get<int>("Graphics", "FramerateLimit", 0), 0, 300));
    }

    // Writes the current values to the user layer and saves it (only values that differ from the defaults are kept).
    bool SaveToConfig()
    {
        ConfigFile& config = GConfig->Get(ConfigCategory::GameUserSettings);
        config.Set<int>("Graphics", "VSyncMode", (int)VSyncMode);
        config.Set<int>("Graphics", "MSAA", (int)MSAACount);
        config.Set<int>("Graphics", "Anisotropic", (int)Anisotropic);
        config.Set<int>("Graphics", "FramerateLimit", (int)FramerateLimit);
        return config.Save();
    }


};

inline SharedPtr<GameUserSettings> GUserSettings = MakeShared<GameUserSettings>();