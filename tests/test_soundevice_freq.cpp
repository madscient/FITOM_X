// tests/test_soundevice_freq.cpp
// CSoundDevice のラウンドロビン(動的ボイスアサイン)に関する回帰テスト。
// チャンネル再利用時にupdateFreqが新しいノートの周波数を正しく書き込むこと、
// および強制スティール後のチャンネル所有権(isChOwnedBy)が正しく更新される
// ことを検証する。

#include <catch2/catch_test_macros.hpp>
#include "fitom/ISoundDevice.h"
#include "fitom/CFITOM.h"
#include "fitom/DeviceFactory.h"
#include "fitom/IPort.h"
#include "fitom/VoiceData.h"
#include "fitom/MidiCh.h"
#include "fitom/MultiDevice.h"
#include <map>
#include <memory>
#include <utility>
#include <vector>

using namespace fitom;

namespace {
class RecordingPort : public IPort {
public:
    std::map<uint16_t, uint8_t> regs;
    // 書き込み順序そのものを検証したいテスト(例: 同一ownerによる
    // Running chの強制スティール時、Key Off→Key On の順で書かれているか)
    // 向けに、regsとは別に全書き込みを時系列で記録する。
    std::vector<std::pair<uint16_t, uint8_t>> history;
    void write(uint16_t addr, uint16_t data) override {
        regs[addr] = static_cast<uint8_t>(data);
        history.emplace_back(addr, static_cast<uint8_t>(data));
    }
    uint8_t read(uint16_t addr) override {
        auto it = regs.find(addr);
        return it != regs.end() ? it->second : 0;
    }
};

struct DummyMidiCh : IMidiCh {
    void timerCallback(uint32_t) override {}
};
} // namespace

namespace fitom {
std::unique_ptr<ISoundDevice> createCOPN(IPort* p, int masterClock);
std::unique_ptr<ISoundDevice> createCOPN2(IPort* p, int masterClock, IPort* p2);
std::unique_ptr<ISoundDevice> createCOPNA(IPort* p, int masterClock, IPort* p2);
std::unique_ptr<ISoundDevice> createCOPNB(IPort* p, int masterClock, IPort* p2);
std::unique_ptr<ISoundDevice> createCOPL4AWM(IPort* p, int sr);
std::unique_ptr<ISoundDevice> createCOPL(IPort* p, int masterClock, bool rhythmMode = false);
std::unique_ptr<ISoundDevice> createCOPLRhythm(IPort* p, int sr);
std::unique_ptr<ISoundDevice> createCOPLL(IPort* p, int masterClock, uint8_t mode);
std::unique_ptr<ISoundDevice> createCOPLLRhythm(IPort* p, int masterClock);
std::unique_ptr<ISoundDevice> createCOPNARhythm(IPort* p, int sr);
std::unique_ptr<ISoundDevice> createCAdPcm(IPort* p, int sr, uint32_t deviceType);
}

TEST_CASE("Round-robin channel reuse writes new note frequency", "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    uint8_t ch = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 100);

    uint16_t hiReg = static_cast<uint16_t>(0xA4 + ch);
    uint16_t loReg = static_cast<uint16_t>(0xA0 + ch);
    uint8_t hi60 = port.regs[hiReg];
    uint8_t lo60 = port.regs[loReg];

    dev->noteOff(ch);

    uint8_t ch2 = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch2 == ch); // 唯一使用中/Releasingのchなのでラウンドロビンで再利用されるはず

    dev->setNoteFine(ch2, 72, 0, true);
    dev->noteOn(ch2, 100);

    uint8_t hi72 = port.regs[static_cast<uint16_t>(0xA4 + ch2)];
    uint8_t lo72 = port.regs[static_cast<uint16_t>(0xA0 + ch2)];

    INFO("hi60=" << (int)hi60 << " lo60=" << (int)lo60
         << " hi72=" << (int)hi72 << " lo72=" << (int)lo72);
    CHECK((hi72 != hi60 || lo72 != lo60));
}

// 複数MIDIチャンネルが同一デバイスを共有し、全chが埋まった状態で
// 別ownerが強制スティール(findBestCh score=1)した場合、奪われた側の
// ownerがstale化した自分のブックキーピングでnoteOff()を呼んでも、
// 奪った側の新しい発音を誤って止めてはならない
// (isChOwnedBy()での事前確認が必要。CInstCh::noteOff()等が行う)。
TEST_CASE("Stolen channel is not owned by the original owner anymore", "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0); // 3ch
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    DummyMidiCh ownerA, ownerB;

    // ownerAが全3chを埋める(各割り当ての間にtimerCallbackを挟み、
    // noteOnAgeに差を付けて「最古のch」が一意に決まるようにする)
    uint8_t chs[3];
    for (int i = 0; i < 3; ++i) {
        chs[i] = dev->allocCh(&ownerA, &patch, 100);
        REQUIRE(chs[i] != 0xFF);
        dev->setNoteFine(chs[i], static_cast<uint8_t>(60 + i), 0, true);
        dev->noteOn(chs[i], 100);
        for (int t = 0; t < 10; ++t) dev->timerCallback(static_cast<uint32_t>(t));
    }

    // 空きが無いので、ownerBのノートオンはownerA所有chを強制奪取する
    uint8_t stolen = dev->allocCh(&ownerB, &patch, 100);
    REQUIRE(stolen != 0xFF);
    dev->setNoteFine(stolen, 90, 0, true);
    dev->noteOn(stolen, 100);

    // 奪われたchはもうownerAの所有ではない
    CHECK_FALSE(dev->isChOwnedBy(stolen, &ownerA));
    CHECK(dev->isChOwnedBy(stolen, &ownerB));

    // ownerA側の(stale化した)ブックキーピングでnoteOffしようとしても、
    // isChOwnedByの確認さえ行えば、ownerBの発音を誤って止めない
    // (このガードが無いと dev->noteOff(stolen) が直接ownerBの発音を止めてしまう)。
    if (dev->isChOwnedBy(stolen, &ownerA)) {
        dev->noteOff(stolen);
    }
    const auto* cs = dev->getChState(stolen);
    REQUIRE(cs != nullptr);
    CHECK(cs->isRunning()); // ownerBのノートは消音されず鳴り続けている
}

// 同一ノートをリリースホールド期間(kReleasingHoldMs)中にチャンネル数以上
// 連打し、その直後に別のノートを同じパターンで連打したとき、チップへ
// 書き込まれるレジスタ値がlastNote/lastFnumと一致していること。
// setReg()の「regBak_と同じ値なら書き込みスキップ」最適化
// (forceWrite=false)が、書き込み漏れを起こしていないかを検証する。
TEST_CASE("Rapid same-channel-count retrigger keeps register in sync with lastFnum", "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0); // 3ch
    dev->init();

    HwPatch patch{};
    patch.id = 1;
    DummyMidiCh owner;

    auto expectedHiLo = [&](uint8_t ch) {
        const auto* cs = dev->getChState(ch);
        REQUIRE(cs != nullptr);
        uint8_t hi = static_cast<uint8_t>((cs->lastFnum.block << 3) | ((cs->lastFnum.fnum >> 8) & 0x7));
        uint8_t lo = static_cast<uint8_t>(cs->lastFnum.fnum & 0xFF);
        return std::pair<uint8_t, uint8_t>{hi, lo};
    };

    auto playAndCheck = [&](uint8_t note, int repeats) {
        for (int i = 0; i < repeats; ++i) {
            // noteOffを挟まず積み重ねる(=前のノートがまだRunning中に次を
            // 発音、チャンネル数を超えたら最古のRunning chが強制スティール
            // される)。これによりowner+patch一致によるscore=4の優先とは
            // 無関係な、age基準の本来のラウンドロビンを誘発する。
            uint8_t ch = dev->allocCh(&owner, &patch, 100);
            REQUIRE(ch != 0xFF);
            dev->setNoteFine(ch, note, 0, true);
            dev->noteOn(ch, 100);
            for (int t = 0; t < 5; ++t) dev->timerCallback(static_cast<uint32_t>(t));

            auto [expHi, expLo] = expectedHiLo(ch);
            uint8_t actualHi = port.regs[static_cast<uint16_t>(0xA4 + ch)];
            uint8_t actualLo = port.regs[static_cast<uint16_t>(0xA0 + ch)];
            INFO("note=" << (int)note << " iter=" << i << " ch=" << (int)ch
                 << " expHi=" << (int)expHi << " actualHi=" << (int)actualHi
                 << " expLo=" << (int)expLo << " actualLo=" << (int)actualLo);
            CHECK(actualHi == expHi);
            CHECK(actualLo == expLo);
        }
    };

    // 同一ノートをチャンネル数(3)以上連打(リリースホールド中の再利用を誘発)
    playAndCheck(60, 8);
    // 直後に別のノートを同じパターンで連打
    playAndCheck(72, 8);

    // 最終的に全chのレジスタがlastFnumと一致していることを確認
    for (uint8_t ch = 0; ch < 3; ++ch) {
        auto [expHi, expLo] = expectedHiLo(ch);
        uint8_t actualHi = port.regs[static_cast<uint16_t>(0xA4 + ch)];
        uint8_t actualLo = port.regs[static_cast<uint16_t>(0xA0 + ch)];
        INFO("final ch=" << (int)ch << " expHi=" << (int)expHi << " actualHi=" << (int)actualHi
             << " expLo=" << (int)expLo << " actualLo=" << (int)actualLo);
        CHECK(actualHi == expHi);
        CHECK(actualLo == expLo);
    }
}

