#pragma once

// Layered TOML configuration, in the style of Unreal's .ini hierarchy.
//
// Each category (e.g. "Engine", "GameUserSettings") is built from up to three layers,
// each overriding the previous one:
//   1. Base    <exe>/Config/Base<Category>.toml     engine defaults (read-only)
//   2. Default <exe>/Config/Default<Category>.toml  project overrides (read-only)
//   3. User    <PrefPath>/Config/<Category>.toml    written at runtime by Set()/Save()
//
// Only values that differ from layers 1+2 are kept in the user layer, so a saved
// user file holds just the player's overrides.

#include "Engine/Core/Object.hpp"
#include "Runtime/Utils/Logs.hpp"
#include "Runtime/Utils/System.hpp"
#include <toml++/toml.hpp>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>

class ConfigFile : public Object
{
private:
    std::string Category;
    std::filesystem::path UserPath;
    toml::table LowerLayers;   // Base + Default merged
    toml::table UserLayer;     // overrides only
    toml::table Merged;        // LowerLayers + UserLayer
    bool bIsDirty = false;

public:
    ConfigFile() = default;

    bool Init(std::string_view category, const std::filesystem::path& configDir, const std::filesystem::path& userConfigDir)
    {
        Category = category;
        LowerLayers = {};
        UserLayer = {};
        bIsDirty = false;

        const std::filesystem::path basePath = configDir / ("Base" + Category + ".toml");
        const std::filesystem::path defaultPath = configDir / ("Default" + Category + ".toml");
        UserPath = userConfigDir.empty() ? std::filesystem::path() : userConfigDir / (Category + ".toml");

        if (!LoadLayer(basePath, LowerLayers))
            Logs::Error("Config: base layer missing for '%s' (%s)", Category.c_str(), basePath.string().c_str());
        LoadLayer(defaultPath, LowerLayers);
        if (!UserPath.empty())
            LoadLayer(UserPath, UserLayer);

        Rebuild();
        return true;
    }

    template <typename T>
    T Get(std::string_view section, std::string_view key, T defaultValue) const
    {
        return Merged[section][key].value<T>().value_or(defaultValue);
    }

    template <typename T>
    std::optional<T> Find(std::string_view section, std::string_view key) const
    {
        return Merged[section][key].value<T>();
    }

    // Writes to the user layer. A value equal to the lower layers removes the override.
    template <typename T>
    void Set(std::string_view section, std::string_view key, const T& value)
    {
        std::optional<T> lower = LowerLayers[section][key].value<T>();
        toml::table* userSection = UserLayer[section].as_table();

        if (lower && *lower == value)
        {
            if (userSection && userSection->erase(key))
            {
                if (userSection->empty()) UserLayer.erase(section);
                bIsDirty = true;
            }
        }
        else
        {
            if (!userSection)
                userSection = UserLayer.insert_or_assign(section, toml::table{}).first->second.as_table();

            std::optional<T> current = (*userSection)[key].value<T>();
            if (!current || *current != value)
            {
                userSection->insert_or_assign(key, value);
                bIsDirty = true;
            }
        }

        if (bIsDirty) Rebuild();
    }

    bool Save()
    {
        if (!bIsDirty || UserPath.empty()) return true;

        std::error_code ec;
        std::filesystem::create_directories(UserPath.parent_path(), ec);

        if (UserLayer.empty())
        {
            std::filesystem::remove(UserPath, ec);
            bIsDirty = false;
            return true;
        }

        std::ofstream file(UserPath, std::ios::trunc);
        if (!file)
        {
            Logs::Error("Config: failed to write %s", UserPath.string().c_str());
            return false;
        }
        file << UserLayer << '\n';
        bIsDirty = false;
        return true;
    }

    const std::string& GetCategory() const { return Category; }
    const toml::table& GetTable() const { return Merged; }

private:
    static bool LoadLayer(const std::filesystem::path& path, toml::table& target)
    {
        if (!std::filesystem::exists(path)) return false;

#if TOML_EXCEPTIONS
        try
        {
            toml::table table = toml::parse_file(path.string());
            MergeInto(target, table);
            return true;
        }
        catch (const toml::parse_error& err)
        {
            LogParseError(path, err);
            return false;
        }
#else
        toml::parse_result result = toml::parse_file(path.string());
        if (!result)
        {
            LogParseError(path, result.error());
            return false;
        }
        MergeInto(target, result.table());
        return true;
#endif
    }

    static void LogParseError(const std::filesystem::path& path, const toml::parse_error& err)
    {
        Logs::Error("Config: %s:%u:%u: %.*s", path.string().c_str(),
            (unsigned)err.source().begin.line, (unsigned)err.source().begin.column,
            (int)err.description().size(), err.description().data());
    }

    static void MergeInto(toml::table& dst, const toml::table& src)
    {
        for (const auto& [key, node] : src)
        {
            const toml::table* srcTable = node.as_table();
            toml::table* dstTable = dst[key].as_table();
            if (srcTable && dstTable)
                MergeInto(*dstTable, *srcTable);
            else
                dst.insert_or_assign(key, node);
        }
    }

    void Rebuild()
    {
        Merged = LowerLayers;
        MergeInto(Merged, UserLayer);
    }
};

class ConfigSystem : public Object
{
private:
    std::filesystem::path ConfigDir;
    std::filesystem::path UserConfigDir;
    std::map<std::string, UniquePtr<ConfigFile>, std::less<>> Files;

public:
    // projectName selects the per-user folder (SDL pref path) where user overrides are saved.
    bool Init(const std::string& projectName)
    {
        Files.clear();
        ConfigDir = GetBaseDir() / "Config";

        std::filesystem::path prefPath = GetPrefPath(ENGINE_ORG_NAME, projectName);
        UserConfigDir = prefPath.empty() ? std::filesystem::path() : prefPath / "Config";
        if (UserConfigDir.empty())
            Logs::Error("Config: no writable user directory; settings will not be saved");

        return true;
    }

    // Loads the category on first use.
    ConfigFile& Get(std::string_view category)
    {
        auto it = Files.find(category);
        if (it == Files.end())
        {
            auto file = MakeUnique<ConfigFile>();
            file->Init(category, ConfigDir, UserConfigDir);
            it = Files.emplace(std::string(category), std::move(file)).first;
        }
        return *it->second;
    }

    bool SaveAll()
    {
        bool ok = true;
        for (auto& [name, file] : Files)
            ok &= file->Save();
        return ok;
    }

    const std::filesystem::path& GetUserConfigDir() const { return UserConfigDir; }

private:
    static constexpr const char* ENGINE_ORG_NAME = "Runa";
};

inline UniquePtr<ConfigSystem> GConfig = MakeUnique<ConfigSystem>();

// Well-known categories
namespace ConfigCategory
{
    inline constexpr std::string_view Engine = "Engine";
    inline constexpr std::string_view GameUserSettings = "GameUserSettings";
}
