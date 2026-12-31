#include "Config.h"

#include <SimpleIni.h>
#include <nlohmann/json.hpp>

namespace ArmorTear {

namespace {
std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}
}  // namespace

Config& Config::GetSingleton() {
    static Config instance;
    return instance;
}

void Config::Load() {
    const auto baseDir = std::filesystem::path("Data/SKSE/Plugins");
    LoadIni(baseDir / "SkyrimArmorTear.ini");
    // Overlay MCM Helper user overrides (Data/MCM/Settings/SkyrimArmorTear.ini) if present
    const auto mcmIni = std::filesystem::path("Data/MCM/Settings/SkyrimArmorTear.ini");
    if (std::filesystem::exists(mcmIni)) {
        LoadIni(mcmIni);
    }
    LoadManifest(baseDir / "SkyrimArmorTear" / "armor_tear_manifest.json");
    LoadWeaponRules(baseDir / "SkyrimArmorTear");
}

void Config::LoadIni(const std::filesystem::path& iniPath) {
    CSimpleIniA ini;
    ini.SetUnicode();
    if (ini.LoadFile(iniPath.string().c_str()) < 0) {
        logs::info("INI not found at {}; using default settings.", iniPath.string());
        return;
    }

    _settings.enabled = ini.GetBoolValue("General", "bEnabled", _settings.enabled);
    _settings.playerOnly = ini.GetBoolValue("General", "bPlayerOnly", _settings.playerOnly);
    _settings.manifestOnly = ini.GetBoolValue("General", "bManifestOnly", _settings.manifestOnly);
    _settings.enableVolumeShader = ini.GetBoolValue("General", "bEnableVolumeShader", _settings.enableVolumeShader);
    _settings.repairOnUnequip = ini.GetBoolValue("General", "bRepairOnUnequip", _settings.repairOnUnequip);
    _settings.globalLock = ini.GetBoolValue("General", "bLockAllTears", _settings.globalLock);
    _settings.showNotifications = ini.GetBoolValue("General", "bShowNotifications", _settings.showNotifications);
    _settings.logPerfStats = ini.GetBoolValue("General", "bLogPerfStats", _settings.logPerfStats);

    _settings.lockHotkey = static_cast<std::uint32_t>(ini.GetLongValue("Hotkeys", "iLockHotkey", _settings.lockHotkey));
    _settings.repairHotkey = static_cast<std::uint32_t>(ini.GetLongValue("Hotkeys", "iRepairHotkey", _settings.repairHotkey));

    _settings.baseDurability = static_cast<float>(ini.GetDoubleValue("Durability", "fBaseDurability", _settings.baseDurability));
    _settings.slashMultiplier = static_cast<float>(ini.GetDoubleValue("Durability", "fSlashMultiplier", _settings.slashMultiplier));
    _settings.bluntMultiplier = static_cast<float>(ini.GetDoubleValue("Durability", "fBluntMultiplier", _settings.bluntMultiplier));
    _settings.magicMultiplier = static_cast<float>(ini.GetDoubleValue("Durability", "fMagicMultiplier", _settings.magicMultiplier));
    _settings.powerAttackMultiplier = static_cast<float>(ini.GetDoubleValue("Durability", "fPowerAttackMultiplier", _settings.powerAttackMultiplier));
    _settings.minHitDamage = static_cast<float>(ini.GetDoubleValue("Durability", "fMinHitDamage", _settings.minHitDamage));

    _settings.baseTearRadius = static_cast<float>(ini.GetDoubleValue("VolumeShader", "fBaseTearRadius", _settings.baseTearRadius));
    _settings.maxTearRadius = static_cast<float>(ini.GetDoubleValue("VolumeShader", "fMaxTearRadius", _settings.maxTearRadius));
    _settings.minTearHeightZ = static_cast<float>(ini.GetDoubleValue("VolumeShader", "fMinTearHeightZ", _settings.minTearHeightZ));
    _settings.maxTearHeightZ = static_cast<float>(ini.GetDoubleValue("VolumeShader", "fMaxTearHeightZ", _settings.maxTearHeightZ));
    _settings.edgeDarkenWidth = static_cast<float>(ini.GetDoubleValue("VolumeShader", "fEdgeDarkenWidth", _settings.edgeDarkenWidth));
    _settings.edgeDarkenStrength = static_cast<float>(ini.GetDoubleValue("VolumeShader", "fEdgeDarkenStrength", _settings.edgeDarkenStrength));

    _settings.tearBody = ini.GetBoolValue("Slots", "bTearBody", _settings.tearBody);
    _settings.tearHands = ini.GetBoolValue("Slots", "bTearHands", _settings.tearHands);
    _settings.tearFeet = ini.GetBoolValue("Slots", "bTearFeet", _settings.tearFeet);
    _settings.tearHead = ini.GetBoolValue("Slots", "bTearHead", _settings.tearHead);

    _settings.allowCloth = ini.GetBoolValue("Materials", "bAllowCloth", _settings.allowCloth);
    _settings.allowLightArmor = ini.GetBoolValue("Materials", "bAllowLightArmor", _settings.allowLightArmor);
    _settings.allowHeavyArmor = ini.GetBoolValue("Materials", "bAllowHeavyArmor", _settings.allowHeavyArmor);
    _settings.clothMultiplier = static_cast<float>(ini.GetDoubleValue("Materials", "fClothMultiplier", _settings.clothMultiplier));
    _settings.lightArmorMultiplier = static_cast<float>(ini.GetDoubleValue("Materials", "fLightArmorMultiplier", _settings.lightArmorMultiplier));
    _settings.heavyArmorMultiplier = static_cast<float>(ini.GetDoubleValue("Materials", "fHeavyArmorMultiplier", _settings.heavyArmorMultiplier));

    _settings.enableExposure = ini.GetBoolValue("Exposure", "bEnableExposure", _settings.enableExposure);
    _settings.exposureMinStage = static_cast<std::uint32_t>(std::clamp(
        ini.GetLongValue("Exposure", "iExposureMinStage", static_cast<long>(_settings.exposureMinStage)), 1L, 4L));
    _settings.zoneExposureBoost = ini.GetBoolValue("Exposure", "bZoneExposureBoost", _settings.zoneExposureBoost);
    _settings.arousalGainScale = std::clamp(
        static_cast<float>(ini.GetDoubleValue("Exposure", "fArousalGainScale", _settings.arousalGainScale)), 0.0f, 3.0f);
    _settings.syncSexLabApproach = ini.GetBoolValue("Exposure", "bSyncSexLabApproach", _settings.syncSexLabApproach);

    _settings.npcFemaleOnly = ini.GetBoolValue("NPC", "bNpcFemaleOnly", _settings.npcFemaleOnly);
    _settings.npcFollowersOnly = ini.GetBoolValue("NPC", "bNpcFollowersOnly", _settings.npcFollowersOnly);
    _settings.maxNpcActors = static_cast<std::uint32_t>(std::clamp(
        ini.GetLongValue("NPC", "iMaxNpcActors", static_cast<long>(_settings.maxNpcActors)), 1L, 15L));
    _settings.npcDamageMultiplier = std::clamp(
        static_cast<float>(ini.GetDoubleValue("NPC", "fNpcDamageMultiplier", _settings.npcDamageMultiplier)), 0.2f, 3.0f);

    logs::info("Loaded INI settings from {}", iniPath.string());
}

