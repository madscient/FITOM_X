// fitom/OPM_new.cpp
// COPM / COPP / COPZ チップドライバ
//
// 主な差異 (OPN との比較):
//   - 8ch
//   - 独自 GetFnumber (KeyCode テーブル使用)
//   - DT2 / NFQ / AMS / PMS (HW LFO)
//   - HW LFO は LFORESOURCE で管理 (チップ全体で1リソース)
//   - OPZ: WS / DT3 / REV / EGS / FIX (FmChipExt)

#include "fitom/ISoundDevice.h"
#include "fitom/FITOMdefine.h"
#include "fitom/VolumeUtils.h"
#include "fitom/Log.h"
#include <cmath>

namespace fitom {

// ================================================================
//  COPM
// ================================================================
class COPM : public CSoundDevice {
public:
    // masterClock: ポートが報告するクロック。0なら標準のクロックを使う。
    explicit COPM(IPort* port, int masterClock = 0, uint8_t devId = DEVICE_OPM)
        : CSoundDevice(devId, 8, port,
                       0, 0,           // fnumMaster/Divide: OPM は独自計算
                       -61,            // origin note O4C+
                       FnumTableType::Fnumber,
                       0x100)
        , lfoDepth_(0), lfoRate_(0)
        , masterClock_(masterClock > 0 ? masterClock : kDefaultClock)
    {
        opCount_ = 4;
        masterTune_ = computeMasterTune(440.0); // デフォルト A4=440Hz
    }

    std::string getDescriptor() const override { return "OPM (YM2151) 8ch"; }

    void init() override {
        setReg(0x01, 0x00, true);
        setReg(0x14, 0x00, true);
    }

    void reset() override {
        CSoundDevice::reset();
        for (int i = 0x20; i < 0xFF; ++i) setReg(static_cast<uint16_t>(i), 0, true);
        for (auto& v : lfoSens_) v = 0;
        // LFOのRate/Depthも、控えと同じ0をチップへ書く(書かないと、控えだけが
        // 0に戻り、次にCC#14/#15で0を送っても同値として省かれ古い値が残る)。
        setReg(0x18, 0x00, true);
        setReg(0x19, 0x80, true); // PMDラッチ
        setReg(0x19, 0x00, true); // AMDラッチ
        lfoDepth_ = 0; lfoRate_ = 0;
    }

protected:
    // OPM 専用 F-number 計算 (KeyCode / KeyFraction 方式)
    ChState::Fnum getFnumber(uint8_t ch, int16_t offset = 0) const override {
        ChState::Fnum ret;
        const auto& s = chState_[ch];
        if (s.lastNote >= 128) return ret;

        int16_t lfoOffset = s.proc.channelLfoActive() ? s.proc.channelLfoValue() : 0;
        int32_t idx = static_cast<int32_t>(s.lastNote) * 64
                    + (noteOffset_ * 64) / 12
                    + masterTune_
                    + s.fineFreq + offset + lfoOffset;

        // 除算でオクターブを直接求める (ループ方式はオーバーフロー時に誤る)
        int oct = idx / 768;
        idx %= 768;
        if (idx < 0) { --oct; idx += 768; }

        if (oct >= 0 && oct < 8) {
            ret.block = static_cast<uint8_t>(oct);
            ret.fnum  = static_cast<uint16_t>(
                (kKeyCode[idx >> 6] << 6) | (idx & 0x3F));
        }
        return ret;
    }

