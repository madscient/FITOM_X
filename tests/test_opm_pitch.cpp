// tests/test_opm_pitch.cpp
// OPM/OPP/OPZ が、setNoteFine() の微調整(kfs単位、1半音=64)を KC/KF に反映することの
// 回帰テスト。ピッチベンド・RPN#1/#2・スケールチューニング・ポルタメント・音色の
// fine_transpose は、どれもこの値で届く。
//
// 期待値はチップの音名コードから置く。KC($28+ch)は b6-4 がオクターブ、b3-0 が音名
// (C#=0 D=1 D#=2 E=4 F=5 F#=6 G=8 G#=9 A=10 A#=12 B=13 C=14)、KF($30+ch の b7-2)は
// 半音の1/64。3.579545MHz で A4 は KC=0x4A・KF=0。

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "fitom/ISoundDevice.h"
#include "fitom/IPort.h"
#include "fitom/VoiceData.h"
#include <map>
#include <memory>

using namespace fitom;

namespace fitom {
std::unique_ptr<ISoundDevice> createCOPM(IPort* p, int masterClock);
std::unique_ptr<ISoundDevice> createCOPP(IPort* p, int masterClock);
std::unique_ptr<ISoundDevice> createCOPZ(IPort* p, int masterClock);
}

namespace {

class RegPort : public IPort {
public:
    std::map<uint16_t, uint8_t> regs;
    void write(uint16_t addr, uint16_t data) override {
        regs[addr] = static_cast<uint8_t>(data);
    }
    uint8_t read(uint16_t addr) override {
        auto it = regs.find(addr);
        return it != regs.end() ? it->second : 0;
    }
};

struct Expected {
    int16_t fine;
    int     kc;
    int     kf;
};

} // namespace

TEST_CASE("OPM-family writes the fine offset of setNoteFine into KC and KF", "[opm][pitch]")
{
    const int kind = GENERATE(0, 1, 2);
    INFO("kind(0=OPM,1=OPP,2=OPZ)=" << kind);
    RegPort port;
    auto dev = (kind == 0) ? createCOPM(&port, 0)
             : (kind == 1) ? createCOPP(&port, 0)
                           : createCOPZ(&port, 0);
    dev->init();

    HwPatch patch{};
    patch.id = 1;
    const uint8_t ch = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 69, 0, true);
    dev->noteOn(ch, 100);

    for (const Expected& e : {Expected{0, 0x4A, 0},
                              Expected{32, 0x4A, 32},       // +1/2半音
                              Expected{64, 0x4C, 0},        // A#4
                              Expected{-64, 0x49, 0},       // G#4
                              Expected{-1, 0x49, 63},
                              Expected{192, 0x4E, 0},       // C5
                              Expected{256, 0x50, 0}}) {    // C#5
        INFO("fine=" << e.fine);
        dev->setNoteFine(ch, 69, e.fine, true);   // 発音中に変える
        CHECK(static_cast<int>(port.regs[static_cast<uint16_t>(0x28 + ch)]) == e.kc);
        CHECK(static_cast<int>(port.regs[static_cast<uint16_t>(0x30 + ch)] >> 2) == e.kf);
    }
}
