// tests/test_sample_zone_layers.cpp
// サンプル系のパッチで、ノートとベロシティに当たるゾーンが重なっていれば全部を
// 同時に鳴らすこと(SampleZonePatch::zoneLayers)の回帰テスト。重ねの分け方と、
// CInstCh(ポリ・モノ)とCRhythmChがAWMのチャンネルを重ねの数だけ取ることを見る。
//
// CInstCh/CRhythmChはCFITOMのデバイス一覧を引くため、tests/stub_cfitom.hの共通
// フィクスチャ(AWMのバンクとキットを持つ)を使う。

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "stub_cfitom.h"
#include "fitom/FITOMdefine.h"
#include "fitom/MidiCh.h"
#include "fitom/PatchData.h"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace fitom;

namespace {

SampleZone zone(uint8_t lo, uint8_t hi, uint16_t wave, uint8_t velLo = 0, uint8_t velHi = 127)
{
    SampleZone z{};
    z.keyMin = lo; z.keyMax = hi; z.velMin = velLo; z.velMax = velHi; z.waveIndex = wave;
    return z;
}

// i番目の重ねがこのノートで鳴らす波形(鳴らさなければ-1)。
int soundingWave(const SampleZonePatch& p, int i, uint8_t note, uint8_t vel = 100)
{
    const SampleZonePatch* layer = p.soundingLayer(i, note, vel);
    if (!layer) return -1;
    const SampleZone* z = layer->resolveZone(note, vel);
    return z ? z->waveIndex : -1;
}

// このMIDIチャンネルが鳴らしている(Running)AWMのチャンネルの波形番号を、小さい順に。
std::vector<int> runningAwmWaves(CFITOM& fitom, const IMidiCh* owner)
{
    ISoundDevice* dev = fitom.getDevice(stub_cfitom::kAwmDevice);
    REQUIRE(dev != nullptr);
    std::vector<int> waves;
    for (uint8_t c = 0; c < dev->getChCount(); ++c) {
        const ChState* s = dev->getChState(c);
        if (s && s->isRunning() && s->owner == owner)
            waves.push_back(s->sampleZone ? s->sampleZone->waveIndex : -1);
    }
    std::sort(waves.begin(), waves.end());
    return waves;
}

CInstCh& instChannel(CFITOM& fitom, uint8_t ch)
{
    auto* inst = dynamic_cast<CInstCh*>(fitom.getMidiProcessor(0)->getChannel(ch));
    REQUIRE(inst != nullptr);
    return *inst;
}

void selectAwm(CInstCh& inst, uint8_t prog)
{
    inst.bankSelMSB(VOICE_PATCH_AWM);
    inst.bankSelLSB(stub_cfitom::kBank);
    inst.progChange(prog);
}

} // namespace

TEST_CASE("SampleZonePatch::buildZoneLayers puts overlapping zones in separate layers",
          "[patch][samplezone]")
{
    SampleZonePatch p;
    p.id = 0x00010005;
    std::strncpy(p.name, "layered", sizeof(p.name) - 1);
    p.waveTableHeader = 3;

    SECTION("zones that overlap are split; later zones fill the first layer they fit") {
        // A(0-60) / B(50-127) / C(0-127) / D(70-80)。DはAと重ならないので1つ目の重ねに入る。
        p.zones = {zone(0, 60, 1), zone(50, 127, 2), zone(0, 127, 3), zone(70, 80, 4)};
        p.buildZoneLayers();
        REQUIRE(p.zoneLayerCount() == 3);
        REQUIRE(p.zoneLayers[0].zones.size() == 2);
        CHECK(p.zoneLayers[0].zones[0].waveIndex == 1);
        CHECK(p.zoneLayers[0].zones[1].waveIndex == 4);
        REQUIRE(p.zoneLayers[1].zones.size() == 1);
        CHECK(p.zoneLayers[1].zones[0].waveIndex == 2);
        REQUIRE(p.zoneLayers[2].zones.size() == 1);
        CHECK(p.zoneLayers[2].zones[0].waveIndex == 3);
        for (const auto& layer : p.zoneLayers) {
            CHECK(layer.id == p.id);
            CHECK(std::strcmp(layer.name, "layered") == 0);
            CHECK(layer.waveTableHeader == 3);
        }

        // ノート55はAとBとC、75はDとBとC、30はAとC。
        CHECK(soundingWave(p, 0, 55) == 1);
        CHECK(soundingWave(p, 1, 55) == 2);
        CHECK(soundingWave(p, 2, 55) == 3);
        CHECK(soundingWave(p, 0, 75) == 4);
        CHECK(soundingWave(p, 1, 75) == 2);
        CHECK(soundingWave(p, 2, 75) == 3);
        CHECK(soundingWave(p, 0, 30) == 1);
        CHECK(soundingWave(p, 1, 30) == -1);
        CHECK(soundingWave(p, 2, 30) == 3);
        CHECK(p.soundingLayer(3, 55, 100) == nullptr);
    }

    SECTION("zones that do not overlap leave the patch as one layer") {
        p.zones = {zone(0, 63, 1), zone(64, 127, 2)};
        p.buildZoneLayers();
        CHECK(p.zoneLayers.empty());
        CHECK(p.zoneLayerCount() == 1);
        CHECK(p.soundingLayer(0, 70, 100) == &p);
        CHECK(p.soundingLayer(1, 70, 100) == nullptr);
    }

    SECTION("a velocity split on the same keys is not an overlap") {
        p.zones = {zone(0, 127, 1, 0, 63), zone(0, 127, 2, 64, 127)};
        p.buildZoneLayers();
        CHECK(p.zoneLayers.empty());
        CHECK(soundingWave(p, 0, 60, 30) == 1);
        CHECK(soundingWave(p, 0, 60, 100) == 2);
    }

    SECTION("a note no zone covers still plays the first zone once") {
        p.zones = {zone(0, 10, 1), zone(5, 20, 2)};
        p.buildZoneLayers();
        REQUIRE(p.zoneLayerCount() == 2);
        CHECK(p.soundingLayer(0, 100, 100) == &p);
        CHECK(soundingWave(p, 0, 100) == 1);
        CHECK(p.soundingLayer(1, 100, 100) == nullptr);
    }
}