    void updateVoice(uint8_t ch) override {
        const auto& s = chState_[ch];
        const HwPatch& p = s.hwPatch;

        // FB / ALG (L/R は updatePanpot で設定するため上位2bit は保持)
        uint8_t r20 = (getReg(static_cast<uint16_t>(0x20 + ch)) & 0xC0)
                    | ((p.hw.FB & 7) << 3) | (p.hw.ALG & 7);
        setReg(static_cast<uint16_t>(0x20 + ch), r20);
        lfoSens_[ch] = 0;   // HW LFO disable
        writeLfoSens(ch);

        for (int i = 0; i < 4; ++i) {
            const FmHwOp& o = p.hwOp[kMap[i]];
            const FmChipExt& ex = p.ext;

            // DT1 / MUL
            setReg(static_cast<uint16_t>(0x40 + i * 8 + ch),
                   ((o.DT1 & 7) << 4) | (o.MUL & 0xF));

            // TL: キャリア・モジュレータとも effectiveTL を使う。モジュレータの
            // TLはFMの変調指数そのもので、VTL(vel/exp感度)とオペレータLFOは
            // ここに効かせる必要がある。vol(マスターボリューム)をモジュレータ
            // へ乗せない切り分けはVoiceProcessor側で済んでいる。
            const bool car_opm = isCarrier(ch, kMap[i]);
            setReg(static_cast<uint16_t>(0x60 + i * 8 + ch),
                   effTLToReg(s.proc.effectiveTL(kMap[i])));

            // KSR / AR / FIX
            // 実機YM2151のレジスタ$80-$9Fは KS(2bit,bit7-6) | AR(5bit,bit4-0)
            // で、bit5は未使用(FITOM独自のfixFreqフラグに転用)。ar_opm/
            // dr_opm/sr_opmは既に0-31(5bit)のFmHwOp共通ドメインの値のため、
            // 追加のシフトは不要(シフトすると下位bitが落ちて実効解像度が劣化する)。
            const bool fixFreq = (ex.FIX != 0);
            const uint8_t ar_opm = car_opm ? s.proc.velAR(kMap[i]) : (o.AR & 0x1F);
            setReg(static_cast<uint16_t>(0x80 + i * 8 + ch),
                   ((o.KSR & 3) << 6) | (ar_opm & 0x1F) | (fixFreq ? 0x20 : 0));

            // AM / DR
            const uint8_t dr_opm = car_opm ? s.proc.velDR(kMap[i]) : (o.DR & 0x1F);
            setReg(static_cast<uint16_t>(0xA0 + i * 8 + ch),
                   ((o.AM & 1) << 7) | (dr_opm & 0x1F));

            // DT2 / SR (FmHwOp では SR = OPM の "D2R")
            const uint8_t sr_opm = car_opm ? s.proc.velSR(kMap[i]) : (o.SR & 0x1F);
            setReg(static_cast<uint16_t>(0xC0 + i * 8 + ch),
                   (fixFreq ? 0 : ((o.DT2 & 3) << 6)) | (sr_opm & 0x1F));

            // SL / RR: 実機レジスタ$E0-$FFは D1L(4bit,bit7-4) | RR(4bit,bit3-0)。
            // sl_opm/rr_opmは既に0-15(4bit)のためシフト不要(同上)。
            const uint8_t sl_opm = car_opm ? s.proc.velSL(kMap[i]) : (o.SL & 0xF);
            const uint8_t rr_opm = car_opm ? s.proc.velRR(kMap[i]) : (o.RR & 0xF);
            setReg(static_cast<uint16_t>(0xE0 + i * 8 + ch),
                   ((sl_opm & 0xF) << 4) | (rr_opm & 0xF));
        }

        // ch7: ノイズ有効チェック (ALG_EXT bit = 1 → NFQ を設定)
        if (ch == 7) {
            if (p.ext.ALG_EXT & 1) {
                setReg(0x0F, static_cast<uint8_t>(0x80 | p.hw.NFQ));
            } else {
                setReg(0x0F, 0);
            }
        }

        updatePanpot(ch);
        updateVolExp(ch);
    }

    void updateVolExp(uint8_t ch) override {
        const auto& s = chState_[ch];
        // モジュレータも対象。expressionはVTL経由で変調指数を動かすため、
        // キャリアだけを書き直すと音色側の追従が漏れる。volしか変わって
        // いない場合はモジュレータのTLが不変なのでsetReg()側で弾かれる。
        for (int i = 0; i < 4; ++i) {
            setReg(static_cast<uint16_t>(0x60 + i * 8 + ch),
                   effTLToReg(s.proc.effectiveTL(kMap[i])));
        }
    }

    void updateTL(uint8_t ch, uint8_t op, uint8_t effTL) override {
        setReg(static_cast<uint16_t>(0x60 + kMap[op] * 8 + ch), effTLToReg(effTL));
    }

    void updateFreq(uint8_t ch, const ChState::Fnum* fn) override {
        ChState::Fnum fnum = fn ? *fn : getFnumber(ch);
        uint8_t kc = static_cast<uint8_t>((fnum.block << 4) | (fnum.fnum >> 6));
        uint8_t kf = static_cast<uint8_t>(fnum.fnum << 2);
        setReg(static_cast<uint16_t>(0x28 + ch), kc, false);
        setReg(static_cast<uint16_t>(0x30 + ch),
               static_cast<uint8_t>(kf | (getReg(static_cast<uint16_t>(0x30 + ch)) & 0x03)),
               false);
    }

