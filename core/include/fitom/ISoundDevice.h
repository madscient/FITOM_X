#pragma once
// fitom/ISoundDevice.h
// 音源デバイス抽象インターフェース

#include "fitom/IPort.h"
#include "fitom/VoiceData.h"
#include "fitom/VoiceProcessor.h"
#include "fitom/PatchData.h"
#include "fitom/Fnum.h"
#include <cstdint>
#include <string>
#include <array>
#include <vector>

namespace fitom {
class SccWaveRegistry;   // fitom/SccWaveData.h
class PcmBankRegistry;   // fitom/PcmBankData.h
}

namespace fitom {

class IMidiCh;  // forward

// ================================================================
//  チャンネル状態
// ================================================================
struct ChState {
    enum class Status { Empty, Disabled, Assigned, Running, Releasing };

    Status   status    = Status::Empty;
    bool     autoAssign = true;   // false なら findBestCh() の自動割り当て対象外
    IMidiCh* owner     = nullptr;

    HwPatch  hwPatch;             // 現在割り当てられた HW パッチ
    // サンプルベース音源系 (VOICE_PATCH_AWM等) の場合のみ非nullptr。
    // hwPatchとは排他。HwPatchと違い値コピーではなくポインタ参照とする
    // (zonesが可変長のため、noteOnのたびにコピーするコストを避ける。
    //  PatchManagerが所有するSampleZoneBank内の記憶域を指すため、
    //  バンクロード中は寿命が安定している)。
    const SampleZonePatch* samplePatch = nullptr;
    // samplePatchのうち、この発音で鳴らすゾーン。CSoundDevice::assignCh()と、
    // 発音の準備中のsetNoteFine()がノートとベロシティから選び、発音中は変えない。
    // 鳴っている波形は差し替えられないので、音程・音量の校正値もその波形の
    // ゾーンのものを使い続ける。
    const SampleZone* sampleZone = nullptr;
    // assignCh() に渡された SwPatch のキャッシュ(値コピー)。hwPatch と
    // 異なりポインタ元(PatchManagerのSwBank)の寿命が短命な呼び出しの
    // 場合もあるため、VoiceProcessor::onVolumeChange() 用に sw/swOp を
    // ここへ保持しておく(setVolume/setExpression が
    // FmVoice を再構築するのに必要)。
    SwPatch  swPatch;
    VoiceProcessor proc;          // SW パラメータ処理エンジン

    uint8_t  lastNote  = 0xFF;
    int16_t  fineFreq  = 0;       // kfs単位 (1半音=64ステップ、docs/design/terminology.md「単位: kfs (KF Step)」参照)
    uint16_t noteOnAge = 0;       // 古いチャンネルを奪う優先度
    // ノートオン(CSoundDevice::noteOn())が呼ばれるたびに単調増加する
    // シーケンス番号。sounding/velocityは現在値のスナップショットに過ぎず、
    // 同一ベロシティでの再トリガー(ボイススチールによる同一チャンネル上の
    // 連続ノートオン)を区別できないため、チャンネルレベルメーター(GUI)が
    // 「本当にノートオンが起きたか」をフレーム間差分で検出するために使う。
    uint32_t noteOnSeq = 0;

    struct Fnum {
        uint8_t  block = 0;
        uint16_t fnum  = 0;
    } lastFnum;

    uint8_t  velocity   = 100;
    uint8_t  volume     = 127;
    uint8_t  expression = 127;
    int8_t   panpot     = 0;    // -64..+63
    bool     sustain    = false;

    // dirty flag: セッターが新値を検出したら立て、実際にレジスタへ
    // 反映した時点(updateVolExp/updatePanpot/updateSustain呼び出し後)で
    // クリアする。CInstCh::noteOn() は volume/expression/sustain/panpot を
    // update=false で先に一括設定し、noteOn() の最後でdirtyなものだけ
    // まとめて反映する設計のため、値が変化していないチャンネル
    // (モノフォニックのレガート等) では冗長なレジスタ書き込みが発生しない。
    bool     volDirty     = false; // volume/expression/velocity変更
    bool     panDirty     = false;
    bool     sustainDirty = false;

    uint16_t releaseTimer = 0;  // Releasing フェーズの残り tick 数