// 上と同じ再現手順を、CSpanDevice経由(OPNA/OPN2、2ポート6ch構成)で試す。
// ポートオフセット/OPN2Port2(0x28インターセプト)を挟む経路を、単体OPN(3ch)
// とは別に検証する。
TEST_CASE("Rapid retrigger across CSpanDevice (OPNA 6ch) keeps registers in sync", "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPNA(&port, 0, nullptr); // 6ch (port1: ch0-2, port2: ch3-5)
    dev->init();

    HwPatch patch{};
    patch.id = 1;
    DummyMidiCh owner;

    auto regAddr = [&](uint8_t ch, uint16_t base) -> uint16_t {
        uint16_t portOffset = (ch < 3) ? 0 : 0x100;
        uint8_t local = static_cast<uint8_t>(ch % 3);
        return static_cast<uint16_t>(portOffset + base + local);
    };

    auto expectedHiLo = [&](uint8_t ch) {
        const auto* cs = dev->getChState(ch);
        REQUIRE(cs != nullptr);
        uint8_t hi = static_cast<uint8_t>((cs->lastFnum.block << 3) | ((cs->lastFnum.fnum >> 8) & 0x7));
        uint8_t lo = static_cast<uint8_t>(cs->lastFnum.fnum & 0xFF);
        return std::pair<uint8_t, uint8_t>{hi, lo};
    };

    auto playAndCheck = [&](uint8_t note, int repeats) {
        for (int i = 0; i < repeats; ++i) {
            uint8_t ch = dev->allocCh(&owner, &patch, 100);
            REQUIRE(ch != 0xFF);
            dev->setNoteFine(ch, note, 0, true);
            dev->noteOn(ch, 100);
            for (int t = 0; t < 5; ++t) dev->timerCallback(static_cast<uint32_t>(t));

            auto [expHi, expLo] = expectedHiLo(ch);
            uint8_t actualHi = port.regs[regAddr(ch, 0xA4)];
            uint8_t actualLo = port.regs[regAddr(ch, 0xA0)];
            INFO("note=" << (int)note << " iter=" << i << " ch=" << (int)ch
                 << " expHi=" << (int)expHi << " actualHi=" << (int)actualHi
                 << " expLo=" << (int)expLo << " actualLo=" << (int)actualLo);
            CHECK(actualHi == expHi);
            CHECK(actualLo == expLo);
        }
    };

    playAndCheck(60, 14); // 6chの2倍以上連打
    playAndCheck(72, 14);

    for (uint8_t ch = 0; ch < 6; ++ch) {
        auto [expHi, expLo] = expectedHiLo(ch);
        uint8_t actualHi = port.regs[regAddr(ch, 0xA4)];
        uint8_t actualLo = port.regs[regAddr(ch, 0xA0)];
        INFO("final ch=" << (int)ch << " expHi=" << (int)expHi << " actualHi=" << (int)actualHi
             << " expLo=" << (int)expLo << " actualLo=" << (int)actualLo);
        CHECK(actualHi == expHi);
        CHECK(actualLo == expLo);
    }
}

// OPN系を複数並べたプロファイルの構成。「OPN2本体 + OPNA-FM + OPNB-FM +
// OPNBB-FM」(VoicePatchType=0x11一致)が mergeSpannableDevices() で束ねられた、
// 4物理チップ・24ch(うちOPNB系はch0/3無効化で実質22ch有効)のCSpanDevice
// になる。COPNA/COPNBはそれ自体が内部で2つのCOPNを束ねるCSpanDeviceのため、
// 「CSpanDeviceの要素としてCSpanDeviceが入れ子になる」構成になる。
// この入れ子構成・チャンネル数不均一(OPNB系は一部ch無効)な状態で
// チャンネル数超の連打を行った場合に、レジスタとlastFnumの乖離が
// 起きないかを検証する。
TEST_CASE("Rapid retrigger across nested multi-chip span (OPN2+OPNA+OPNB) keeps registers in sync", "[sounddevice]")
{
    RecordingPort portA, portB, portC;
    auto chipOpn2 = createCOPN2(&portA, 0, nullptr); // 6ch
    auto chipOpna = createCOPNA(&portB, 0, nullptr); // 6ch
    auto chipOpnb = createCOPNB(&portC, 0, nullptr); // 6ch addressable / ch0,3 disabled

    ISoundDevice* rawOpn2 = chipOpn2.get();
    ISoundDevice* rawOpna = chipOpna.get();
    ISoundDevice* rawOpnb = chipOpnb.get();
    rawOpn2->init();
    rawOpna->init();
    rawOpnb->init();

    CSpanDevice outer;
    outer.addDevice(rawOpn2);
    outer.addDevice(rawOpna);
    outer.addDevice(rawOpnb);
    // globalCh 0-5 → OPN2, 6-11 → OPNA, 12-17 → OPNB(12,15は無効)

    HwPatch patch{};
    patch.id = 1;
    DummyMidiCh owner;

    auto portFor = [&](uint8_t gch) -> RecordingPort& {
        if (gch < 6)  return portA;
        if (gch < 12) return portB;
        return portC;
    };
    auto regAddr = [&](uint8_t gch, uint16_t base) -> uint16_t {
        uint8_t localInChip = static_cast<uint8_t>(gch % 6); // 各サブチップ内0-5
        uint16_t portOffset = (localInChip < 3) ? 0 : 0x100;
        uint8_t local = static_cast<uint8_t>(localInChip % 3);
        return static_cast<uint16_t>(portOffset + base + local);
    };

    auto expectedHiLo = [&](uint8_t gch) {
        const auto* cs = outer.getChState(gch);
        REQUIRE(cs != nullptr);
        uint8_t hi = static_cast<uint8_t>((cs->lastFnum.block << 3) | ((cs->lastFnum.fnum >> 8) & 0x7));
        uint8_t lo = static_cast<uint8_t>(cs->lastFnum.fnum & 0xFF);
        return std::pair<uint8_t, uint8_t>{hi, lo};
    };

    std::vector<uint8_t> usedChs;
    auto playAndCheck = [&](uint8_t note, int repeats) {
        for (int i = 0; i < repeats; ++i) {
            uint8_t gch = outer.allocCh(&owner, &patch, 100);
            REQUIRE(gch != 0xFF);
            usedChs.push_back(gch);
            outer.setNoteFine(gch, note, 0, true);
            outer.noteOn(gch, 100);
            for (int t = 0; t < 5; ++t) outer.timerCallback(static_cast<uint32_t>(t));

            auto [expHi, expLo] = expectedHiLo(gch);
            auto& p = portFor(gch);
            uint8_t actualHi = p.regs[regAddr(gch, 0xA4)];
            uint8_t actualLo = p.regs[regAddr(gch, 0xA0)];
            INFO("note=" << (int)note << " iter=" << i << " gch=" << (int)gch
                 << " expHi=" << (int)expHi << " actualHi=" << (int)actualHi
                 << " expLo=" << (int)expLo << " actualLo=" << (int)actualLo);
            CHECK(actualHi == expHi);
            CHECK(actualLo == expLo);
        }
    };

    // 22chの有効ch数を超える連打(同一ノート→別ノート)
    playAndCheck(60, 30);
    playAndCheck(72, 30);

    // 実際に使われた全globalchについて、最終状態でレジスタとlastFnumが
    // 一致しているかを再確認する。
    for (uint8_t gch : usedChs) {
        auto [expHi, expLo] = expectedHiLo(gch);
        auto& p = portFor(gch);
        uint8_t actualHi = p.regs[regAddr(gch, 0xA4)];
        uint8_t actualLo = p.regs[regAddr(gch, 0xA0)];
        INFO("final gch=" << (int)gch << " expHi=" << (int)expHi << " actualHi=" << (int)actualHi
             << " expLo=" << (int)expLo << " actualLo=" << (int)actualLo);
        CHECK(actualHi == expHi);
        CHECK(actualLo == expLo);
    }
}


// デバイスの全chが同一owner(同一MIDIチャンネル)のノートで埋まっている
// 状態で、さらに新しいノートオンが来ると、findBestCh()はscore=1
// (強制スティール、noteOnAge最大のchを選ぶ)で最古のchを選ぶ。この時
// 選ばれたchが「同じowner」が使っていたchでも、Key Offを書いてから
// Key Onを書かなければならない。CSoundDevice::assignCh()がowner一致を
// 理由にnoteOff()(Key Offレジスタ書き込みを含む)を省くと、OPN系の
// Key On/Offレジスタ(0x28)はエッジトリガ(0→1でアタック開始)のため、
// 実機ではエンベロープが再アタックせず、Fnumだけが新しいノートの値に
// 変わって音程だけ滑らかに(まるでポルタメントのように)変化して聞こえる。
// この誤りを検出する。
TEST_CASE("Forced steal of a Running channel owned by the same owner still sends Key Off before Key On", "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0); // 3ch
    dev->init();

    HwPatch patch{};
    patch.id = 1;
    DummyMidiCh owner;

    // 3ch全てを同一owner+patchのノートで埋める(全てRunning)。
    // timerCallbackを挟んでnoteOnAgeに差を付け、ch0が最古になるようにする。
    for (int i = 0; i < 3; ++i) {
        uint8_t ch = dev->allocCh(&owner, &patch, 100);
        REQUIRE(ch == static_cast<uint8_t>(i));
        dev->setNoteFine(ch, static_cast<uint8_t>(60 + i), 0, true);
        dev->noteOn(ch, 100);
        for (int t = 0; t < 10; ++t) dev->timerCallback(static_cast<uint32_t>(t));
    }

    // 空きが無いので、同一owner(自分自身)の最古ch(ch0)を強制スティール
    // するはず。
    port.history.clear();
    uint8_t stolen = dev->allocCh(&owner, &patch, 100);
    REQUIRE(stolen == 0);
    dev->setNoteFine(stolen, 90, 0, true);
    dev->noteOn(stolen, 100);

    // reg 0x28 (Key On/Off, ch0はスロットマスク0xF0|0=0xF0でKeyOn、
    // 0x00でKeyOff)への書き込み履歴を調べ、新しいKeyOn(0xF0)より前に
    // KeyOff(0x00)が書かれていることを確認する。
    bool sawKeyOffCh0 = false;
    bool sawKeyOnCh0AfterOff = false;
    for (const auto& [addr, data] : port.history) {
        if (addr != 0x28) continue;
        if (data == 0x00) sawKeyOffCh0 = true;
        if (data == 0xF0 && sawKeyOffCh0) sawKeyOnCh0AfterOff = true;
    }
    INFO("history size=" << port.history.size());
    CHECK(sawKeyOffCh0);
    CHECK(sawKeyOnCh0AfterOff);
}