    void updatePanpot(uint8_t ch) override {
        int8_t pan = chState_[ch].panpot;
        uint8_t chena = (pan > 20) ? 0x80 : (pan < -20) ? 0x40 : 0xC0;
        uint8_t cur = getReg(static_cast<uint16_t>(0x20 + ch)) & 0x3F;
        setReg(static_cast<uint16_t>(0x20 + ch),
               static_cast<uint8_t>(cur | chena), true);
    }

    void updateSustain(uint8_t ch) override {
        const auto& s = chState_[ch];
        const HwPatch& p = s.hwPatch;
        for (int i = 0; i < 4; ++i) {
            if (!isCarrier(ch, kMap[i])) continue; // モジュレータは対象外
            const FmHwOp& o = p.hwOp[kMap[i]];
            uint8_t rr = s.sustain ? 4 : (o.RR & 0xF);
            setReg(static_cast<uint16_t>(0xE0 + i * 8 + ch),
                   static_cast<uint8_t>(((o.SL & 0xF) << 4) | (rr & 0xF)));
        }
    }

    // CC#120 (All Sound Off): 全 OP の RR を最大値にして急速減衰させてから noteOff。
    // (updateKey 内の sustain 再トリガー時ダンプとは別の独立した処理)
    void forceDamp(uint8_t ch) override {
        if (ch >= maxChs_) return;
        const auto& s = chState_[ch];
        if (!s.isActive()) return;
        const HwPatch& p = s.hwPatch;
        for (int i = 0; i < 4; ++i) {
            if (!isCarrier(ch, kMap[i])) continue; // モジュレータは対象外
            const FmHwOp& o = p.hwOp[kMap[i]];
            setReg(static_cast<uint16_t>(0xE0 + i * 8 + ch),
                   static_cast<uint8_t>(((o.SL & 0xF) << 4) | 0xF)); // RR=15
        }
        noteOff(ch);
    }

    void updateKey(uint8_t ch, bool keyOn) override {
        const auto& s = chState_[ch];
        const HwPatch& p = s.hwPatch;
        // リリース中の音が残った状態で同一chに新規ノートオンすると
        // アタック波形が不正になるため、事前に強制ダンプ(RR最大化)する。
        // (MIDI CC#64サステインペダルとは無関係。ポリフォニックchでは
        //  通常NoteOn時点で他chがアサインされるためこの現象は起きない)
        if (keyOn && s.wasReleasing) {
            for (int i = 0; i < 4; ++i) {
                const FmHwOp& o = p.hwOp[kMap[i]];
                setReg(static_cast<uint16_t>(0xE0 + i * 8 + ch),
                       static_cast<uint8_t>(((o.SL & 0xF) << 4) | 0xF));
            }
        }
        if (!keyOn) updateSustain(ch);
        setReg(0x08, static_cast<uint8_t>((keyOn ? 0x78 : 0) | ch), true);
    }

    // ノイズ専用チャンネル (ch7) の優先割り当て
    uint8_t queryCh(IMidiCh* owner, const HwPatch* patch, int mode) override {
        if (patch && (patch->ext.ALG_EXT & 1)) {
            // ノイズ有効 → ch7 専用
            const auto& s7 = chState_[7];
            bool avail = mode ? s7.isEmpty() : s7.isEnabled();
            return avail ? 7 : 0xFF;
        }
        return CSoundDevice::queryCh(owner, patch, mode);
    }

    // HW LFO — チップ全体でRate/Depthは1系統のみの共有リソース(実機の
    // 制約そのもの)だが、チャンネルごとのAMS/PMS感度(reg 0x38+ch)は
    // 独立しているため、複数チャンネルが同時に(異なるAMS/PMS配分で)
    // 参照して構わない。チャンネル間でLFOの所有権を取り合って他chの
    // AMS/PMSビットをクリアすることはしない(複数チャンネルで同時に
    // AMS>0またはPMS>0のボイスを鳴らす正当な使い方を阻害するため)。
    // AM/PMいずれとして効くかは、このチャンネルに現在割り当てられている
    // ボイス自身のAMS/PMS値で決まる(0ならそのチャンネルには実質無効果)。
    void enablePM(uint8_t ch, bool on) override {
        const auto& s = chState_[ch];
        lfoSens_[ch] = static_cast<uint8_t>((lfoSens_[ch] & 0x03)
                     | (on ? ((s.hwPatch.hw.PMS & 7) << 4) : 0));
        writeLfoSens(ch);
    }

