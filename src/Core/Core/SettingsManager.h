#pragma once

#include <string>
#include <map>
#include <unordered_map>

class SettingsManager
{
private:
    static std::unordered_map<std::string, std::string> SettingsCache;
    // Values for this run only (SetRunSetting): read first, never saved
    static std::unordered_map<std::string, std::string> RunOverrides;
    static std::string SettingsFileName;
    static std::string OtherFolder;

    static std::string ModifyValue(const std::string& Key, const std::string& Value);
    static std::string UnModifyValue(const std::string& Key, const std::string& Value);

public:

    // Before LoadSettings: the settings file is read and saved in Dir instead of beside the exe (ui-test: the
    // user's own is neither read nor written)
    static void UseFolder(const std::string& Dir) { OtherFolder = Dir; }
    static void LoadSettings(const std::string& SettingsName, const std::map<std::string, std::string>& Defaults);
    // Same, but when <SettingsName>.json is missing and <LegacyName>.json exists beside the exe,
    // reads the old file (left in place) and writes <SettingsName>.json from then on
    static void LoadSettings(const std::string& SettingsName, const std::string& LegacyName,
                             const std::map<std::string, std::string>& Defaults);
    // Saves the settings file to the disk, must have loaded first
    static void SaveSettings();

    // A default that changed: the saved settings named <Prefix>...<Suffix> whose value is Value are
    // forgotten, once per settings file (Marker, saved with them), so they take the new default; the
    // same value chosen later stays. After LoadSettings.
    static void ForgetOnce(const std::string& Marker, const std::string& Prefix, const std::string& Suffix,
                           const std::string& Value);

    static std::string GetSetting(const std::string& Key, const std::string& Default = "");
    static void SetSetting(const std::string& Key, const std::string& Value);
    // A setting the user chose when asked (the GUI's dialog, or an MCP client's question): as
    // SetSetting, and also in a run that saves nothing else (GRAYWOLF_SETTINGS_READONLY): there
    // only Key is written, into the file as it is now (what another GrayWolf saved stays)
    static void SetChosenSetting(const std::string& Key, const std::string& Value);
    // Key as the settings file holds it now (another GrayWolf may have saved it since this run
    // read it), this run's copy updated; a run setting first, as GetSetting
    static std::string SavedSetting(const std::string& Key, const std::string& Default = "");
    // A number setting: Default when unset, else its value held to [Lo, Hi]
    static float GetSettingFloat(const std::string& Key, float Default, float Lo, float Hi);
    // Every setting as GetSetting would read it now, run settings over the saved ones, by key
    static std::map<std::string, std::string> Snapshot();
    // Sets a setting for this run only (a command line flag): read before the saved value, never
    // written to the settings file; a later SetSetting of the key replaces it
    static void SetRunSetting(const std::string& Key, const std::string& Value);
    // The saved value read again (a run setting set for one piece of work)
    static void ClearRunSetting(const std::string& Key);
};