    bool isEmpty()     const { return status == Status::Empty; }
    bool isRunning()   const { return status == Status::Running; }
    bool isReleasing() const { return status == Status::Releasing; }
    bool isActive()    const { return status == Status::Running
                                   || status == Status::Releasing; }
    bool isAssigned()  const { return status == Status::Assigned; }
    bool isEnabled()   const { return status != Status::Disabled; }

    void init() {
        status       = Status::Empty;
        autoAssign   = true;
        owner        = nullptr;
        lastNote     = 0xFF;
        fineFreq     = 0;
        noteOnAge    = 0;
        noteOnSeq    = 0;
        releaseTimer = 0;
        velocity     = 100;
        volume       = 127;
        expression   = 127;
        panpot       = 0;
        sustain      = false;
        volDirty     = false;
        panDirty     = false;
        sustainDirty = false;
        swPatch      = SwPatch();
        proc.reset();
    }

    // kReleasingHoldMs: リリースフェーズ保持時間 (ms)
    // 大半の FM 音色で 2 秒あれば十分消音する
    static constexpr uint16_t kReleasingHoldMs = 2000;

    // wasReleasing: run() 直前が Releasing 状態だったかを記録する。
    // (リリース中の音が残った状態で同一チャンネルに新規ノートオンした場合、
    //  アタック波形が不正になるのを防ぐため、チップドライバの updateKey が
    //  この情報を見て NoteOn 直前に強制ダンプ(RR最大化)するかを判定する)
    //
    // 通常のポリフォニック経路(CSoundDevice::assignCh()経由)では、
    // assign()がstatusをReleasing→Assignedへ書き換えてからrun()が
    // 呼ばれるため、run()側で「直前がReleasingだったか」をstatusから
    // 判定しようとしても、その時点では既にAssignedに上書きされた後で
    // 常にfalseになってしまう(その場合、リリース中のchを再利用するたびに
    // 強制ダンプがスキップされ、前の音のエンベロープがリリース中のまま
    // 次のアタックが乗って、音程だけ滑らかに変化して聞こえる)。
    // そのためassign()側で書き換え前のstatusを見てwasReleasingを確定させ、
    // run()はstatus==Assigned(=assign()経由)の場合はその値を信頼して
    // 上書きしない。assign()を経由しない経路(モノフォニックの自己スティール
    // 等、CInstCh::noteOn()がdevChを直接使い回すケース)ではstatusが
    // Releasing/Runningのまま渡ってくるため、run()側で直接判定する。
    bool wasReleasing = false;
    void assign(IMidiCh* ch) {
        wasReleasing = (status == Status::Releasing);
        owner = ch;
        status = Status::Assigned;
    }
    void run() {
        if (status != Status::Assigned) {
            wasReleasing = (status == Status::Releasing);
        }
        status = Status::Running;
        noteOnAge = 0;
    }
    void release() {
        status       = Status::Releasing;
        releaseTimer = kReleasingHoldMs;
    }
    void free()    { owner = nullptr; status = Status::Empty; proc.reset(); }
    void disable()           { status = Status::Disabled; }
    void enable()            { if (status == Status::Disabled) status = Status::Empty; }
};

// ================================================================
//  ISoundDevice: 純粋仮想インターフェース
// ================================================================
class ISoundDevice {
public:
    virtual ~ISoundDevice() = default;

    // ─── デバイス情報 ───────────────────────────────────────────────────
    virtual uint8_t     getDeviceType() const = 0;
    virtual uint8_t     getChCount()    const = 0;
    virtual IPort*      getPort()             = 0;
    virtual std::string getDescriptor() const = 0;