    void enableAM(uint8_t ch, bool on) override {
        const auto& s = chState_[ch];
        lfoSens_[ch] = static_cast<uint8_t>((lfoSens_[ch] & 0x70)
                     | (on ? (s.hwPatch.hw.AMS & 3) : 0));
        writeLfoSens(ch);
    }

    // Depth/Rateはチップ内蔵LFOが1系統のみのため、チャンネル引数は
    // 使わない(全チャンネル共通)。PMD/AMDは同じレジスタ0x19を
    // MSBビットで書き分ける2つの独立したラッチだが、AM/PMどちらとして
    // 効くかは各チャンネルのAMS/PMSが決めるため、setLFODepth()は常に
    // 両方のラッチへ同じ値を書き込む。
    void setLFODepth(uint8_t, uint8_t dep) override {
        if (lfoDepth_ == dep) return;
        lfoDepth_ = dep;
        setReg(0x19, static_cast<uint8_t>(0x80 | dep)); // PMDラッチ
        setReg(0x19, static_cast<uint8_t>(dep & 0x7F));  // AMDラッチ
    }
    // LFRQ(レジスタ0x18)はAM/PMで共有の単一レジスタのため、Rateの
    // 設定は1回の書き込みで両方に効く。
    void setLFORate(uint8_t, uint8_t rate) override {
        if (lfoRate_ == rate) return;
        lfoRate_ = rate;
        setReg(0x18, static_cast<uint8_t>(rate << 1));
    }

protected:
    static const uint8_t kMap[4];
private:
    static const uint8_t kKeyCode[12];

    uint8_t  lfoDepth_ = 0, lfoRate_ = 0;
    int16_t  masterTune_ = 0;
    int      masterClock_;

    // $38+ch に書く PMS(b6-4)/AMS(b1-0)。シャドウを読み書きせずドライバが持つ。
    // OPZ の $38+ch は b7/b2 が PMS/AMS の LFO1/LFO2 の窓の選択で、窓ごとに
    // 別の値を持つため、1バイトのシャドウからは読み戻せない。今は常に
    // LFO1 の窓(b7=b2=0)へ書く。
    uint8_t  lfoSens_[8] = {};
    void writeLfoSens(uint8_t ch) {
        setReg(static_cast<uint16_t>(0x38 + ch), lfoSens_[ch]);
    }

    bool isCarrier(uint8_t ch, int op) const {
        uint8_t alg = chState_[ch].hwPatch.hw.ALG & 7;
        return (kCarrierMask[alg] >> op) & 1;
    }

    // VoiceProcessor::effectiveTL() はラウドネス空間 (0=無音,127=最大音量) の
    // 値を返す。実機TLレジスタは減衰量空間 (0=最大音量,127=無音) のため、
    // 書き込み前に必ずこの変換を通す。通さないとベロシティ/ボリューム/
    // エクスプレッションの効きが反転する。
    static uint8_t effTLToReg(uint8_t effTL) {
        return fitom::linear2dB(effTL, RANGE96DB, STEP075DB, 7);
    }

    // masterTune_: note=69(A4) → KC=0x4A(oct4,A), KF=0 になる基準オフセット
    // KC の下位4bitの音名は C#=0,D=1,D#=2,E=4,F=5,F#=6,G=8,G#=9,A=10,A#=12,B=13,C=14
    // (kKeyCode の添字は C# 起点の半音)。note=69, noteOffset=-61 のとき
    //   idx = 69*64 + (-61*64)/12 + (-507) = 4416 - 325 - 507 = 3584
    //   ((-61*64)/12 は 0 方向への切り捨てで -325)
    //   oct = 3584/768 = 4, idx_norm = 512 = 8*64+0
    //   KC = (4<<4)|kKeyCode[8] = (4<<4)|10 = 0x4A = A4
    // kMasterTuneBase は kDefaultClock で鳴らしたときの値。KC/KF が同じなら
    // 音程はクロックに比例するため、クロックの比の分だけ masterTune_ をずらす。
    static constexpr int16_t kMasterTuneBase = -507;
    static constexpr int     kDefaultClock   = 3579545;