void Config::LoadManifest(const std::filesystem::path& manifestPath) {
    _manifestPlugins.clear();
    if (!std::filesystem::exists(manifestPath)) {
        logs::info("Manifest not found at {} (optional).", manifestPath.string());
        return;
    }

    try {
        std::ifstream ifs(manifestPath);
        nlohmann::json j;
        ifs >> j;
        if (j.contains("plugins") && j["plugins"].is_object()) {
            for (auto it = j["plugins"].begin(); it != j["plugins"].end(); ++it) {
                _manifestPlugins.insert(ToLowerAscii(it.key()));
            }
        }
        logs::info("Loaded {} manifest plugins from {}", _manifestPlugins.size(), manifestPath.string());
    } catch (const std::exception& e) {
        logs::warn("Failed to parse manifest {}: {}", manifestPath.string(), e.what());
    }
}

bool Config::IsPluginInManifest(std::string_view pluginName) const {
    if (_manifestPlugins.empty()) {
        return true;
    }
    return _manifestPlugins.contains(ToLowerAscii(pluginName));
}

void Config::LoadWeaponRules(const std::filesystem::path& rulesDir) {
    _weaponRules.clear();
    if (!std::filesystem::exists(rulesDir)) {
        return;
    }

    // Load drop-in addon files (weapon_rules_*.json) sorted alphabetically FIRST so addons override base defaults,
    // then load base weapon_rules.json LAST as fallback.
    std::vector<std::filesystem::path> addonFiles;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(rulesDir, ec)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const auto fname = ToLowerAscii(entry.path().filename().string());
        if (fname.starts_with("weapon_rules_") && fname.ends_with(".json")) {
            addonFiles.push_back(entry.path());
        }
    }
    std::sort(addonFiles.begin(), addonFiles.end(), [](const auto& a, const auto& b) {
        return ToLowerAscii(a.filename().string()) < ToLowerAscii(b.filename().string());
    });

    std::vector<std::filesystem::path> files = std::move(addonFiles);
    const auto baseFile = rulesDir / "weapon_rules.json";
    if (std::filesystem::exists(baseFile)) {
        files.push_back(baseFile);
    }

    auto parsePattern = [](std::string_view s) -> WeaponPatternFamily {
        const auto lo = ToLowerAscii(s);
        if (lo == "slash") return WeaponPatternFamily::Slash;
        if (lo == "tear") return WeaponPatternFamily::Tear;
        if (lo == "rip") return WeaponPatternFamily::Rip;
        return WeaponPatternFamily::Random;
    };

    for (const auto& fpath : files) {
        try {
            std::ifstream ifs(fpath);
            nlohmann::json j;
            ifs >> j;
            if (!j.contains("rules") || !j["rules"].is_array()) {
                continue;
            }
            for (const auto& item : j["rules"]) {
                if (!item.is_object() || !item.contains("match") || !item["match"].is_string()) {
                    continue;
                }
                WeaponRule r{};
                r.match = item["match"].get<std::string>();
                if (r.match.empty()) {
                    continue;
                }
                if (item.contains("matchType") && item["matchType"].is_string()) {
                    r.matchType = ToLowerAscii(item["matchType"].get<std::string>());
                }
                if (item.contains("pattern") && item["pattern"].is_string()) {
                    r.pattern = parsePattern(item["pattern"].get<std::string>());
                }
                if (item.contains("damageMultiplier") && item["damageMultiplier"].is_number()) {
                    r.damageMultiplier = item["damageMultiplier"].get<float>();
                }
                _weaponRules.push_back(std::move(r));
            }
        } catch (const std::exception& e) {
            logs::warn("Failed to parse weapon rules {}: {}", fpath.string(), e.what());
        }
    }

    if (!_weaponRules.empty()) {
        logs::info("Loaded {} custom weapon rules from {} file(s).", _weaponRules.size(), files.size());
    }
}

std::optional<WeaponRule> Config::MatchWeaponRule(const RE::TESObjectWEAP* weap) const {
    if (!weap || _weaponRules.empty()) {
        return std::nullopt;
    }

    const std::string lowerName = weap->GetName() ? ToLowerAscii(weap->GetName()) : std::string{};

    for (const auto& rule : _weaponRules) {
        const bool checkKw = (rule.matchType == "keyword" || rule.matchType == "any");
        const bool checkName = (rule.matchType == "name" || rule.matchType == "any");

        if (checkKw && weap->HasKeywordString(rule.match)) {
            return rule;
        }
        if (checkName && !lowerName.empty()) {
            const auto needle = ToLowerAscii(rule.match);
            if (lowerName.find(needle) != std::string::npos) {
                return rule;
            }
        }
    }
    return std::nullopt;
}

}  // namespace ArmorTear