    // ─── チャンネル割り当て ─────────────────────────────────────────────
    // samplePatch: サンプルベース音源系 (VOICE_PATCH_AWM等) 用。
    // hwPatchとは排他 (通常のFMオペレータ系チップはnullptrのまま呼ぶ)。
    // vel/swPatch: VoiceProcessor::onNoteOn()をupdateVoice()より前に呼ぶ
    // ために受け取る。updateVoice()はキャリア側ベロシティ補正値
    // (velAR/velDR/velSL/velRR/velSR)を書くので、その前に計算が済んで
    // いなければならない(docs/design/voice-processor.md「呼び出しの順序」参照)。
    virtual uint8_t allocCh(IMidiCh* owner, const HwPatch* patch, uint8_t vel,
                             const SwPatch* swPatch = nullptr,
                             const SampleZonePatch* samplePatch = nullptr) = 0;
    virtual uint8_t assignCh(uint8_t ch, IMidiCh* owner, const HwPatch* patch, uint8_t vel,
                              const SwPatch* swPatch = nullptr,
                              const SampleZonePatch* samplePatch = nullptr) = 0;
    // queryCh: 空きチャンネルを選ぶ。mode=1 は空き/Releasing のみ、
    // mode=0 は Running の強制奪取も含む。チップドライバはオーバーライドして
    // デバイス固有のチャンネル制約を課す。
    virtual uint8_t queryCh(IMidiCh* owner, const HwPatch* patch, int mode)    = 0;
    // releaseCh は noteOff に内包されている (noteOff 後に呼んでも何もしない)
    virtual void    releaseCh(uint8_t ch)                                       = 0;
    virtual void    enableCh(uint8_t ch, bool enable)                       = 0;
    virtual uint8_t getAvailableChs() const                                 = 0;

    // ─── 発音制御 ───────────────────────────────────────────────────────
    virtual void noteOn(uint8_t ch, uint8_t vel)                            = 0;
    virtual void noteOff(uint8_t ch)                                        = 0;

    // ch が今も owner の発音として有効か確認する (Running/Releasing かつ owner 一致)。
    // Sostenuto の遅延 NoteOff 等、保持していたチャンネル参照が
    // ボイススティールで別の発音に再利用されていないかの確認に使う。
    virtual bool isChOwnedBy(uint8_t ch, const IMidiCh* owner) const = 0;

    // フォースダンプ: 発音中チャンネルを強制的に急速減衰させる。
    // CC#120 (All Sound Off) から呼ばれる。noteOff とは異なり、
    // EG のリリースレートを一時的に最大化してから release() する。
    // デフォルト実装: 単に noteOff() を呼ぶ (EG を持たないデバイス向け)。
    // FM 系チップは各ドライバでオーバーライドし、RR を最大値に書いてから
    // noteOff() を呼ぶことで通常のリリースより速く消音する。
    virtual void forceDamp(uint8_t ch) { noteOff(ch); }

    // マスターピッチ変更通知。基底のデフォルトは何もしない。
    // CMultiDevice(CSpanDevice/CUnison)は束ねている各chipへ伝播させるよう
    // オーバーライドする。CSoundDeviceはFnumTableキャッシュ破棄+再計算のため
    // 独自にoverrideする。
    virtual void onMasterPitchChanged(double /*pitchHz*/) {}

    // ─── パラメータ設定 ─────────────────────────────────────────────────
    virtual void setVoice(uint8_t ch, const HwPatch& patch, bool update = true)  = 0;
    virtual void setNoteFine(uint8_t ch, uint8_t note, int16_t fine, bool update = true) = 0; // fine: kfs単位
    virtual void setVolume(uint8_t ch, uint8_t vol, bool update = true)     = 0;
    virtual void setVelocity(uint8_t ch, uint8_t vel, bool update = true)   = 0;
    virtual void setExpression(uint8_t ch, uint8_t exp, bool update = true) = 0;
    virtual void setPanpot(uint8_t ch, int8_t pan, bool update = true)      = 0;
    virtual void setSustain(uint8_t ch, bool sus, bool update = true)       = 0;

    // CC#1 Modulation: LFR=0 の音色のみ CC#1 駆動 LFO が作用する。
    // cc1: MIDI CC#1 の値 (0-127)。maxDepth: RPN#5 由来の最大デプス。
    virtual void setCC1Modulation(uint8_t ch, uint8_t cc1, int16_t maxDepth) = 0;

    // CC#77: ソフトウェアLFO Depthの演奏時補正(音色固有LFO、
    // sw.LFR>0のケース専用)。発音中のノートにも即座に反映される。
    // cents: 音色の depthCents に加算するオフセット[セント]。0=補正なし。
    virtual void setLfoDepthOverride(uint8_t ch, int16_t cents) = 0;

    // ─── ChState への直接アクセス (VoiceProcessor::onNoteOn 等で使用) ───────
    // CMultiDevice (CSpanDevice/CUnison) 経由の場合、グローバルch→
    // ローカルchへの変換を行った上で実チップの ChState を返す。
    virtual ChState*       getChState(uint8_t ch)       = 0;
    virtual const ChState* getChState(uint8_t ch) const = 0;