    // pitchHz から masterTune_ を計算する
    // 440Hz 基準で ±20Hz (約 ±77cent) の可変範囲
    int16_t computeMasterTune(double pitchHz) const {
        return static_cast<int16_t>(kMasterTuneBase
            + std::round(768.0 * std::log2((pitchHz * kDefaultClock)
                                           / (440.0 * masterClock_))));
    }

    // masterTune_ を更新し、発音中チャンネルの F-number を再計算する
    void onMasterPitchChanged(double pitchHz) {
        masterTune_ = computeMasterTune(pitchHz);
        for (int ch = 0; ch < maxChs_; ++ch)
            if (chState_[ch].isActive())
                updateFnumber(static_cast<uint8_t>(ch), true);
    }
};

const uint8_t COPM::kMap[4]     = {0, 2, 1, 3};
const uint8_t COPM::kKeyCode[12]= {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14};

// ================================================================
//  COPP (OPP = YM2164) — OPM のデバイス ID 違いのみ
// ================================================================
class COPP : public COPM {
public:
    explicit COPP(IPort* port, int masterClock = 0)
        : COPM(port, masterClock, DEVICE_OPP) {}
    std::string getDescriptor() const override { return "OPP (YM2164) 8ch"; }
    void init() override {
        for (int i = 0; i < 8; ++i) setReg(static_cast<uint16_t>(i), 0x10, true);
    }
};

// ================================================================
//  COPZ (OPZ = YM2414) — WS / DT3 / REV / EGS 拡張あり
// ================================================================
class COPZ : public COPM {
public:
    explicit COPZ(IPort* port, int masterClock = 0)
        : COPM(port, masterClock, DEVICE_OPZ) {}
    std::string getDescriptor() const override { return "OPZ (YM2414) 8ch"; }
    void init() override {
        for (int i = 0; i < 8; ++i) setReg(static_cast<uint16_t>(i), 0x10, true);
        setReg(0x09, 0x00, true);
        setReg(0x0A, 0x04, true);
        setReg(0x0F, 0x00, true);
        setReg(0x14, 0x70, true);
        setReg(0x15, 0x01, true);
    }

    // OPZ の $20+ch bit6 は OPM の L 出力イネーブルではなくキーオン
    // (updateKey が管理する)ため、ここでは触れない。出力イネーブルは
    // $20 bit7 (R) と $30 bit0 の OR で決まり、L 単独定位を表現する
    // ビットが存在しないため、左寄せは両出力を有効にして扱う
    // (無効にすると $20 bit7=0 と合わせてチャンネルが完全に無音になる)。
    void updatePanpot(uint8_t ch) override {
        int8_t pan = chState_[ch].panpot;
        const bool right = (pan > 20);
        const bool left  = (pan < -20);
        setReg(static_cast<uint16_t>(0x20 + ch),
               static_cast<uint8_t>((getReg(static_cast<uint16_t>(0x20 + ch)) & 0x7F)
                                    | (left ? 0x00 : 0x80)), false);
        setReg(static_cast<uint16_t>(0x30 + ch),
               static_cast<uint8_t>((getReg(static_cast<uint16_t>(0x30 + ch)) & 0xFE)
                                    | (right ? 0x00 : 0x01)), false);
    }

    // キーオンは $20+ch bit6。$08 は OPM 互換のキーオンレジスタとしても
    // 働く(実チップ)一方、チャンネル選択レジスタでもあり、書き込むと
    // $E0-$FF がプリセットメモリから復元される。このため
    //   (1) $08 は必ず先に書く (後に書くとダンプ/サステインで設定した
    //       RR がプリセット値へ戻されてしまう)
    //   (2) $20 への書き込みがキーオンとして解釈されるのは $08 で選択中の
    //       チャンネルに対してのみ
    // という2つの制約があり、$08 → $E0-$FF → $20 の順序は入れ替えられない。
    // 同一チャンネルの再トリガー時に値が変わらずスキップされるのを防ぐため
    // $20 は forceWrite で書く。
    void updateKey(uint8_t ch, bool keyOn) override {
        const auto& s = chState_[ch];
        const HwPatch& p = s.hwPatch;
        setReg(0x08, static_cast<uint8_t>((keyOn ? 0x78 : 0) | ch), true);
        if (keyOn && s.wasReleasing) {
            for (int i = 0; i < 4; ++i) {
                const FmHwOp& o = p.hwOp[kMap[i]];
                setReg(static_cast<uint16_t>(0xE0 + i * 8 + ch),
                       static_cast<uint8_t>(((o.SL & 0xF) << 4) | 0xF));
            }
        }
        if (!keyOn) updateSustain(ch);
        setReg(static_cast<uint16_t>(0x20 + ch),
               static_cast<uint8_t>((getReg(static_cast<uint16_t>(0x20 + ch)) & 0xBF)
                                    | (keyOn ? 0x40 : 0x00)), true);
    }