// 上のテストの「デバイス全chが同一ownerで埋まっている(forceSteal)」状況とは
// 別に、チャンネルに余裕がある通常のround-robin再利用(Releasing chの
// score=4再利用、findBestCh参照)でもKey Off→Key Onの順が保たれているかを
// 検証する。
TEST_CASE("Normal round-robin reuse of a Releasing channel still sends Key Off before Key On", "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0); // 3ch (余裕あり、1noteしか使わない)
    dev->init();

    HwPatch patch{};
    patch.id = 1;
    DummyMidiCh owner;

    // ここから先の全書き込み(元のノートのnoteOff→再利用のnoteOnまで)を
    // 通しで記録し、Key Off(元ノート)がKey On(再利用後の新ノート)より
    // 前に来ているかを確認する(途中でclearしない。noteOff()自体が
    // 書くKey Offも検証対象に含める必要があるため)。
    uint8_t ch1 = dev->allocCh(&owner, &patch, 100);
    REQUIRE(ch1 != 0xFF);
    dev->setNoteFine(ch1, 60, 0, true);
    dev->noteOn(ch1, 100);
    for (int t = 0; t < 5; ++t) dev->timerCallback(static_cast<uint32_t>(t));

    port.history.clear();
    dev->noteOff(ch1); // → Releasing (kReleasingHoldMs残り)、Key Offを書くはず

    uint8_t ch2 = dev->allocCh(&owner, &patch, 100); // すぐ次のノート
    REQUIRE(ch2 == ch1); // 同一owner+patchなのでscore=4で同じchを再利用するはず
    dev->setNoteFine(ch2, 72, 0, true);
    dev->noteOn(ch2, 100); // Key Onを書くはず

    int keyOffIdx = -1, keyOnIdx = -1;
    for (size_t i = 0; i < port.history.size(); ++i) {
        const auto& [addr, data] = port.history[i];
        if (addr != 0x28) continue;
        if (data == static_cast<uint8_t>(ch1 & 3) && keyOffIdx < 0)
            keyOffIdx = static_cast<int>(i);
        if (data == static_cast<uint8_t>(0xF0 | (ch1 & 3)))
            keyOnIdx = static_cast<int>(i);
    }
    INFO("keyOffIdx=" << keyOffIdx << " keyOnIdx=" << keyOnIdx
         << " history size=" << port.history.size());
    CHECK(keyOffIdx >= 0);
    CHECK(keyOnIdx >= 0);
    CHECK(keyOffIdx < keyOnIdx);
}

// 通常のポリフォニックチャンネルで、リリース中の同一chを再利用して次の
// ノートを鳴らすとき、アタックが再トリガーされること。
//
// ChState::wasReleasing は「再利用前のchがReleasing状態だったか」を示し、
// リリース中の同一chへの再ノートオン時にキャリアOPのRRを強制的に最大化
// (急速ダンプ)してからKey Onする「リリース中再トリガー対策」を発動させる
// フラグである。通常のポリフォニック経路(CSoundDevice::assignCh()経由)では
// assign()がstatusをReleasing→Assignedへ書き換えてからrun()が呼ばれるため、
// run()側で「status==Releasing」を判定すると常にfalseになり、この対策が
// 発動しない。この誤りを検出する。
TEST_CASE("Retriggering during Releasing phase (normal round-robin) sets wasReleasing and forces RR dump before Key On", "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0); // 3ch
    dev->init();

    HwPatch patch{}; // ALG=0 → キャリアはop3のみ(kCarrierMask[0]=0x08)
    patch.id = 1;
    DummyMidiCh owner;

    uint8_t ch1 = dev->allocCh(&owner, &patch, 100);
    REQUIRE(ch1 != 0xFF);
    dev->setNoteFine(ch1, 60, 0, true);
    dev->noteOn(ch1, 100);
    for (int t = 0; t < 5; ++t) dev->timerCallback(static_cast<uint32_t>(t));

    port.history.clear();
    dev->noteOff(ch1); // → Releasing

    // releaseTimerが満了する前に、同一owner+patchで即座に次のノートオン
    // (前のnoteOffから数msという間隔を想定)。
    uint8_t ch2 = dev->allocCh(&owner, &patch, 100);
    REQUIRE(ch2 == ch1); // score=4でRelesing中の同じchを再利用するはず

    const auto* cs = dev->getChState(ch2);
    REQUIRE(cs != nullptr);
    // assignCh()内のassign()呼び出し時点で、既にwasReleasing=trueが
    // 確定していなければならない(この時点ではまだnoteOn()を呼んでいない
    // = run()未実行だが、assign()がここまでで正しく検出しているはず)。
    CHECK(cs->wasReleasing);

    dev->setNoteFine(ch2, 72, 0, true);
    dev->noteOn(ch2, 100);

    // run()実行後もwasReleasingがtrueのまま保持されていること。
    CHECK(cs->wasReleasing);

    // op3(キャリア、ALG=0)のRRレジスタ(0x80+kOpMap[3]+ch=0x80+12+0=0x8C)へ
    // SL<<4|0xF(RR強制最大化)が、Key On(reg 0x28, 0xF0)より前に
    // 書かれていることを確認する。
    int rrDumpIdx = -1, keyOnIdx = -1;
    for (size_t i = 0; i < port.history.size(); ++i) {
        const auto& [addr, data] = port.history[i];
        if (addr == 0x8C && data == 0x0F && rrDumpIdx < 0) rrDumpIdx = static_cast<int>(i);
        if (addr == 0x28 && data == 0xF0) keyOnIdx = static_cast<int>(i);
    }
    INFO("rrDumpIdx=" << rrDumpIdx << " keyOnIdx=" << keyOnIdx);
    for (size_t i = 0; i < port.history.size(); ++i) {
        INFO("write[" << i << "] addr=0x" << std::hex << (int)port.history[i].first
             << " data=0x" << (int)port.history[i].second);
    }
    CHECK(rrDumpIdx >= 0);
    CHECK(keyOnIdx >= 0);
    CHECK(rrDumpIdx < keyOnIdx);
}

// CC#1(ソフトウェアLFO)を使ったMIDIチャンネルのdevChを別のMIDIチャンネルが
// 奪ったとき、そのLFOが漏れて掛かってはならない。CInstCh::noteOn()は
// dev->setCC1Modulation(devCh, pmDepth_, ...)を毎ノートオン強制pushして
// 残留を上書きする。このpushのタイミングは、dev->assignCh()
// (→ChState::status=Assigned)の直後・dev->noteOn()(→status=Running)より
// 前である。CSoundDevice::setCC1Modulation()側のガードがisActive()
// (Running/Releasingのみtrue、Assignedはfalse)だけだと、devChを他の
// MIDIチャンネルから奪う通常の経路では常に早期returnし、強制pushが
// 無効になる(そのためガードはisAssigned()も許可する)。
// このテストはassignCh()直後・noteOn()より前のタイミングで
// setCC1Modulation()を呼び、前の占有者(別owner)のソフトLFOが
// 残っていないことを検証する。
TEST_CASE("CC#1 soft LFO forced push during the Assigned window (after assignCh, "
          "before noteOn) actually takes effect on a channel stolen from another owner",
          "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0); // 3ch
    dev->init();

    HwPatch patch{}; // swPatch省略時は既定のSwPatch(LFR=0)が使われる
                      // → CC#1駆動ソフトLFOモードになる音色
    patch.id = 1;
    DummyMidiCh ownerA, ownerB;

    // ownerA: CC#1を送ってソフトLFOを起動させたまま発音終了する
    uint8_t chA = dev->allocCh(&ownerA, &patch, 100);
    REQUIRE(chA != 0xFF);
    dev->setNoteFine(chA, 60, 0, true);
    dev->noteOn(chA, 100);
    dev->setCC1Modulation(chA, 100, 600); // CC#1=100 → ソフトLFO起動
    REQUIRE(dev->getChState(chA)->proc.channelLfoActive());

    dev->noteOff(chA); // → Releasing。LFOはkReleasingHoldMsかけてfadeoutする
                        // だけで、ここではまだactive()==trueのまま

    // ownerB: 別のMIDIチャンネル。CC#1を一度も送っていない
    // (CInstCh::pmDepth_の既定値は0)。ラウンドロビンでchAを奪う。
    uint8_t chB = dev->allocCh(&ownerB, &patch, 100);
    REQUIRE(chB == chA); // 唯一使用中/Releasingのchなので再利用されるはず

    // CInstCh::noteOn()と同じ呼び出し順序: assignCh直後・noteOn()より前に
    // pmDepth_(=0、ownerBの既定値)を強制pushする。
    dev->setCC1Modulation(chB, 0, 600);
    dev->setNoteFine(chB, 72, 0, true);
    dev->noteOn(chB, 100);

    // ガードがAssignedを弾くと、ここでpushが無視され、ownerAの残留LFOが
    // ownerBへ漏れてchannelLfoActive()==trueのままになる。
    CHECK_FALSE(dev->getChState(chB)->proc.channelLfoActive());
}

