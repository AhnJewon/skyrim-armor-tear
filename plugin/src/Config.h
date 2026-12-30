#pragma once

namespace ArmorTear {

struct Settings {
    bool enabled = true;
    bool playerOnly = false;
    bool manifestOnly = false;
    bool enableVolumeShader = true;
    bool repairOnUnequip = false;
    bool globalLock = false;
    bool showNotifications = true;
    bool logPerfStats = false;

    // DXScanCodes: 0x40 = F6 (Lock/Freeze, avoids CS F8), 0x41 = F7 (Instant Repair, avoids QuickLoad F9), 0 = disabled
    std::uint32_t lockHotkey = 0x40;
    std::uint32_t repairHotkey = 0x41;

    float baseDurability = 100.0f;
    float slashMultiplier = 1.35f;
    float bluntMultiplier = 0.75f;
    float magicMultiplier = 1.15f;
    float powerAttackMultiplier = 1.50f;
    float minHitDamage = 2.0f;

    // Phase 3: 3D local volume masking parameters (Skyrim units)
    float baseTearRadius = 4.5f;
    float maxTearRadius = 12.0f;
    float minTearHeightZ = 66.0f;   // Upper thigh / pelvis / groin height (above thigh-high boot zap line)
    float maxTearHeightZ = 106.0f;  // Upper chest / shoulder height
    float edgeDarkenWidth = 2.2f;
    float edgeDarkenStrength = 0.45f;

    // Phase 4: Per-slot tear toggles
    bool tearBody = true;
    bool tearHands = false;
    bool tearFeet = false;
    bool tearHead = false;

    // Phase 4: Material / ArmorType filters & multipliers (keywords first, fallback to Clothing/Light/Heavy)
    bool allowCloth = true;
    bool allowLightArmor = true;
    bool allowHeavyArmor = true;
    float clothMultiplier = 1.40f;
    float lightArmorMultiplier = 1.00f;
    float heavyArmorMultiplier = 0.55f;

    // Phase 1 fallback: Progressive alpha threshold values per tear stage (0..4)
    std::uint8_t stageThresholds[5] = { 128, 152, 180, 208, 236 };
};

class Config {
public:
    static Config& GetSingleton();

    void Load();
    [[nodiscard]] const Settings& GetSettings() const noexcept { return _settings; }
    [[nodiscard]] bool IsPluginInManifest(std::string_view pluginName) const;
    [[nodiscard]] std::size_t GetManifestCount() const noexcept { return _manifestPlugins.size(); }

private:
    Config() = default;
    void LoadIni(const std::filesystem::path& iniPath);
    void LoadManifest(const std::filesystem::path& manifestPath);

    Settings _settings;
    std::unordered_set<std::string> _manifestPlugins;
};

}  // namespace ArmorTear