    void updateVoice(uint8_t ch) override {
        const HwPatch& p = chState_[ch].hwPatch;
        // OPZ 固有: WS / DT3 を最初に書く
        for (int i = 0; i < 4; ++i) {
            const FmHwOp& o = p.hwOp[kMap[i]];
            setReg(static_cast<uint16_t>(0x40 + i * 8 + ch),
                   static_cast<uint8_t>(0x80 | ((o.WS & 7) << 4) | (o.DT3 & 0xF)));
            // REV(Reverberation)/EGS(EG bias): FmHwOp のオペレータ単位の
            // フィールドから書く。bit5(0x20)は旧FITOMが固定値として書いていた
            // ものをそのまま立てる。REV は $C0 の裏レジスタでは3bit 幅しか無い。
            setReg(static_cast<uint16_t>(0xC0 + i * 8 + ch),
                   static_cast<uint8_t>(((o.EGS & 0x3) << 6) | (o.REV & 0x7) | 0x20));
        }
        COPM::updateVoice(ch); // 共通部分を呼ぶ
    }
    // kMap は COPM::kMap (protected) をそのまま継承して使う
};

} // namespace fitom

namespace fitom {
std::unique_ptr<ISoundDevice> createCOPM(IPort* p, int masterClock) { return std::make_unique<COPM>(p, masterClock); }
std::unique_ptr<ISoundDevice> createCOPP(IPort* p, int masterClock) { return std::make_unique<COPP>(p, masterClock); }
std::unique_ptr<ISoundDevice> createCOPZ(IPort* p, int masterClock) { return std::make_unique<COPZ>(p, masterClock); }

// ================================================================
//  フォールバック受け入れ判定
// ================================================================
namespace {
// OPZ/OPZ2専用の拡張パラメータ (REV/EGS/DT3/WS) が実際に使用されて
// いないかを判定する。全て未使用(デフォルト値)ならOPM等価として
//安全に再生できる。
bool usesOpzExtensions(const HwPatch& patch) {
    for (int i = 0; i < 4; ++i) {
        const FmHwOp& o = patch.hwOp[i];
        if (o.REV != 0 || o.EGS != 0 || o.DT3 != 0 || o.WS != 0) return true;
    }
    return false;
}
} // namespace

// COPM (VOICE_PATCH_OPM): OPZ/OPZ2形式の音色データを再生できるか。
// OPZ拡張パラメータ(REV/EGS/DT3/WS)が未使用の場合のみ安全
// (使用中の場合、それらのパラメータが表現する音の違いが失われるため
//  フォールバックを許可しない)。
bool copmAcceptsFallback(uint8_t sourceVoicePatchType, const HwPatch& patch) {
    if (sourceVoicePatchType != VOICE_PATCH_OPZ && sourceVoicePatchType != VOICE_PATCH_OPZ2)
        return false;
    return !usesOpzExtensions(patch);
}

// COPZ (VOICE_PATCH_OPZ): OPM形式は常に安全に再生できる (OPM由来の音色
// データはOPZ拡張フィールドを一切使わないため、単なる上位互換として動作)。
// OPZ2形式は同一の拡張フィールド構成のため常に安全。
bool copzAcceptsFallback(uint8_t sourceVoicePatchType, const HwPatch& /*patch*/) {
    return sourceVoicePatchType == VOICE_PATCH_OPM || sourceVoicePatchType == VOICE_PATCH_OPZ2;
}

// COPZ2相当も同様 (現状OPZと同一クラスのため同じ判定)。
bool copz2AcceptsFallback(uint8_t sourceVoicePatchType, const HwPatch& /*patch*/) {
    return sourceVoicePatchType == VOICE_PATCH_OPM || sourceVoicePatchType == VOICE_PATCH_OPZ;
}

} // namespace fitom