// メロディパートとドラム/リズムパートが同一チップを共有する構成で、
// ソフトウェアLFOを指定していない(sw.LFR=0、CC#1も送っていない)
// チャンネル/パッチにソフトウェアLFOが掛かってはならない。
//
// CRhythmChはCC#1/CC#77というコントローラ自体を扱わない設計だが、
// 「CC#1でソフトLFOをかけたメロディch」→「そのdevChを奪うドラムノート」→
// 「同じdevChを奪う別のメロディch(CC#1未送信)」の順でdevChが使い回される
// ことがある。ドラムノートが何もpushしないと、VoiceProcessor::cc1Value_の
// 残留がドラムノートをすり抜けて2つ目のメロディchまで生き残る。そのため
// CRhythmCh::applyNoteOn()(MidiCh.cpp)もCInstCh::noteOn()と同じ
// 「毎ノートオン強制push」を行う(値は常に無効化: cc1=0,
// lfoDepthOverride=0[オフセットなし])。
TEST_CASE("CC#1 residual survives an intervening drum note unless the drum "
          "note also force-pushes 'no software LFO' (CRhythmCh regression)",
          "[sounddevice]")
{
    RecordingPort port;
    auto dev = createCOPN(&port, 0); // 3ch
    dev->init();

    HwPatch melodyPatch{}; melodyPatch.id = 2; // swPatch省略=既定(LFR=0)
    DummyMidiCh melodyOwnerA, drumOwner, melodyOwnerB;

    // melodyA: CC#1でソフトLFOを起動する
    uint8_t chA = dev->allocCh(&melodyOwnerA, &melodyPatch, 100);
    REQUIRE(chA != 0xFF);
    dev->setNoteFine(chA, 60, 0, true);
    dev->noteOn(chA, 100);
    dev->setCC1Modulation(chA, 100, 600);
    REQUIRE(dev->getChState(chA)->proc.channelLfoActive());

    dev->noteOff(chA); // -> Releasing、chLfo_はfadeout中(まだactive)

    // drum: CRhythmCh::applyNoteOn()と同じ経路(assignCh直後にCC#1/CC#77を
    // 必ず無効化push)。音色自体はLFR=0(自音色LFOなし)。
    HwPatch drumPatch{}; drumPatch.id = 1;
    uint8_t chD = dev->assignCh(chA, &drumOwner, &drumPatch, 100); // 明示的に同一chを奪う
    REQUIRE(chD == chA);
    dev->setCC1Modulation(chD, 0, 0);
    dev->setLfoDepthOverride(chD, 0); // オフセットなし(GM2準拠、値64=補正なしに相当)
    dev->setNoteFine(chD, 36, 0, true);
    dev->noteOn(chD, 100);
    dev->noteOff(chD); // -> Releasing

    // melodyB: 別のMIDIチャンネル。CC#1は一度も送っていない。
    uint8_t chB = dev->assignCh(chD, &melodyOwnerB, &melodyPatch, 100);
    REQUIRE(chB == chD);
    dev->setNoteFine(chB, 72, 0, true);
    dev->noteOn(chB, 100);

    for (int t = 0; t < 50; ++t) dev->timerCallback(static_cast<uint32_t>(t));

    // drumがsetCC1Modulation/setLfoDepthOverrideを呼ばないと、ここで
    // melodyAのcc1Value_=100がdrumを素通りしてchannelLfoActive()==true
    // のままになる。
    CHECK_FALSE(dev->getChState(chB)->proc.channelLfoActive());
}

// OPL4のAWM(PCM)部は実チップ上、FM部(port1/port2、addr 0x000-0x1FF)とは
// 独立した3つ目のレジスタバンク(addr 0x200以降、a_high=2)に配置される。
// CFITOM::resolveHighBankPort()はCOPL4AWMにOffsetPort(port,0x200)経由で
// アクセスさせることでこれを実現する。AWM部がFM部と同じport1
// [a_high=0, addr 0x00-0xFF]に割り当てられると、waveform番号レジスタ0x08等が
// FM部のレジスタと衝突する。このテストはOffsetPort越しにCOPL4AWMを駆動し、
// 実際に書き込まれるアドレスが全てa_high=2の範囲(0x200-0x2FF)に収まることを
// 確認する。
// OPL系のKONビットは、COPL::updateFreq()がgetReg(0xB0+ch)から読み出した
// ビットをOR合成して書き戻すことで保持する(OPL_new.cpp参照)。
// また、CSoundDevice::timerCallback()がVoiceProcessor::onTick()へ渡す
// FmVoiceはbuildVoiceForCh()で組み立てる。hw/hwOpだけを埋めてsw/swOpを
// 埋めないと、tick毎のrecalcChLfo/recalcOpLfoが常にsw側デフォルト値
// (LFR=0/depthCents=0等)を参照し、音色固有のソフトウェアピッチLFO/
// トレモロが常にデプス0で無効化される。
// このテストは、ノートオン中にソフトウェアピッチLFOを
// 回した場合に (1) tick毎のFnum再書き込みでKONビットが落ちないこと、
// (2) LFOが実際にFnumへ反映されること、の両方を検証する。
TEST_CASE("OPL soft pitch LFO ticks keep the KON bit set in reg 0xB0 across Fnum updates",
          "[sounddevice][opl]")
{
    RecordingPort port;
    auto dev = createCOPL(&port, 3579545);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    SwPatch sw;
    sw.id = 1;
    sw.sw.LFR = 64;          // ソフトLFO有効 (rate中程度)
    sw.sw.LFD = 0;           // ディレイなし、即座に開始
    sw.sw.LFI = 0;           // フェードインなし、即フルデプス
    sw.sw.LWF = 6;           // sine
    sw.sw.LFM = 0;           // repeat
    sw.sw.depthCents = 200;  // ±200セント、明確にFnumが変化する深さ

    uint8_t ch = dev->allocCh(nullptr, &patch, 100, &sw);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 100);
    REQUIRE(dev->getChState(ch)->proc.channelLfoActive());

    uint16_t a0reg = static_cast<uint16_t>(0xA0 + ch); // fnum[8:1]
    uint16_t b0reg = static_cast<uint16_t>(0xB0 + ch); // KON | block | fnum[10:9]
    REQUIRE((port.regs[b0reg] & 0x20) != 0); // noteOn直後、KONは立っているはず

    bool fnumChanged = false;
    uint8_t initialA0 = port.regs[a0reg];
    uint8_t initialB0 = port.regs[b0reg];
    for (uint32_t t = 0; t < 60; ++t) {
        dev->timerCallback(t);
        INFO("tick=" << t << " reg[0xA0+ch]=0x" << std::hex << (int)port.regs[a0reg]
             << " reg[0xB0+ch]=0x" << (int)port.regs[b0reg]);
        // ソフトLFOがアクティブな間、ノートオン中は常にKONビットが
        // 立っていなければならない(Fnum更新の副作用でKONが落ちてはならない)。
        CHECK((port.regs[b0reg] & 0x20) != 0);
        if (port.regs[a0reg] != initialA0 || port.regs[b0reg] != initialB0)
            fnumChanged = true;
    }
    // LFOが実際にFnum/Blockを動かしていること(そもそも変調が起きていない
    // 状態でKONが落ちないのは当然のため、変調が起きた上での検証であることを保証)。
    CHECK(fnumChanged);
}

TEST_CASE("DeviceFactory keeps the requested device type for YM3526/Y8950/YM3812",
          "[sounddevice][opl][factory]")
{
    RecordingPort port;
    struct Expect { uint8_t type; const char* descriptor; };
    for (const auto& e : {Expect{DEVICE_OPL,   "OPL (YM3526) 9ch"},
                          Expect{DEVICE_Y8950, "Y8950 9ch"},
                          Expect{DEVICE_OPL2,  "OPL2 (YM3812) 9ch"}}) {
        auto dev = DeviceFactory::create(e.type, &port, 44100);
        REQUIRE(dev != nullptr);
        CHECK(dev->getDeviceType() == e.type);
        CHECK(dev->getDescriptor() == e.descriptor);
        CHECK(CFITOM::getDeviceNameFromId(dev->getDeviceType()) != "Unknown");
        CHECK(CFITOM::getSubDeviceChannelName(dev->getDeviceType(), 0) == "FM1");
    }
}

TEST_CASE("COPL4AWM writes land in the 0x200 high bank via OffsetPort, "
          "not the FM part's 0x000/0x100 banks", "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200); // CFITOM::resolveHighBankPort()が生成するものと同じ
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    uint8_t ch = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 100);

    REQUIRE_FALSE(port.history.empty());
    for (const auto& [addr, data] : port.history) {
        (void)data;
        INFO("write addr=0x" << std::hex << (int)addr);
        CHECK((addr & 0xFF00) == 0x200); // a_high=2、FM部の0x000/0x100とは衝突しない
    }
}

// ymfm(pcm_engine::write(), extern/ymfm/src/ymfm_pcm.cpp。YMEngineが使う
// エミュレーションコア)は、reg 0x08-0x1F(波形番号下位8bit)への書き込みで
// 即座にload_wavetable()をトリガーし、その時点のreg 0x20+ch bit0(波形番号
// 上位1bit)と組み合わせて9bit波形番号を確定させる。この順序を逆にする
// (reg 0x08を先に書く)と、新しいノートのbit0が反映される前の(1つ前の
// ノートの)bit0でロードがトリガーされ、意図した波形と256ずれた別の波形が
// 鳴ってしまう。ALSAのopl4_synth.c(snd_opl4_note_on())でも
// OPL4_REG_F_NUMBER(reg 0x20+ch)をOPL4_REG_TONE_NUMBER(reg 0x08+ch)より
// 先に書いており、後者のコメントに明示的に「triggers header loading」と
// 書かれている(実チップ・エミュレータ双方でこの順序が必須であることの
// 裏付け)。
TEST_CASE("COPL4AWM writes the wave-number high bit (reg 0x20) before the "
          "low byte (reg 0x08) so ymfm's load-trigger sees the correct "
          "combined wave number", "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    SampleZonePatch patch;
    patch.id = 1;
    patch.zones.push_back(SampleZone{0, 63, 0, 127, 44});    // bit8=0
    patch.zones.push_back(SampleZone{64, 127, 0, 127, 304}); // bit8=1 (0x130)

    uint8_t ch = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
    REQUIRE(ch != 0xFF);

    // 1本目: bit8=0の波形を鳴らし、reg 0x20 bit0を0で確定させておく。
    dev->setNoteFine(ch, 40, 0, true);
    dev->noteOn(ch, 100);
    dev->noteOff(ch);

    port.history.clear(); // 2本目のノートオンで実際に書かれるレジスタだけを見る

    // 2本目: bit8=1の波形に切り替える。
    dev->setNoteFine(ch, 90, 0, true);
    dev->noteOn(ch, 100);

    // reg 0x20はupdateFnumber()(Fnum bits、bit0保持)とupdateVoice()
    // (bit0そのもの)の両方から書かれるため、「最初の」出現ではなく
    // updateVoice()内で最後に書かれる箇所(=各レジスタへの最後の書き込み)
    // で比較する必要がある(そうしないと、updateVoice()より前のupdateFnumber()
    // による無関係なreg 0x20書き込みを誤って捉えてしまい、updateVoice()内の
    // 順序バグを検出できない)。
    const uint16_t reg20 = static_cast<uint16_t>(0x200 + 0x20 + ch);
    const uint16_t reg08 = static_cast<uint16_t>(0x200 + 0x08 + ch);
    int lastIdx20 = -1, lastIdx08 = -1;
    for (size_t i = 0; i < port.history.size(); ++i) {
        if (port.history[i].first == reg20) lastIdx20 = static_cast<int>(i);
        if (port.history[i].first == reg08) lastIdx08 = static_cast<int>(i);
    }
    REQUIRE(lastIdx20 >= 0);
    REQUIRE(lastIdx08 >= 0);
    // updateVoice()内で、reg 0x20(bit8)への書き込みがreg 0x08(下位8bit、
    // ロード起動)への書き込みより後にずれ込んでいないこと。
    CHECK(lastIdx20 < lastIdx08);
    // reg 0x08書き込み(ロード起動)の時点で、reg 0x20のbit0が既に新しい
    // 波形の上位bitに更新されていること(=誤った波形番号でロードされていない
    // ことの直接的な確認)。
    CHECK((port.regs[reg20] & 0x01) == 1);
}