    // ─── ステレオ定位 (チャンネルレベルメーターのL/R分割表示用) ────────────
    // このデバイス自身が「1つのステレオデバイス」として左右の定位を持つ場合、
    // chごとのL/Rゲイン(0.0-1.0、大きい側が1.0になるよう正規化)をout引数へ
    // 書いてtrueを返す。現状の実装は CLinearPanDevice (物理的にL/Rへ固定
    // 配線された同一チップ2台を束ねたもの) のみ。
    // false を返した場合、呼び出し元はチップ自身のパン能力
    // (FITOMConfig::getChipPanType()) と ChState::panpot から定位を求める。
    virtual bool getStereoGains(uint8_t /*ch*/, float& /*gainL*/, float& /*gainR*/) const {
        return false;
    }

    // ソフトLFO (VoiceProcessor::onTick) の変調結果を反映するための公開API。
    // CInstCh/CRhythmCh いずれの経路でも CSoundDevice::timerCallback() が
    // 内部で自動的に呼び出す。呼び出し側のチャンネルが独自に onTick を
    // 回すと二重tickになる。
    virtual void updateTL(uint8_t ch, uint8_t op, uint8_t tl) = 0;


    // ─── HW LFO (チップ内蔵 LFO) ────────────────────────────────────────
    // AM/PMどちらとして効くかは、そのチャンネルに現在割り当てられている
    // ボイス自身のAMS/PMS感度パラメータで決まる(enablePM/enableAM参照)。
    // Depth/Rateはチップ内に1系統しかない共有リソースのため、AM用/PM用に
    // 分ける意味が無く、単一のsetLFODepth/setLFORateにしている。
    virtual void enablePM(uint8_t ch, bool on)              {}
    virtual void enableAM(uint8_t ch, bool on)              {}
    virtual void setLFODepth(uint8_t ch, uint8_t dep)       {}
    virtual void setLFORate(uint8_t ch, uint8_t rate)       {}

    // ─── 特定チップのみ有効なオプショナルインターフェース ──────────────────
    // CSCC (SCC/SCCP) のみ: 波形テーブルレジストリを注入する
    virtual void setWaveRegistry(const SccWaveRegistry* /*reg*/) {}
    // ADPCM系 (CAdPcmBase 派生) のみ: PCMバンクレジストリを注入・初期化する
    virtual void setPcmRegistry(const PcmBankRegistry* /*reg*/, int /*bankNo*/ = 0) {}
    // バンク切り替えを持つチップ (AY8930の拡張モード等) のみ:
    // レジスタダンプ用に、バンクを分離した内部シャドウを返す。
    // これらのチップは同一の8bitアドレスがバンクによって別の意味を持つため、
    // 8bitアドレスだけをキーにするHWPortのシャドウでは表現できない。
    // false を返したチップはHWPort側のシャドウがそのまま使われる。
    virtual bool getBankedRegisterView(std::vector<uint8_t>& /*out*/) const { return false; }
    virtual void initPcmData() {}

    // ─── 直接レジスタアクセス ───────────────────────────────────────────
    virtual void    setReg(uint16_t reg, uint8_t data, bool forceWrite = false) = 0;
    virtual uint8_t getReg(uint16_t reg) const                                  = 0;
    virtual void    flush()                                                     {}

    // ─── ライフサイクル ─────────────────────────────────────────────────
    virtual void reset() = 0;
    virtual void init()  = 0;

    // ─── コールバック ───────────────────────────────────────────────────
    virtual void pollingCallback()             {}
    virtual void timerCallback(uint32_t tick)  = 0;

    // ─── モニタリング ───────────────────────────────────────────────────
    virtual const HwPatch* getCurrentPatch(uint8_t ch) const   = 0;
    virtual uint8_t        getCurrentNote(uint8_t ch)  const   = 0;
};

// ================================================================
//  CSoundDevice: ISoundDevice の共通実装基底クラス
//  チップドライバはこれを継承する。
// ================================================================
class CSoundDevice : public ISoundDevice {
public:
    CSoundDevice(uint8_t deviceType, uint8_t maxChs, IPort* port,
                 int fnumMaster, int fnumDivide,
                 int noteOffset = FNUM_OFFSET,
                 FnumTableType fnumType = FnumTableType::Fnumber,
                 int regSize = 0);
    ~CSoundDevice() override;

