// tests/test_opz_keyon.cpp
// COPZ (YM2414) のキーオンと左右の出力に関する回帰テスト。
//
// 期待値は実チップのレジスタの割り当てから置く(実チップの実測と YM2414-LLE に
// 合わせた ymfm-fix の ymfm_opz.h / ymfm_opz.cpp):
//   $08        OPM と同じキーオン (b6-3=スロット / b2-0=ch)
//   $20+ch b7  片側だけに出すときの側 (0=L / 1=R)
//   $20+ch b6  EG 割り込みの許可 (キーオンではない)
//   $30+ch b0  $0A b2 と両方 1 のとき L/R 両方へ出す
//   $30+ch b1-0 は、$15 b0 が 1 の間に書いた値だけがチップに入る

#include <catch2/catch_test_macros.hpp>
#include "fitom/ISoundDevice.h"
#include "fitom/IPort.h"
#include "fitom/VoiceData.h"
#include <map>
#include <memory>
#include <utility>
#include <vector>

using namespace fitom;

namespace {
class RecordingPort : public IPort {
public:
    std::map<uint16_t, uint8_t> regs;
    std::vector<std::pair<uint16_t, uint8_t>> history;
    void write(uint16_t addr, uint16_t data) override {
        uint8_t v = static_cast<uint8_t>(data);
        history.emplace_back(addr, v);
        // $15 b0 が 0 の間は $30-$37 の b1-0 がチップに入らない
        if ((addr & 0xF8) == 0x30 && !(regs[0x15] & 0x01))
            v = static_cast<uint8_t>((v & 0xFC) | (regs[addr] & 0x03));
        regs[addr] = v;
    }
    uint8_t read(uint16_t addr) override {
        auto it = regs.find(addr);
        return it != regs.end() ? it->second : 0;
    }
    std::vector<uint8_t> writesTo(uint16_t addr, size_t from = 0) const {
        std::vector<uint8_t> out;
        for (size_t i = from; i < history.size(); ++i)
            if (history[i].first == addr) out.push_back(history[i].second);
        return out;
    }
};

struct Output { bool l, r; };

Output chipOutput(RecordingPort& port, uint8_t ch)
{
    const bool side = (port.regs[static_cast<uint16_t>(0x20 + ch)] & 0x80) != 0;
    const bool both = (port.regs[0x0A] & 0x04) != 0
                   && (port.regs[static_cast<uint16_t>(0x30 + ch)] & 0x01) != 0;
    return {!side || both, side || both};
}

HwPatch makePatch() {
    HwPatch p{};
    p.id = 1;
    p.hw.ALG = 4;
    p.hw.FB  = 5;
    for (int i = 0; i < 4; ++i) {
        p.hwOp[i].AR = 31; p.hwOp[i].DR = 8; p.hwOp[i].SR = 4;
        p.hwOp[i].SL = 2;  p.hwOp[i].RR = 7; p.hwOp[i].MUL = 1;
        p.hwOp[i].TL = (i % 2) ? 0 : 30;
    }
    return p;
}
} // namespace

namespace fitom {
std::unique_ptr<ISoundDevice> createCOPZ(IPort* p, int masterClock);
}

TEST_CASE("COPZ keys on and off through $08 and leaves the EG interrupt of $20 off", "[opz]")
{
    RecordingPort port;
    auto dev = createCOPZ(&port, 0);
    dev->init();

    HwPatch patch = makePatch();
    const uint8_t ch = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 60, 0, true);

    size_t from = port.history.size();
    dev->noteOn(ch, 100);
    CHECK(port.writesTo(0x08, from) == std::vector<uint8_t>{static_cast<uint8_t>(0x78 | ch)});

    from = port.history.size();
    dev->noteOff(ch);
    CHECK(port.writesTo(0x08, from) == std::vector<uint8_t>{ch});

    // 同じchへの打ち直し。$08 の値が前回のキーオンと同じでも書かれる
    from = port.history.size();
    dev->noteOn(ch, 100);
    CHECK(port.writesTo(0x08, from) == std::vector<uint8_t>{static_cast<uint8_t>(0x78 | ch)});

    for (uint8_t v : port.writesTo(static_cast<uint16_t>(0x20 + ch)))
        CHECK((v & 0x40) == 0);
}

TEST_CASE("COPZ routes left, center and right panpot to L only, both and R only", "[opz]")
{
    struct Case { int8_t pan; bool l, r; };
    for (const Case& c : {Case{-64, true, false}, Case{-21, true, false}, Case{-20, true, true},
                          Case{0, true, true}, Case{20, true, true}, Case{21, false, true},
                          Case{63, false, true}}) {
        INFO("pan=" << static_cast<int>(c.pan));
        RecordingPort port;
        auto dev = createCOPZ(&port, 0);
        dev->init();

        HwPatch patch = makePatch();
        const uint8_t ch = dev->allocCh(nullptr, &patch, 100);
        REQUIRE(ch != 0xFF);
        dev->setPanpot(ch, c.pan, true);
        dev->setNoteFine(ch, 60, 0, true);
        dev->noteOn(ch, 100);
        Output out = chipOutput(port, ch);
        CHECK(out.l == c.l);
        CHECK(out.r == c.r);

        // $30+ch は KF と同居する。音程を動かしても定位は変わらない
        dev->setNoteFine(ch, 60, 17, true);
        CHECK((port.regs[static_cast<uint16_t>(0x30 + ch)] & 0xFC) != 0);
        out = chipOutput(port, ch);
        CHECK(out.l == c.l);
        CHECK(out.r == c.r);

        // 発音中に中央へ戻し、もう一度振る
        dev->setPanpot(ch, 0, true);
        out = chipOutput(port, ch);
        CHECK((out.l && out.r));
        dev->setPanpot(ch, c.pan, true);
        out = chipOutput(port, ch);
        CHECK(out.l == c.l);
        CHECK(out.r == c.r);
    }
}

// ドライバは、値が控えと同じ書き込みを省く。チップに前の値が残っていても、
// 音色を書くときに定位のレジスタは必ずチップへ届く。
TEST_CASE("COPZ writes the panpot registers even when the chip kept other values", "[opz]")
{
    RecordingPort port;
    for (uint16_t i = 0; i < 8; ++i) {
        port.regs[static_cast<uint16_t>(0x20 + i)] = 0x80;
        port.regs[static_cast<uint16_t>(0x30 + i)] = 0x01;
    }
    auto dev = createCOPZ(&port, 0);
    dev->init();

    HwPatch patch = makePatch();
    const uint8_t ch = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);
    dev->setPanpot(ch, -64, true);
    const Output out = chipOutput(port, ch);
    CHECK(out.l);
    CHECK_FALSE(out.r);
}