// 波形384番以降のヘッダは、reg 0x02 bit4-2(512KiB単位)が指す表から読まれる。
// 読み込みはreg 0x08+chへの書き込みで始まるので、その時点でreg 0x02が
// 鳴らすバンクの値になっていなければならない。表の位置4は番地0x200000で、
// reg 0x02の値は0x10。
TEST_CASE("COPL4AWM sets the wave table header position (reg 0x02) before "
          "loading waves 384 and up", "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    auto makePatch = [](uint32_t id, uint16_t waveIndex, uint8_t header) {
        SampleZonePatch patch;
        patch.id = id;
        patch.zones.push_back(SampleZone{0, 127, 0, 127, waveIndex});
        patch.waveTableHeader = header;
        return patch;
    };
    const SampleZonePatch rom    = makePatch(1, 383, 0); // 0x17F
    const SampleZonePatch ram    = makePatch(2, 384, 4); // 0x180
    const SampleZonePatch romTop = makePatch(3, 511, 0); // 0x1FF

    // 鳴らして、波形の読み込みが始まる瞬間のreg 0x02を返す。
    auto headerAtLoad = [&](const SampleZonePatch& patch, int wave) {
        const uint8_t ch = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
        REQUIRE(ch != 0xFF);
        const uint8_t before = port.regs[0x202];
        port.history.clear();
        dev->setNoteFine(ch, 60, 0, true);
        dev->noteOn(ch, 100);
        uint8_t reg02 = before;
        int atLoad = -1;
        for (const auto& [addr, data] : port.history) {
            if (addr == 0x202) reg02 = data;
            if (addr == 0x208 + ch && data == (wave & 0xFF)) atLoad = reg02;
        }
        REQUIRE((port.regs[0x220 + ch] & 1) == (wave >> 8));
        return atLoad;
    };
    auto writesReg02 = [&] {
        for (const auto& w : port.history) if (w.first == 0x202) return true;
        return false;
    };

    SECTION("384番より前の波形だけなら、reg 0x02に書かない") {
        CHECK(headerAtLoad(rom, 383) == 0);
        CHECK_FALSE(writesReg02());
    }
    SECTION("表の位置が0なら、384番以降でもreg 0x02は0のまま") {
        CHECK(headerAtLoad(romTop, 511) == 0);
        CHECK_FALSE(writesReg02());
    }
    SECTION("表の位置が違うバンクを混ぜても、読み込みの時点でそのバンクの値になる") {
        CHECK(headerAtLoad(ram, 384) == 0x10);
        CHECK(headerAtLoad(romTop, 511) == 0x00);
        CHECK(headerAtLoad(ram, 384) == 0x10);
        // 384番より前の波形は表の位置に関係なく読めるので、書き直さない。
        CHECK(headerAtLoad(rom, 383) == 0x10);
        CHECK_FALSE(writesReg02());
    }
}

// OPL4 AWMのFnumber/Octaveはymfm(extern/ymfm/src/ymfm_pcm.cpp)の
// 「符号付き4bit octave(-8〜+7) + 1024〜2047正規化fnum」形式に従う必要が
// あり、かつ波形ごとの校正値(SampleZone::pitchOffset/keyScaling、ALSAの
// sound/drivers/opl4/yrw801.cから移植)を反映しなければならない
// (OPN用のgetFnumberFromHz()を使うと、波形ごとの校正が反映されず、
// octaveも0〜7にクランプされて負のoctaveを表現できない)。
// ALSAのsnd_opl4_update_pitch()の基準点(note=60, pitch_offset=0,
// key_scaling=100 → pitch=60*128=7680 → octave=7680/0x600-8=-3,
// fnum=snd_opl4_pitch_map[0]=0)と一致することを、独立した手計算値で確認する。
TEST_CASE("COPL4AWM Fnumber/Octave matches the ALSA opl4_synth.c reference "
          "point and honors per-wave pitch calibration (pitch_offset)",
          "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    auto makePatch = [](int16_t pitchOffset) {
        SampleZonePatch patch;
        patch.id = 1;
        SampleZone zone{};
        zone.keyMin = 0; zone.keyMax = 127;
        zone.waveIndex = 300;
        zone.pitchOffset = pitchOffset;
        zone.keyScaling = 100;
        patch.zones.push_back(zone);
        return patch;
    };

    // pitch_offset=0: ALSAの基準点そのもの。octave=-3(2の補数4bitで0xD)、fnum=0。
    SampleZonePatch patch0 = makePatch(0);
    uint8_t ch0 = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch0);
    REQUIRE(ch0 != 0xFF);
    dev->setNoteFine(ch0, 60, 0, true);
    dev->noteOn(ch0, 100);

    const uint16_t reg38_0 = static_cast<uint16_t>(0x200 + 0x38 + ch0);
    const uint16_t reg20_0 = static_cast<uint16_t>(0x200 + 0x20 + ch0);
    CHECK(((port.regs[reg38_0] >> 4) & 0xF) == 0xD);      // octave=-3
    CHECK((port.regs[reg38_0] & 0x07) == 0);              // fnum上位3bit=0
    CHECK(((port.regs[reg20_0] >> 1) & 0x7F) == 0);       // fnum下位7bit=0

    // pitch_offset=0x600(=1536、ちょうど1オクターブ分): 同じnote/key_scalingで
    // octaveだけ+1され、fnumは変わらないはず(within=0のまま)。
    SampleZonePatch patch1 = makePatch(0x600);
    uint8_t ch1 = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch1);
    REQUIRE(ch1 != 0xFF);
    REQUIRE(ch1 != ch0);
    dev->setNoteFine(ch1, 60, 0, true);
    dev->noteOn(ch1, 100);

    const uint16_t reg38_1 = static_cast<uint16_t>(0x200 + 0x38 + ch1);
    const uint16_t reg20_1 = static_cast<uint16_t>(0x200 + 0x20 + ch1);
    CHECK(((port.regs[reg38_1] >> 4) & 0xF) == 0xE);      // octave=-2 (-3+1)
    CHECK((port.regs[reg38_1] & 0x07) == 0);
    CHECK(((port.regs[reg20_1] >> 1) & 0x7F) == 0);
}

// fineFreqはkfs単位(1半音=64)なので、fine=+64は1半音上のノートと同じ
// Fnumber/Octaveにならなければならない。
TEST_CASE("COPL4AWM treats fineFreq as kfs (64 per semitone): note 60 + 64 "
          "equals note 61", "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    SampleZonePatch patch;
    patch.id = 1;
    SampleZone zone{};
    zone.keyMin = 0; zone.keyMax = 127;
    zone.waveIndex = 300;
    zone.keyScaling = 100;
    patch.zones.push_back(zone);

    uint8_t chA = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
    REQUIRE(chA != 0xFF);
    dev->setNoteFine(chA, 61, 0, true);
    dev->noteOn(chA, 100);

    uint8_t chB = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
    REQUIRE(chB != 0xFF);
    REQUIRE(chB != chA);
    dev->setNoteFine(chB, 60, 64, true);
    dev->noteOn(chB, 100);

    const uint16_t reg20A = static_cast<uint16_t>(0x200 + 0x20 + chA);
    const uint16_t reg38A = static_cast<uint16_t>(0x200 + 0x38 + chA);
    const uint16_t reg20B = static_cast<uint16_t>(0x200 + 0x20 + chB);
    const uint16_t reg38B = static_cast<uint16_t>(0x200 + 0x38 + chB);
    REQUIRE(((port.regs[reg20A] >> 1) & 0x7F) != 0); // 基準点(fnum=0)から離れていること
    CHECK((port.regs[reg20A] & 0xFE) == (port.regs[reg20B] & 0xFE));
    CHECK(port.regs[reg38A] == port.regs[reg38B]);
}

// SampleZone::volumeFactor(254=無補正、GM移植データでは概ね140〜240)を
// 適用すると、CC#7/CC#11/velocityを全て最大にしてもレジスタ上の最大音量
// (TotalLevel=0)に到達できなくなる(volumeFactor=200なら127-(127-0)*200/254
// =27が下限)。ALSAのsound/drivers/opl4/opl4_seq.cはこれを見込んで既定値8の
// `volume_boost`を差し引いており(「Additional volume for OPL4 wavetable
// sounds」)、COPL4AWM::updateVolExp()もこれと同じ固定値を適用する。
// (reg 0xF8/0xF9[ミキサーレベル]はinit()で最大値を書いた後は変えない。
// ヘッドルーム圧縮による音量の不足は、ミキサーレベルではなくこの固定値で
// 補う)。
TEST_CASE("COPL4AWM subtracts the ALSA-equivalent fixed volume_boost(=8) so "
          "per-wave volumeFactor doesn't leave AWM permanently below max "
          "register level", "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    SampleZonePatch patch;
    patch.id = 1;
    SampleZone zone{};
    zone.keyMin = 0; zone.keyMax = 127;
    zone.waveIndex = 300;
    zone.volumeFactor = 200; // 移植したAcoustic Grand Piano zone1相当
    zone.toneAttenuate = 0;
    patch.zones.push_back(zone);

    // vol/exp/vel全て127相当 → calcVolExpVel()は127を返し、生のTotalLevelは0。
    uint8_t ch = dev->allocCh(nullptr, nullptr, 127, nullptr, &patch);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 127);

    const uint16_t reg50 = static_cast<uint16_t>(0x200 + 0x50 + ch);
    // 127-(127-0)*200/254=27、そこからvolume_boost(8)を引いて19。
    // bit0(LevelDirect)はこのテストの対象外のためマスクして比較する
    // (ノートオン時はKEYON未送信のためLevelDirect=1になる、別テスト参照)。
    const int expectedTotalLevel = 19;
    CHECK((port.regs[reg50] & 0xFE) == static_cast<uint8_t>((expectedTotalLevel & 0x7F) << 1));
}