    // ─── ISoundDevice 実装 ──────────────────────────────────────────────
    uint8_t     getDeviceType() const override { return deviceType_; }
    uint8_t     getChCount()    const override { return maxChs_; }
    IPort*      getPort()             override { return port_; }
    std::string getDescriptor() const override;

    uint8_t allocCh(IMidiCh* owner, const HwPatch* patch, uint8_t vel,
                     const SwPatch* swPatch = nullptr,
                     const SampleZonePatch* samplePatch = nullptr) override;
    uint8_t assignCh(uint8_t ch, IMidiCh* owner, const HwPatch* patch, uint8_t vel,
                      const SwPatch* swPatch = nullptr,
                      const SampleZonePatch* samplePatch = nullptr) override;
    uint8_t queryCh(IMidiCh* owner, const HwPatch* patch, int mode) override;
    void    releaseCh(uint8_t ch) override;

    // 1パス走査でベストチャンネルを選択する内部実装
    // (allocCh / queryCh はこれを呼ぶ)
    uint8_t findBestCh(IMidiCh* owner, const HwPatch* patch,
                       bool allowSteal) const noexcept;
    void    enableCh(uint8_t ch, bool enable) override;
    uint8_t getAvailableChs() const override;

    void noteOn(uint8_t ch, uint8_t vel) override;
    void noteOff(uint8_t ch) override;
    bool isChOwnedBy(uint8_t ch, const IMidiCh* owner) const override;

    void setVoice(uint8_t ch, const HwPatch& patch, bool update = true) override;
    void setNoteFine(uint8_t ch, uint8_t note, int16_t fine, bool update = true) override; // fine: kfs単位
    void setVolume(uint8_t ch, uint8_t vol, bool update = true) override;
    void setVelocity(uint8_t ch, uint8_t vel, bool update = true) override;
    void setExpression(uint8_t ch, uint8_t exp, bool update = true) override;
    void setPanpot(uint8_t ch, int8_t pan, bool update = true) override;
    void setSustain(uint8_t ch, bool sus, bool update = true) override;
    void setCC1Modulation(uint8_t ch, uint8_t cc1, int16_t maxDepth) override;
    void setLfoDepthOverride(uint8_t ch, int16_t cents) override;
    void onMasterPitchChanged(double pitchHz) override;

    void    setReg(uint16_t reg, uint8_t data, bool forceWrite = false) override;
    uint8_t getReg(uint16_t reg) const override;

    void reset() override;
    void timerCallback(uint32_t tick) override;

    const HwPatch* getCurrentPatch(uint8_t ch) const override;
    uint8_t        getCurrentNote(uint8_t ch)  const override;

    // ─── ChState への直接アクセス ───────────────────────────────────────
    ChState* getChState(uint8_t ch) override {
        return (ch < maxChs_) ? &chState_[ch] : nullptr;
    }
    const ChState* getChState(uint8_t ch) const override {
        return (ch < maxChs_) ? &chState_[ch] : nullptr;
    }

protected:
    // ─── チップ固有の実装 (純粋仮想) ────────────────────────────────────
    virtual void updateVoice(uint8_t ch)                      = 0;
    virtual void updateFreq(uint8_t ch, const ChState::Fnum* fnum = nullptr) = 0;
    virtual void updateVolExp(uint8_t ch)                     = 0;
    virtual void updatePanpot(uint8_t ch)                     = 0;
    virtual void updateSustain(uint8_t ch)                    = 0;
    virtual void updateKey(uint8_t ch, bool keyOn)            = 0;
    // updateTL は ISoundDevice 側で public に宣言している
    virtual void updateFnumber(uint8_t ch, bool forceWrite = true);

    // ─── キャリアオペレータ判定 ─────────────────────────────────────────
    // op(0-3) がキャリア(音を出すオペレータ)かどうかを返す。
    // VoiceProcessor::onNoteOn/onVolumeChange へ渡すキャリアマスクの計算に
    // 使う (VoiceProcessor自身はhw.ALGの意味・キャリア規則を知らないため、
    // チップドライバ側がこのメソッドで教える設計)。
    // デフォルト実装はOPN/OPM互換の標準8アルゴリズムテーブル(kCarrierMask、
    // hw.ALG&7で参照)。キャリア規則が異なるチップ(OPL系2op/4op、OPLL等)は
    // オーバーライドすること (しないとキャリアopがvol/exp/vel/VTLの
    // 影響を受けなくなる)。
    virtual bool isCarrierOp(uint8_t ch, int op) const;

