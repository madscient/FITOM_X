#pragma once
// tests/stub_cfitom.h
// CFITOM(シングルトン)を検証用HWプラグイン(tests/stub_hwplugin)で初期化する
// テスト共通のフィクスチャ。CFITOMは1プロセスで1回しか初期化できないので、
// CFITOMを使うテストは全てこのプロファイルを共有する。
//
// 構成: OPM・OPL2・OPL4を1台ずつ(どれも検証用プラグイン)、master_volume=90。
// OPL4はFM部2つとAWM部に展開されるので、デバイスは5つになる(OPMとOPL2の
// 添字は変わらない)。
// 検証用プラグインはレジスタ書き込みを記録しないので、判定はデバイスの
// チャンネル状態(ChState)か、検証用プラグインのテスト専用エクスポートで行う。

#include <catch2/catch_test_macros.hpp>

#include "fitom/CFITOM.h"
#include "fitom/Config.h"
#include "fitom/FITOMdefine.h"
#include "fitom/PatchManager.h"

#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <memory>

namespace stub_cfitom {

constexpr int     kOpmDevice    = 0;
constexpr int     kOpl2Device   = 1;
constexpr int     kAwmDevice    = 4;
constexpr uint8_t kBank         = 1;
constexpr uint8_t kMasterVolume = 90;
// AWMのサンプルゾーンのバンク(kBank)。prog0はゾーンが重なる(0-127の波形10と、
// 60-127の波形20)。prog1は重ならない(0-127の波形30)。
constexpr uint8_t kAwmLayeredProg = 0;
constexpr uint8_t kAwmSingleProg  = 1;
// リズムチャンネルのキット(drum_banksのprog)。全ノートをAWMのprog0で鳴らす。
constexpr uint8_t kAwmDrumKit = 0;

inline void writeJson(const std::filesystem::path& p, const nlohmann::json& j)
{
    std::ofstream f(p);
    f << j.dump(2);
}

inline nlohmann::json stubDevice(const char* chip)
{
    return { {"if", "HW"}, {"plugin", "stub"}, {"type", "FMHWIF"}, {"engine", "Stub"},
             {"chip", chip}, {"index", 0}, {"label", chip}, {"clock", 3579545} };
}

// 音色バンク: OPM bank1 prog0=ソフトウェアLFOつき(sw bank0/prog0)、prog1=LFOなし。
// OPL2 bank1 prog0。
inline fitom::CFITOM& instance()
{
    using nlohmann::json;
    namespace fs = std::filesystem;

    static bool initialized = false;
    fitom::CFITOM& fitom = fitom::CFITOM::instance();
    if (initialized) return fitom;

    fs::path dir = fs::temp_directory_path() / "fitom_test_stub_cfitom";
    fs::create_directories(dir);

    writeJson(dir / "opm.hwbank.json", {
        {"name", "OPM stub"},
        {"patches", json::array({
            {{"prog", 0}, {"name", "OPM A (LFO)"}, {"sw_bank", 0}, {"sw_prog", 0}},
            {{"prog", 1}, {"name", "OPM B"}}
        })}
    });
    writeJson(dir / "opl2.hwbank.json", {
        {"name", "OPL2 stub"},
        {"patches", json::array({ {{"prog", 0}, {"name", "OPL2 C"}} })}
    });
    writeJson(dir / "lfo.swbank.json", {
        {"name", "LFO"},
        {"patches", json::array({
            {{"prog", 0}, {"name", "vibrato"},
             {"sw", {{"LFR", 64}, {"LFD", 0}, {"LFI", 0}, {"LWF", 6}, {"LFM", 0},
                     {"depth_cents", 50}}}}
        })}
    });

    writeJson(dir / "awm.samplezonebank.json", {
        {"name", "AWM stub"},
        {"patches", json::array({
            {{"prog", kAwmLayeredProg}, {"name", "AWM layered"}, {"zones", json::array({
                {{"key_min", 0},  {"key_max", 127}, {"wave_index", 10}},
                {{"key_min", 60}, {"key_max", 127}, {"wave_index", 20}}
            })}},
            {{"prog", kAwmSingleProg}, {"name", "AWM single"}, {"zones", json::array({
                {{"key_min", 0}, {"key_max", 127}, {"wave_index", 30}}
            })}}
        })}
    });
    writeJson(dir / "awm_drum.patchbank.json", {
        {"name", "AWM drum"},
        {"patches", json::array({
            {{"prog", 0}, {"name", "AWM drum"}, {"layers", json::array({
                {{"hw_bank", kBank}, {"hw_prog", kAwmLayeredProg}, {"note_range_lo", 0},
                 {"note_range_hi", 127}, {"enabled", true}, {"voice_patch_type", 84}}
            })}}
        })}
    });
    writeJson(dir / "awm.drumkit.json", {
        {"type", "direct"}, {"name", "AWM kit"}, {"patch_bank", 10}, {"patch_prog", 0},
        {"note_min", 0}, {"note_max", 127}, {"pan", 0}
    });

    json profile = {
        {"profile_name",  "stub CFITOM"},
        {"master_volume", kMasterVolume},
        {"hw_plugins",    json::array({ {{"name", "stub"}, {"dll", FITOM_TEST_HWPLUGIN_PARTS}} })},
        {"devices",       json::array({ stubDevice("OPM"), stubDevice("OPL2"), stubDevice("OPL4") })},
        {"banks", {
            {"hw_banks", json::array({
                {{"group", "OPM"},  {"bank", kBank}, {"file", "opm.hwbank.json"}},
                {{"group", "OPL2"}, {"bank", kBank}, {"file", "opl2.hwbank.json"}},
                {{"group", "AWM"},  {"bank", kBank}, {"file", "awm.samplezonebank.json"}}
            })},
            {"sw_banks", json::array({ {{"bank", 0}, {"file", "lfo.swbank.json"}} })},
            {"patch_banks", json::array({ {{"bank", 10}, {"file", "awm_drum.patchbank.json"}} })},
            {"drum_banks", json::array({ {{"prog", kAwmDrumKit}, {"file", "awm.drumkit.json"}} })}
        }}
    };
    fs::path profilePath = dir / "stub_cfitom.profile.json";
    writeJson(profilePath, profile);

    auto cfg = std::make_unique<fitom::FITOMConfig>();
    auto pm  = std::make_unique<fitom::PatchManager>();
    REQUIRE(cfg->loadProfile(profilePath, pm.get()));
    REQUIRE(cfg->getDeviceCount() == 5);
    REQUIRE(cfg->getDeviceType(kAwmDevice) == DEVICE_OPL4AWM);
    fitom.init(std::move(cfg), std::move(pm));
    initialized = true;
    return fitom;
}

} // namespace stub_cfitom