// ymfm(pcm_channel::clock())はreg 0x50 bit0(LevelDirect)=0だと、TotalLevelを
// 即座に反映せず最大78.2ms(最小→最大)/156.4ms(最大→最小)かけて補間する。
// ALSAのsnd_opl4_note_on()はノートオン時の最初の音量セットだけ
// level_direct=1(即時反映)にし、それ以降のCC由来の更新はlevel_direct=0
// (補間)に戻す。常にLevelDirect=0で書くと、チャンネル再利用時など直前の
// TotalLevelと新しいノートの目標値が離れているとき、音量が徐々にしか
// 立ち上がらない。COPL4AWM::updateVolExp()が、
// reg 0x68のKEYONビット(bit7)がまだ立っていない間はLevelDirect=1、
// 既に立っている(発音中のリアルタイムCC変化)間はLevelDirect=0になる
// ことを確認する。
TEST_CASE("COPL4AWM uses LevelDirect=1 before KEYON (note-on) and "
          "LevelDirect=0 for live volume changes while already sounding",
          "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    SampleZonePatch patch;
    patch.id = 1;
    SampleZone zone{};
    zone.keyMin = 0; zone.keyMax = 127;
    zone.waveIndex = 300;
    patch.zones.push_back(zone);

    uint8_t ch = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 100);

    const uint16_t reg50 = static_cast<uint16_t>(0x200 + 0x50 + ch);
    const uint16_t reg68 = static_cast<uint16_t>(0x200 + 0x68 + ch);
    REQUIRE((port.regs[reg68] & 0x80) != 0); // KEYONが立っていること(noteOn済み)
    CHECK((port.regs[reg50] & 0x01) == 1);   // ノートオン時点の書き込みはLevelDirect=1

    // 発音中にCC#7相当のリアルタイム音量変化が来たケースを模す。
    dev->setVolume(ch, 50, true);
    CHECK((port.regs[reg68] & 0x80) != 0);   // KEYONは変化していない(発音継続中)
    CHECK((port.regs[reg50] & 0x01) == 0);   // 発音中の変化はLevelDirect=0(補間)
}

// reg 0x68 bit5(LFORST)が1の間、実チップはLFOを0に止めたままにし、ビブラートも
// トレモロも掛からない。ALSAのsnd_opl4_note_on()は、準備の間だけbit5を立て、
// キーオンの書き込み(`(reg_misc & 0x1f) | KEY_ON`)で下ろす。キーオンの書き込みで
// bit5が0であること、その前にbit5=1・KEYON=0の書き込みがあること、発音中の
// 呼び直し(ピッチベンドでのsetNoteFine())でbit5が立たないことを見る。
// 定位(下位4bit)は、どの書き込みでも保たれなければならない。
TEST_CASE("COPL4AWM raises LFORST (reg 0x68 bit5) only while setting up a voice "
          "and clears it with KEYON", "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    SampleZonePatch patch;
    patch.id = 1;
    patch.zones.push_back(SampleZone{0, 127, 0, 127, 6});

    uint8_t ch = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
    REQUIRE(ch != 0xFF);
    dev->setPanpot(ch, 63, false); // 右いっぱい: 定位の4bitは+7
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 100);

    const uint16_t reg68 = static_cast<uint16_t>(0x200 + 0x68 + ch);
    int keyOnIdx = -1;
    int resetIdx = -1;
    for (size_t i = 0; i < port.history.size(); ++i) {
        const auto& [addr, data] = port.history[i];
        if (addr != reg68) continue;
        if ((data & 0x80) != 0) { keyOnIdx = static_cast<int>(i); break; }
        if ((data & 0x20) != 0) resetIdx = static_cast<int>(i);
    }
    REQUIRE(keyOnIdx >= 0);
    CHECK(resetIdx >= 0);
    CHECK(resetIdx < keyOnIdx);
    CHECK((port.history[keyOnIdx].second & 0x20) == 0);
    CHECK((port.regs[reg68] & 0xE0) == 0x80);
    CHECK((port.regs[reg68] & 0x0F) == 0x07);

    dev->setNoteFine(ch, 60, 32, true); // 発音中のピッチベンド相当
    CHECK((port.regs[reg68] & 0xE0) == 0x80);
    CHECK((port.regs[reg68] & 0x0F) == 0x07);
}

// CC#120とチョークのforceDamp()は、ALSAのsnd_opl4_terminate_voice()と同じく
// KEYON=0・DAMP=1にし、DAMPを次のキーオンまで立てておく。ymfmはDAMPを
// エンベロープを進めるときにレジスタから読むので、立てた直後に下ろすと
// 見落とす。発音中のチャンネルを止めたあとに来るノートオフ(リリース中の
// チャンネルへのnoteOff())でもDAMPが下りないこと、次のキーオンで下りることを見る。
TEST_CASE("COPL4AWM forceDamp leaves DAMP set with KEYON cleared until the next "
          "note-on", "[sounddevice][opl4]")
{
    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();

    SampleZonePatch patch;
    patch.id = 1;
    patch.zones.push_back(SampleZone{0, 127, 0, 127, 6});

    uint8_t ch = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
    REQUIRE(ch != 0xFF);
    dev->setPanpot(ch, -64, false); // 左いっぱい: 定位の4bitは-7(0x9)
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 100);

    const uint16_t reg68 = static_cast<uint16_t>(0x200 + 0x68 + ch);
    REQUIRE((port.regs[reg68] & 0x80) != 0);

    dev->forceDamp(ch);
    CHECK((port.regs[reg68] & 0xC0) == 0x40);
    CHECK((port.regs[reg68] & 0x0F) == 0x09);

    dev->noteOff(ch);
    CHECK((port.regs[reg68] & 0xC0) == 0x40);

    REQUIRE(dev->assignCh(ch, nullptr, nullptr, 100, nullptr, &patch) == ch);
    dev->setNoteFine(ch, 62, 0, true);
    dev->noteOn(ch, 100);
    CHECK((port.regs[reg68] & 0xC0) == 0x80);
    CHECK((port.regs[reg68] & 0x0F) == 0x09);
}

// 波形番号(reg 0x08+ch)の書き込みはヘッダの読み込みを起こし、ymfmは鳴っている
// 音のエンベロープを消音に戻す。発音中のピッチベンドとポルタメント
// (setNoteFine())では波形番号を書かず、ゾーンも選び直さない。ゾーンの境を
// またいでも、音程の校正値は鳴っている波形のゾーン(ここでは1つ目)のものを使う。
// 期待値は、1つ目のゾーンだけを持つパッチで、同じノートを最初から鳴らしたときの
// レジスタの値。
TEST_CASE("COPL4AWM does not reload the wave or switch zones while a note sounds",
          "[sounddevice][opl4]")
{
    SampleZone low{};
    low.keyMin = 0; low.keyMax = 63; low.waveIndex = 44; low.pitchOffset = 100;
    SampleZone high{};
    high.keyMin = 64; high.keyMax = 127; high.waveIndex = 304; high.pitchOffset = 900;

    RecordingPort port;
    OffsetPort awmPort(&port, 0x200);
    auto dev = createCOPL4AWM(&awmPort, 44100);
    dev->init();
    SampleZonePatch patch;
    patch.id = 1;
    patch.zones = {low, high};

    uint8_t ch = dev->allocCh(nullptr, nullptr, 100, nullptr, &patch);
    REQUIRE(ch != 0xFF);
    dev->setNoteFine(ch, 60, 0, true);
    dev->noteOn(ch, 100);

    const uint16_t reg08 = static_cast<uint16_t>(0x200 + 0x08 + ch);
    const uint16_t reg20 = static_cast<uint16_t>(0x200 + 0x20 + ch);
    const uint16_t reg38 = static_cast<uint16_t>(0x200 + 0x38 + ch);
    const uint16_t reg68 = static_cast<uint16_t>(0x200 + 0x68 + ch);
    port.history.clear();

    dev->setNoteFine(ch, 60, 32, true);  // ピッチベンド相当
    dev->setNoteFine(ch, 70, 0, true);   // ポルタメントで2つ目のゾーンの鍵域へ
    for (const auto& [addr, data] : port.history) {
        (void)data;
        CHECK(addr != reg08);
    }
    CHECK((port.regs[reg20] & 0x01) == 0);   // 波形44のbit8のまま
    CHECK((port.regs[reg68] & 0x80) != 0);

    RecordingPort refPort;
    OffsetPort refAwm(&refPort, 0x200);
    auto ref = createCOPL4AWM(&refAwm, 44100);
    ref->init();
    SampleZonePatch lowOnly;
    lowOnly.id = 2;
    SampleZone all = low;
    all.keyMax = 127;
    lowOnly.zones = {all};
    uint8_t rch = ref->assignCh(ch, nullptr, nullptr, 100, nullptr, &lowOnly);
    REQUIRE(rch == ch);
    ref->setNoteFine(rch, 70, 0, true);
    ref->noteOn(rch, 100);
    CHECK((port.regs[reg20] & 0xFE) == (refPort.regs[reg20] & 0xFE));
    CHECK(port.regs[reg38] == refPort.regs[reg38]);
}