    // isCarrierOp() を op=0-3 全てについて評価し、ビットマスクにまとめる
    // (VoiceProcessor::onNoteOn/onVolumeChangeへそのまま渡せる形)。
    uint8_t computeCarrierMask(uint8_t ch) const {
        uint8_t mask = 0;
        for (int op = 0; op < 4; ++op)
            if (isCarrierOp(ch, op)) mask |= static_cast<uint8_t>(1u << op);
        return mask;
    }

    // ChState (hwPatch/samplePatch/swPatch キャッシュ) から
    // VoiceProcessor::onNoteOn/onVolumeChange 用の FmVoice を再構築する。
    // samplePatch使用中(PCM系)はhw/hwOpを既定値(TL=0)のままにする。
    // 呼び出し元は ch < maxChs_ を保証すること。
    FmVoice buildVoiceForCh(uint8_t ch) const {
        const auto& s = chState_[ch];
        FmVoice v;
        if (!s.samplePatch) {
            v.hw = s.hwPatch.hw;
            for (int op = 0; op < 4; ++op) v.hwOp[op] = s.hwPatch.hwOp[op];
        }
        v.sw = s.swPatch.sw;
        for (int op = 0; op < 4; ++op) v.swOp[op] = s.swPatch.swOp[op];
        return v;
    }

    // ─── サンプルベース音源系(SampleZonePatch)へのSwPatch適用 ──────────
    // assignCh()のsamplePatch分岐でVoiceProcessor::onNoteOn()を呼ぶか。
    // 既定false(呼ばない)。effectiveTL()のみ(または
    // その一部)で音量を決める設計のチップのみtrueにオーバーライドする。
    // AWMは実機のLFO/VIBレジスタ・波形バイナリ側の設定と整合させる設計が
    // 別途必要なため対象外(docs/design/patch-resolution.md「サンプル系」参照)。
    virtual bool usesVoiceProcessorForSamplePatch() const { return false; }

    // 上記がtrueの場合にonNoteOn()へ渡すvolume。既定はs.volume(実際の
    // CC7値)。MIDI Volumeをチャンネル毎ではなく全ch共通の別レジスタへ
    // 集約する設計のチップ(CAdPcm2610A)は、per-channel effectiveTL計算
    // からVolumeを除外するため127(中立値)を返すようオーバーライドする。
    virtual uint8_t sampleVoiceProcessorVolume(uint8_t ch) const {
        return (ch < maxChs_) ? chState_[ch].volume : 127;
    }

    // ─── Fnum 計算 ──────────────────────────────────────────────────────
    virtual ChState::Fnum getFnumber(uint8_t ch, int16_t offset = 0) const; // offset: kfs単位

    // 指定Hzを直接Fnum/Blockに変換する (FnumTableType::Fnumber専用)。
    // getFnumber()のノートテーブル経由と異なり、任意のHz値を直接指定できる。
    // OPN ch2 FXモード「固定周波数」等で使用する。
    ChState::Fnum getFnumberFromHz(double hz) const;

    // ─── 共有リソース ───────────────────────────────────────────────────
    uint8_t         deviceType_;
    uint8_t         maxChs_;
    uint8_t         opCount_;
    IPort*          port_;
    // maxChs_と同数だけ確保する(コンストラクタでresize)。固定長配列
    // (MAX_CHS)にすると、MAX_CHSより多いチャンネル数を要求するチップ
    // (OPL4 AWM = 24ch)で配列サイズとmaxChs_が食い違い範囲外アクセスに
    // なるため、チップごとに実際に必要な数だけ確保する。
    std::vector<ChState> chState_;
    uint8_t*        regBak_;    // レジスタバックアップ
    size_t          regSize_;

    const uint16_t* fnumTable_;
    int             fnumMaster_;
    int             fnumDivide_;     // コンストラクタで設定
    FnumTableType   fnumType_;       // コンストラクタで設定
    int             noteOffset_;
    uint8_t         priorCh_;   // 次に奪うチャンネルのヒント

    // キャリアマスク (アルゴリズム → キャリア OP ビットマスク)
    static const uint8_t kCarrierMask[8];
};

} // namespace fitom
