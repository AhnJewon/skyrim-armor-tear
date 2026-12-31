#pragma once

#include <optional>
#include <string>
#include <vector>

namespace ArmorTear {

enum class WeaponPatternFamily : std::uint8_t {
    Slash = 0,   // 0..2
    Tear = 1,    // 3..5
    Rip = 2,     // 6..8
    Random = 3   // 0..8
};

struct WeaponRule {
    std::string match;            // Keyword or lowercase name substring
    std::string matchType = "keyword";  // "keyword", "name", or "any"
    WeaponPatternFamily pattern = WeaponPatternFamily::Tear;
    float damageMultiplier = 0.0f;  // <= 0 keeps default weapon-type multiplier
};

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

    // Phase 6: Optional Exposure / OSL Aroused / SexLab Approach soft integration
    bool enableExposure = true;
    std::uint32_t exposureMinStage = 2;  // 1..4
    bool zoneExposureBoost = true;       // Chest/groin/ass tears trigger exposure immediately
    float arousalGainScale = 1.0f;       // 0.0..3.0 multiplier for OSL Aroused pulses
    bool syncSexLabApproach = true;      // Sync proxy keywords & SexLab Approach globals

    // Phase 7: Multi-actor NPC tearing filters & multiplier (used when bPlayerOnly = false)
    bool npcFemaleOnly = true;           // Only tear female NPCs (3BA/CBBE)
    bool npcFollowersOnly = false;       // Restrict NPC tearing to player teammates/followers
    std::uint32_t maxNpcActors = 12;     // 1..15 concurrent torn NPC slots (+1 reserved for player)
    float npcDamageMultiplier = 1.0f;    // 0.2..3.0 tear speed multiplier for NPCs
};

class Config {
public:
    static Config& GetSingleton();

    void Load();
    [[nodiscard]] const Settings& GetSettings() const noexcept { return _settings; }
    [[nodiscard]] bool IsPluginInManifest(std::string_view pluginName) const;
    [[nodiscard]] std::size_t GetManifestCount() const noexcept { return _manifestPlugins.size(); }
    [[nodiscard]] std::optional<WeaponRule> MatchWeaponRule(const RE::TESObjectWEAP* weap) const;
    [[nodiscard]] std::size_t GetWeaponRuleCount() const noexcept { return _weaponRules.size(); }

private:
    Config() = default;
    void LoadIni(const std::filesystem::path& iniPath);
    void LoadManifest(const std::filesystem::path& manifestPath);
    void LoadWeaponRules(const std::filesystem::path& rulesDir);

    Settings _settings;
    std::unordered_set<std::string> _manifestPlugins;
    std::vector<WeaponRule> _weaponRules;
};

}  // namespace ArmorTear