// COPLRhythm::writeOperatorRegs()は、キャリア側のエンベロープ
// (AR/DR/SL/SR/RR)をVoiceProcessorから読む際、常にop0ではなく実際の
// オペレータ番号(velOpIdx)を参照しなければならない。HH/SD/TOM/CYMは
// 単一オペレータでhwOp[0]のみ使用するためop0参照でも結果が同じだが、
// BDだけは2オペレータでキャリアがop1のため、op0を参照するとモジュレータ側の
// 値が適用され、BDだけ発音しなくなる。ベロシティ127(sens_vel=0)ならVAR等の感度
// に関わらずvelAR(op)==hwOp[op].ARになる(VoiceProcessor::onNoteOn参照)ため、
// hwOp[0].ARとhwOp[1].ARを大きく異なる値にしておけば、実際に書き込まれる
// レジスタがどちらの値を反映しているか直接判別できる。
TEST_CASE("COPLRhythm BD (bass drum) carrier envelope uses operator 1's "
          "VoiceProcessor values, not operator 0's (modulator)", "[sounddevice][opl][rhythm]")
{
    RecordingPort port;
    auto dev = createCOPLRhythm(&port, 3579545);
    dev->init();

    HwPatch patch{};
    patch.id = 1;
    patch.hw.ALG = 0; // 直列 (op1のみキャリア)
    patch.hwOp[0].AR = 2;  // モジュレータ: 誤って参照されると期待値と食い違う
    patch.hwOp[1].AR = 30; // キャリア: 本来参照されるべき値

    // BD(論理ch4)は物理ch6・スロット16に固定配置される(COPLRhythmクラス
    // 冒頭コメント参照)。PatchManager::resolveDirect()のforcedCh機構と
    // 同様、assignCh()でチャンネル番号を直接指定する。
    uint8_t ch = dev->assignCh(4, nullptr, &patch, 127);
    REQUIRE(ch == 4);
    dev->noteOn(ch, 127);

    // op1(キャリア)のAR/DRレジスタ: 0x60 + opIdx(1)*3 + slot(16) = 0x73
    uint16_t arDrReg = 0x73;
    uint8_t writtenAR = static_cast<uint8_t>(port.regs[arDrReg] >> 4); // 上位4bit
    CHECK(writtenAR == (30 >> 1)); // ar4(30) = 15 (op1基準)
    CHECK(writtenAR != (2 >> 1));  // ar4(2) = 1 (op0を参照するとこちらになる)
}

// OPL/OPLLビルトインリズムでFnumを共有するチャンネル(ch7=HH/SD共有、
// ch8=CYM/TOM共有)のうち、HH・CYMはノイズ性の発振でFnumがほぼ発音に
// 寄与しないため、この2チャンネルではFnumを更新しない。ピッチ変化に
// 意味のあるSD・TOM側が書いたFnumを上書きしないため。
TEST_CASE("COPLRhythm: HH (ch0) does not overwrite the Fnum SD (ch3) wrote "
          "to their shared physical channel (ch7)", "[sounddevice][opl][rhythm]")
{
    RecordingPort port;
    auto dev = createCOPLRhythm(&port, 3579545);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    uint8_t sdCh = dev->assignCh(3, nullptr, &patch, 100); // SD
    REQUIRE(sdCh == 3);
    dev->setNoteFine(sdCh, 40, 0, true);
    dev->noteOn(sdCh, 100);

    uint16_t a0reg = 0xA0 + 7; // physCh7 (HH/SD共有)
    uint16_t b0reg = 0xB0 + 7;
    uint8_t sdA0 = port.regs[a0reg];
    uint8_t sdB0 = port.regs[b0reg] & 0x1F; // block(bit4-2)+fnum上位(bit1-0)。bit5=KONは除外

    uint8_t hhCh = dev->assignCh(0, nullptr, &patch, 100); // HH (SDと異なる論理ch)
    REQUIRE(hhCh == 0);
    dev->setNoteFine(hhCh, 100, 0, true); // SD(note=40)と大きく異なるノート
    dev->noteOn(hhCh, 100);

    CHECK(port.regs[a0reg] == sdA0);
    CHECK((port.regs[b0reg] & 0x1F) == sdB0);
}

TEST_CASE("COPLLRhythm: HH (ch0) does not overwrite the Fnum SD (ch3) wrote "
          "to their shared physical channel (ch7)", "[sounddevice][opll][rhythm]")
{
    RecordingPort port;
    auto dev = createCOPLLRhythm(&port, 3579545);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    uint8_t sdCh = dev->assignCh(3, nullptr, &patch, 100); // SD
    REQUIRE(sdCh == 3);
    dev->setNoteFine(sdCh, 40, 0, true);
    dev->noteOn(sdCh, 100);

    uint16_t fnumLoReg = 0x10 + 7; // physCh7 (HH/SD共有)
    uint16_t blockReg  = 0x20 + 7;
    uint8_t sdFnumLo = port.regs[fnumLoReg];
    uint8_t sdBlock  = port.regs[blockReg] & 0x0F; // block(bit3-1)+fnum上位(bit0)。bit5-4=KON/sus等は除外

    uint8_t hhCh = dev->assignCh(0, nullptr, &patch, 100); // HH
    REQUIRE(hhCh == 0);
    dev->setNoteFine(hhCh, 100, 0, true); // SD(note=40)と大きく異なるノート
    dev->noteOn(hhCh, 100);

    CHECK(port.regs[fnumLoReg] == sdFnumLo);
    CHECK((port.regs[blockReg] & 0x0F) == sdBlock);
}

// OPLL内蔵リズムはメロディ側と同じFnumテーブルから引くので、レジスタへ
// 書く9bitのFnumberとblockはメロディ側の同じノートと一致しなければならない。
TEST_CASE("COPLLRhythm writes the same 9-bit Fnumber/block as the OPLL melody "
          "part for the same note", "[sounddevice][opll][rhythm]")
{
    HwPatch patch{};
    patch.id = 1;

    RecordingPort melPort;
    auto mel = createCOPLL(&melPort, 3579545, 0);
    mel->init();
    uint8_t melCh = mel->assignCh(0, nullptr, &patch, 100);
    REQUIRE(melCh == 0);
    mel->setNoteFine(melCh, 50, 0, true);
    mel->noteOn(melCh, 100);

    RecordingPort rhyPort;
    auto rhy = createCOPLLRhythm(&rhyPort, 3579545);
    rhy->init();
    uint8_t sdCh = rhy->assignCh(3, nullptr, &patch, 100); // SD → 物理ch7
    REQUIRE(sdCh == 3);
    rhy->setNoteFine(sdCh, 50, 0, true);
    rhy->noteOn(sdCh, 100);

    CHECK(rhyPort.regs[0x10 + 7] == melPort.regs[0x10 + 0]);
    // block(bit3-1)+fnum bit8(bit0)。bit5-4=SUS/KEYは除外
    CHECK((rhyPort.regs[0x20 + 7] & 0x0F) == (melPort.regs[0x20 + 0] & 0x0F));
}

// OPLL内蔵リズムの音量レジスタのnibble割り当ては、legacy/src/OPLL.cpp
// (COPLLRhythm::UpdateVolExp、`mask = (ch&5) ? 0xf0 : 0x0f`)と同じで
// なければならない。正しい対応は HH→$37上位 / CYM→$38下位 / TOM→$38上位 /
// SD→$37下位 / BD→$36下位。COPLLRhythm::updateVolExp()の判定の符号が
// 逆転すると、ハイハット(HH)を1回でも叩いた時点で、HH専用の$37上位では
// なく下位(=SDの音量欄)にHHの音量が書き込まれ、以後スネアドラム(SD)の
// 音量がHHの音量のまま変化しなくなる。この誤りを検出する。
TEST_CASE("COPLLRhythm volume register nibble mapping matches legacy FITOM: "
          "HH/TOM->high nibble, CYM/SD/BD->low nibble", "[sounddevice][opll][rhythm]")
{
    RecordingPort port;
    auto dev = createCOPLLRhythm(&port, 3579545);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    // SD(ch3)を先に書き込み、$37下位に値が入ることを期待する。
    uint8_t sdCh = dev->assignCh(3, nullptr, &patch, 77);
    REQUIRE(sdCh == 3);
    dev->noteOn(sdCh, 77);
    uint8_t afterSD = port.regs[0x37];

    // HH(ch0)を書き込む。$37上位のみに影響し、SDが書いた下位nibbleは
    // 変化しないはず(符号が逆転していると、ここでSDの下位nibbleがHHの音量で
    // 上書きされる)。
    uint8_t hhCh = dev->assignCh(0, nullptr, &patch, 30); // SDと大きく異なるベロシティ
    REQUIRE(hhCh == 0);
    dev->noteOn(hhCh, 30);
    uint8_t afterHH = port.regs[0x37];

    CHECK((afterHH & 0x0F) == (afterSD & 0x0F)); // SDの下位nibbleはHHの書き込み後も不変
    CHECK(afterHH != afterSD); // HHは実際に上位nibbleへ書き込んでいる

    // CYM(ch1)/TOM(ch2)は$38を共有。TOM->上位、CYM->下位が正しい。
    uint8_t cymCh = dev->assignCh(1, nullptr, &patch, 77);
    REQUIRE(cymCh == 1);
    dev->noteOn(cymCh, 77);
    uint8_t afterCYM = port.regs[0x38];

    uint8_t tomCh = dev->assignCh(2, nullptr, &patch, 30);
    REQUIRE(tomCh == 2);
    dev->noteOn(tomCh, 30);
    uint8_t afterTOM = port.regs[0x38];

    CHECK((afterTOM & 0x0F) == (afterCYM & 0x0F)); // CYMの下位nibbleはTOMの書き込み後も不変
    CHECK(afterTOM != afterCYM);

    // BD(ch4)は$36を単独占有。実機は上位nibble未使用のため下位のみ変化する。
    uint8_t bdCh = dev->assignCh(4, nullptr, &patch, 100);
    REQUIRE(bdCh == 4);
    dev->noteOn(bdCh, 100);
    CHECK((port.regs[0x36] & 0xF0) == 0);
}

// ================================================================
//  ワンショット系デバイス (ADPCM-A / OPNA内蔵リズム) の消音制御
//
//  この2つは NoteOff で音が止まらない (ワンショットのドラム音は短い
//  ゲートタイムで途中から切られるより最後まで鳴らすほうが自然、という
//  意図的な設計)。そのため:
//    ① 明示的な消音要求 (チョークグループ / CC#120) は forceDamp() が
//       実際にダンプビットを書かなければならない。ISoundDevice の
//       forceDamp() 既定実装は noteOff() を呼ぶだけなので、これらの
//       チップで override を怠ると「止める手段が一切ない」状態になる。
//    ② 同一チャンネルを再割り当てするとき (CRhythmCh の同一ノート再打鍵)、
//       前のサンプルがまだ再生中である可能性が常にあるため、キーオンの
//       前にダンプを挟まないと確実な物理的リトリガーにならない。
// ================================================================