TEST_CASE("SampleZoneBank::set builds the zone layers after copying the wave table header",
          "[patch][samplezone]")
{
    SampleZoneBank bank;
    bank.waveTableHeader = 4;
    SampleZonePatch p;
    p.id = 7;
    p.zones = {zone(0, 127, 384), zone(60, 127, 385)};
    bank.set(5, p);

    const SampleZonePatch& stored = bank.get(5);
    REQUIRE(stored.zoneLayerCount() == 2);
    for (const auto& layer : stored.zoneLayers) CHECK(layer.waveTableHeader == 4);
}

TEST_CASE("Poly AWM channel sounds every overlapping zone and releases them with the note",
          "[midi][samplezone]")
{
    CFITOM& fitom = stub_cfitom::instance();
    CInstCh& inst = instChannel(fitom, 5);
    inst.setPolyMode();

    selectAwm(inst, stub_cfitom::kAwmLayeredProg);
    inst.noteOn(72, 100);   // 2つのゾーンに当たる
    CHECK(runningAwmWaves(fitom, &inst) == std::vector<int>{10, 20});
    inst.noteOn(48, 100);   // 1つ目のゾーンだけ
    CHECK(runningAwmWaves(fitom, &inst) == std::vector<int>{10, 10, 20});
    inst.noteOff(72);
    CHECK(runningAwmWaves(fitom, &inst) == std::vector<int>{10});
    inst.allNoteOff();
    CHECK(runningAwmWaves(fitom, &inst).empty());

    selectAwm(inst, stub_cfitom::kAwmSingleProg);
    inst.noteOn(72, 100);
    CHECK(runningAwmWaves(fitom, &inst) == std::vector<int>{30});
    inst.allNoteOff();
}

TEST_CASE("Mono AWM channel follows the zones of the latest note",
          "[midi][mono][samplezone]")
{
    CFITOM& fitom = stub_cfitom::instance();
    const bool legato = GENERATE(false, true);
    INFO("legato=" << legato);
    CInstCh& inst = instChannel(fitom, 6);
    inst.setPolyMode();
    inst.setMonoMode(1);
    inst.setLegato(legato);
    selectAwm(inst, stub_cfitom::kAwmLayeredProg);

    SECTION("from two zones to one: the zone the new note does not use is released") {
        inst.noteOn(72, 100);
        REQUIRE(runningAwmWaves(fitom, &inst) == std::vector<int>{10, 20});
        inst.noteOn(48, 100);   // 72を押さえたまま
        CHECK(runningAwmWaves(fitom, &inst) == std::vector<int>{10});
    }
    SECTION("from one zone to two: the new note adds a channel") {
        inst.noteOn(48, 100);
        REQUIRE(runningAwmWaves(fitom, &inst) == std::vector<int>{10});
        inst.noteOn(72, 100);
        CHECK(runningAwmWaves(fitom, &inst) == std::vector<int>{10, 20});
    }
    inst.allNoteOff();
    inst.setPolyMode();
}

TEST_CASE("Rhythm channel sounds every overlapping zone of an AWM drum note",
          "[midi][rhythm][samplezone]")
{
    CFITOM& fitom = stub_cfitom::instance();
    auto* rhythm = dynamic_cast<CRhythmCh*>(fitom.getMidiProcessor(0)->getChannel(9));
    REQUIRE(rhythm != nullptr);
    rhythm->progChange(stub_cfitom::kAwmDrumKit);

    rhythm->noteOn(72, 100);
    CHECK(runningAwmWaves(fitom, rhythm) == std::vector<int>{10, 20});
    rhythm->noteOn(72, 100);   // 打ち直しは同じチャンネルを取り直す
    CHECK(runningAwmWaves(fitom, rhythm) == std::vector<int>{10, 20});
    rhythm->noteOn(48, 100);
    CHECK(runningAwmWaves(fitom, rhythm) == std::vector<int>{10, 10, 20});
    rhythm->allSoundOff();
    CHECK(runningAwmWaves(fitom, rhythm).empty());
}