// YMZ280B(PCMD8)のTotal Level(reg $02+ch*4)は減衰量ではなくゲインで、値が
// 大きいほど大きい音(データシートには向きの記載が無い。エミュレータ
// [EPSGemuEngine の Ymz280b.cpp、MAME 由来]は出力を sample*level/256 で求める)。
// effectiveTL(0)はラウドネス空間(0=無音、127=最大)なので、反転せずに書く。
TEST_CASE("CAdPcmZ280 writes a larger Total Level for a louder channel volume",
          "[sounddevice][ymz280b]")
{
    RecordingPort port;
    auto dev = createCAdPcm(&port, 16934400, DEVICE_PCMD8);
    REQUIRE(dev);
    dev->init();

    SampleZonePatch patch;
    patch.id = 1;
    SampleZone zone{};
    zone.keyMin = 0; zone.keyMax = 127;
    zone.velMin = 0; zone.velMax = 127;
    patch.zones.push_back(zone);

    auto levelAt = [&](uint8_t volume) {
        uint8_t ch = dev->allocCh(nullptr, nullptr, 127, nullptr, &patch);
        REQUIRE(ch != 0xFF);
        dev->setVolume(ch, volume, false);
        dev->setExpression(ch, 127, false);
        dev->setNoteFine(ch, 60, 0, true);
        dev->noteOn(ch, 127);
        const uint8_t tl = port.regs[static_cast<uint16_t>(0x02 + ch * 4)];
        dev->noteOff(ch);
        return tl;
    };

    const uint8_t loud  = levelAt(127);
    const uint8_t quiet = levelAt(40);
    CHECK(loud == 0xFF);
    CHECK(quiet < loud);
}

TEST_CASE("CAdPcm2610A does not stop on NoteOff but forceDamp writes the dump bit",
          "[sounddevice][adpcma][choke]")
{
    RecordingPort port;
    auto dev = createCAdPcm(&port, 8000000, DEVICE_ADPCMA);
    REQUIRE(dev);
    dev->init();

    uint8_t ch = dev->allocCh(nullptr, nullptr, 100);
    REQUIRE(ch != 0xFF);
    dev->noteOn(ch, 100);

    // NoteOff: キーオン/ダンプレジスタ($00)へは一切書かない
    port.history.clear();
    dev->noteOff(ch);
    for (const auto& [addr, data] : port.history) {
        (void)data;
        CHECK(addr != 0x00);
    }

    // forceDamp: 該当chのダンプビット(bit7)を立てて書く
    port.history.clear();
    dev->forceDamp(ch);
    bool dumped = false;
    for (const auto& [addr, data] : port.history) {
        if (addr == 0x00 && data == (0x80 | (1u << ch))) dumped = true;
    }
    CHECK(dumped);
}

TEST_CASE("CAdPcm2610A dumps the channel before keying it on again",
          "[sounddevice][adpcma][choke]")
{
    RecordingPort port;
    auto dev = createCAdPcm(&port, 8000000, DEVICE_ADPCMA);
    REQUIRE(dev);
    dev->init();

    uint8_t ch = dev->allocCh(nullptr, nullptr, 100);
    REQUIRE(ch != 0xFF);
    dev->noteOn(ch, 100);
    dev->noteOff(ch);

    // 同一chの再割り当て (CRhythmCh の同一ノート再打鍵と同じ経路)
    port.history.clear();
    REQUIRE(dev->assignCh(ch, nullptr, nullptr, 100) == ch);
    dev->noteOn(ch, 100);

    // reg $00 への書き込みが「ダンプ → キーオン」の順で現れること
    int dumpIdx = -1, keyOnIdx = -1;
    for (size_t i = 0; i < port.history.size(); ++i) {
        const auto& [addr, data] = port.history[i];
        if (addr != 0x00) continue;
        if (data == (0x80 | (1u << ch)) && dumpIdx < 0) dumpIdx = static_cast<int>(i);
        if (data == (1u << ch) && keyOnIdx < 0)         keyOnIdx = static_cast<int>(i);
    }
    REQUIRE(dumpIdx >= 0);
    REQUIRE(keyOnIdx >= 0);
    CHECK(dumpIdx < keyOnIdx);
}

TEST_CASE("COPNARhythm does not stop on NoteOff but forceDamp writes the dump bit",
          "[sounddevice][opna][rhythm][choke]")
{
    RecordingPort port;
    auto dev = createCOPNARhythm(&port, 8000000);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    uint8_t ch = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);
    dev->noteOn(ch, 100);

    port.history.clear();
    dev->noteOff(ch);
    for (const auto& [addr, data] : port.history) {
        (void)data;
        CHECK(addr != 0x10);
    }

    port.history.clear();
    dev->forceDamp(ch);
    bool dumped = false;
    for (const auto& [addr, data] : port.history) {
        if (addr == 0x10 && data == (0x80 | (1u << ch))) dumped = true;
    }
    CHECK(dumped);
}

TEST_CASE("COPNARhythm dumps the part before keying it on again",
          "[sounddevice][opna][rhythm][choke]")
{
    RecordingPort port;
    auto dev = createCOPNARhythm(&port, 8000000);
    dev->init();

    HwPatch patch{};
    patch.id = 1;

    uint8_t ch = dev->allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);
    dev->noteOn(ch, 100);
    dev->noteOff(ch);

    port.history.clear();
    REQUIRE(dev->assignCh(ch, nullptr, &patch, 100) == ch);
    dev->noteOn(ch, 100);

    int dumpIdx = -1, keyOnIdx = -1;
    for (size_t i = 0; i < port.history.size(); ++i) {
        const auto& [addr, data] = port.history[i];
        if (addr != 0x10) continue;
        if (data == (0x80 | (1u << ch)) && dumpIdx < 0) dumpIdx = static_cast<int>(i);
        if (data == (1u << ch) && keyOnIdx < 0)         keyOnIdx = static_cast<int>(i);
    }
    REQUIRE(dumpIdx >= 0);
    REQUIRE(keyOnIdx >= 0);
    CHECK(dumpIdx < keyOnIdx);
}

// ================================================================
//  CUnison / CLinearPanDevice (リニアステレオ化) の動的ボイス割当
// ================================================================

// CUnison::queryCh() の事後チェックは mode と同じ基準でなければならない。
// mode に関わらず全チップに isEmpty() を要求すると、減衰中(Releasing)や
// 発音中(Running)のチャンネルしか残っていない状況で必ず割り当てに失敗し、
// allocCh() が「no channel available」を出してノートが落ちる。この誤りを
// 検出する。
TEST_CASE("CLinearPanDevice: allocCh keeps succeeding while channels are releasing "
          "or running (CUnison::queryCh must honor the alloc mode)",
          "[sounddevice][stereo][unison]")
{
    RecordingPort portL, portR;
    auto left  = createCOPLL(&portL, 3579545, 0);
    auto right = createCOPLL(&portR, 3579545, 0);
    left->init();
    right->init();

    CLinearPanDevice dev(left.get(), right.get());
    const uint8_t chs = dev.getChCount();
    REQUIRE(chs > 0);

    HwPatch patch{};
    patch.id = 1;

    // (1) 全チャンネルを使い切る
    std::vector<uint8_t> allocated;
    for (uint8_t i = 0; i < chs; ++i) {
        uint8_t ch = dev.allocCh(nullptr, &patch, 100);
        REQUIRE(ch != 0xFF);
        dev.noteOn(ch, 100);
        allocated.push_back(ch);
    }

    // (2) 全ch Running の状態でも強制奪取(mode=0)で必ず割り当てられること。
    //     findBestCh()の強制奪取候補は「noteOnAgeが最大のch」を選ぶ実装のため、
    //     ageが全て0のままだと候補が1つも立たない。実際の演奏では1msごとの
    //     timerCallback()がageを進めるので、それに相当する分だけ進めておく。
    for (uint32_t t = 1; t <= 4; ++t) dev.timerCallback(t);
    for (int i = 0; i < 4; ++i) {
        uint8_t ch = dev.allocCh(nullptr, &patch, 100);
        REQUIRE(ch != 0xFF);
        dev.noteOn(ch, 100);
    }

    // (3) ノートオフ直後(Releasing、releaseTimerは未経過)でも
    //     mode=1 で割り当てられること
    for (uint8_t ch : allocated) dev.noteOff(ch);
    for (int i = 0; i < static_cast<int>(chs); ++i) {
        uint8_t ch = dev.allocCh(nullptr, &patch, 100);
        REQUIRE(ch != 0xFF);
        dev.noteOn(ch, 100);
    }
}

// CLinearPanDevice は「同じ音を同じ音程で左右に鳴らす」構成のため、
// CUnison のデチューンを適用してはならない。適用されると左右でうなりが
// 生じるうえ、直前の setNoteFine() が書いた音色側のfine tuneが失われる。
TEST_CASE("CLinearPanDevice: noteOn must not detune the two chips nor clobber the "
          "fine tune set by setNoteFine", "[sounddevice][stereo][unison]")
{
    RecordingPort portL, portR;
    auto left  = createCOPLL(&portL, 3579545, 0);
    auto right = createCOPLL(&portR, 3579545, 0);
    left->init();
    right->init();

    ISoundDevice* lRaw = left.get();
    ISoundDevice* rRaw = right.get();
    CLinearPanDevice dev(lRaw, rRaw);

    HwPatch patch{};
    patch.id = 1;
    uint8_t ch = dev.allocCh(nullptr, &patch, 100);
    REQUIRE(ch != 0xFF);

    constexpr int16_t kFine = 24; // 音色側のfine tune [kfs]
    dev.setNoteFine(ch, 60, kFine, true);
    dev.noteOn(ch, 100);

    const ChState* stL = lRaw->getChState(ch);
    const ChState* stR = rRaw->getChState(ch);
    REQUIRE(stL != nullptr);
    REQUIRE(stR != nullptr);
    CHECK(stL->fineFreq == kFine);   // fine tuneが保たれている
    CHECK(stR->fineFreq == kFine);
    CHECK(stL->fineFreq == stR->fineFreq); // 左右で音程が一致している
}
