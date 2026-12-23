#pragma once
// fitom/MidiCh.h
// MIDI チャンネル処理クラス

#include "fitom/FITOMdefine.h"
#include "fitom/PatchData.h"
#include "fitom/PatchManager.h"
#include "fitom/VoiceProcessor.h"
#include "fitom/ISoundDevice.h"
#include "fitom/DrumData.h"
#include <cstdint>
#include <string>
#include <array>
#include <vector>

namespace fitom {

class CFITOM;
class PatchManager;

// GUI モニタリング用: 現在発音中の1ノート(ポリフォニー表示向け)。
// 同一ノート番号が複数レイヤーで鳴っていても、getActiveNotes()側で
// ノート番号ごとに1件へ集約する(velocityは代表として先頭レイヤーの値)。
struct ActiveNoteInfo {
    uint8_t note;
    uint8_t velocity;
};

// ================================================================
//  IMidiCh: MIDI チャンネルインターフェース
// ================================================================
class IMidiCh {
public:
    virtual ~IMidiCh() = default;

    // チャンネルメッセージ
    virtual void progChange(uint8_t prog)         {}
    virtual void noteOn(uint8_t note, uint8_t vel){}
    virtual void noteOff(uint8_t note)            {}
    virtual void allNoteOff()                      {}
    // CC#120 (All Sound Off): デフォルトは allNoteOff() と同じ。
    // FM 系チャンネル (CInstCh) は forceDamp を使う独自実装でオーバーライドする。
    virtual void allSoundOff()                     { allNoteOff(); }
    virtual void resetAllCtrl()                    {}
    // Scale/Octave Tuning (Universal SysEx) 変更時、CFITOMから全チャンネルに
    // 呼ばれる。発音中の全ノートのピッチ計算をやり直す。
    // デフォルトはno-op (CRhythmCh等、対応不要なチャンネル種別向け)。
    virtual void refreshPitch()                    {}

    // コントロールチェンジ
    virtual void setVolume(uint8_t vol)            {}
    virtual void setExpression(uint8_t exp)        {}
    virtual void setPanpot(uint8_t pan)            {}
    virtual void setPitchBend(uint16_t pb)         {}
    virtual void setSustain(uint8_t sus)           {}
    virtual void setModulation(uint8_t dep)        {}
    virtual void setFootCtrl(uint8_t dep)          {}
    virtual void setBreathCtrl(uint8_t dep)        {}
    virtual void setPortamento(bool on)            {}
    virtual void setPortTime(uint8_t pt)           {}
    // CC#84 Portamento Control (Source Note): 次の NoteOn のグライド元を
    // 明示指定する one-shot コントローラ。モノフォニックチャンネルのみ有効。
    virtual void setPortamentoSource(uint8_t note) {}
    virtual void setLegato(bool leg)               {}
    virtual void setSostenuto(bool sos)            {}
    virtual void setForceDamp(bool fd)             {}
    virtual void bankSelMSB(uint8_t msb)           {}
    virtual void bankSelLSB(uint8_t lsb)           {}

    // CC#14/#15(非標準): HW LFO搭載チップ(OPM/OPZ等)のDepth/Rateを
    // 直接設定する。詳細はCInstCh::hwLfoDepth_のコメント参照。
    virtual void setHwLfoDepth(uint8_t dep)        {}
    virtual void setHwLfoRate(uint8_t rate)        {}

    // CC#76/77/78(GM2 Sound Controller 7/8/9): ソフトウェアLFO
    // (音色固有LFO、sw.LFR>0のケース)のRate/Depth/Delayを演奏時に
    // 補正する。詳細はCInstCh::lfoRateOverride_のコメント参照。
    virtual void setSoftLfoRate(uint8_t rate)      {}
    virtual void setSoftLfoDepth(uint8_t depth)    {}
    virtual void setSoftLfoDelay(uint8_t delay)    {}

    // SysEx(private, 00H 48H 01H, sub-cmd 0x01, target-type 0x00)による
    // HwPatchパラメータオーバーライド。jsonTextが空オブジェクト"{}"の
    // 場合は、指定レイヤーのオーバーライドを解除する(音色本来の値に
    // 戻る)。それ以外はJSONをパースし、現在有効なHwPatchへ差分マージ
    // する。戻り値はJSON構文が正しかったかどうか(対象レイヤーが
    // 存在しない等の理由による無視はtrueのまま扱う、詳細は実装参照)。
    virtual bool mergeHwPatchOverride(uint8_t layer, const std::string& jsonText) { return false; }
    // プログラムチェンジ受信時に呼ばれる。全レイヤーのオーバーライドを
    // 解除する。
    virtual void clearHwPatchOverrides() {}

    // SysEx(private, 00H 48H 01H, sub-cmd 0x02, target-type 0x00)による
    // SwPatch(パフォーマンスパッチ)パラメータオーバーライド。
    // mergeHwPatchOverride()と同じ規約(jsonTextが"{}"なら解除)。
    virtual bool mergeSwPatchOverride(uint8_t layer, const std::string& jsonText) { return false; }
    virtual void clearSwPatchOverrides() {}

    // RPN / NRPN
    virtual void setBendRange(uint8_t range)       {}
    virtual void setFineTune(uint16_t tune)        {}
    virtual void setCoarseTune(uint16_t tune)      {}
    virtual void setRPNRegister(uint16_t reg, uint16_t val)  {}
    virtual void setNRPNRegister(uint16_t reg, uint16_t val) {}
    // CC#96 / #97 (Data Increment / Decrement): reg は現在選択中の
    // RPN/NRPN番号、isNrpn はNRPN選択中かどうか(CC#98/99/100/101で
    // 選択済みの状態、MidiProcessor側が保持する)。選択中のパラメータの
    // 値を1ステップ増減させる。対応しないreg/未選択時は何もしない。
    virtual void dataIncrement(uint16_t reg, bool isNrpn) {}
    virtual void dataDecrement(uint16_t reg, bool isNrpn) {}

    // CC#126 (Mono Mode On) / CC#127 (Poly Mode On)。
    // voicesはMIDI規格上「モノフォニックボイスを割り当てるチャンネル数」
    // だが、本チャンネルは単一MIDIチャンネル内で複数ノートを個別に管理
    // するアーキテクチャのため、複数チャンネルにまたがる割り当ての概念が
    // ない。値に関わらずこのチャンネル自体のモノ/ポリ切替として扱う。
    virtual void setMonoMode(uint8_t voices)       {}
    virtual void setPolyMode()                     {}

    // コールバック
    virtual void timerCallback(uint32_t tick)      = 0;
    virtual void pollingCallback()                 {}
    virtual void midiClockCallback(uint32_t tick)  {}

    // モニタリング
    virtual uint8_t  getLastNote()    const { return 0xFF; }
    virtual uint8_t  getProgramNo()   const { return 0xFF; }
    virtual uint16_t getBankNo()      const { return 0; }
    // CC#0(バンクセレクトMSB): モード選択子。0=通常モード(getBankNo()が
    // PatchBank番号)/0x01-0x6F=直接モード(この値自体がVoicePatchType、
    // getBankNo()がそのVoicePatchType用HwBankインデックス)。詳細は
    // CInstChのbankSelM_コメント参照。CRhythmCh等、この概念を持たない
    // チャンネル種別は既定の0のままでよい。
    virtual uint8_t  getBankSelMSB()  const { return 0; }
    virtual uint8_t  getVolume()      const { return 127; }
    virtual uint8_t  getExpression()  const { return 127; }
    virtual uint8_t  getPanpot()      const { return 64; }
    virtual uint16_t getPitchBend()   const { return 8192; }
    virtual bool     getSustain()     const { return false; }
    virtual uint8_t  getPoly()        const { return 0; }
    // CC#126(M=1)による真のモノフォニックモード中かどうか。
    // getPoly()(パッチ由来のボイス数上限)とは独立した、CC#126/127
    // による実行時モード切替の状態そのもの(GUI等で現在値を表示する
    // 用途向け)。デフォルトはfalse(CRhythmCh等、
    // モノ/ポリの概念を持たないチャンネル種別向け)。
    virtual bool     isMonoMode()     const { return false; }
    // 直近に発音したノートが使用した devices[] インデックス / デバイス側ch。
    // 名前解決 (チップ名文字列・音色名) は行わない。呼び出し側が
    // FITOMConfig/PatchManager (プロファイル情報を保持) を使って解決する。
    virtual uint8_t  getLastDeviceIndex() const { return 0xFF; }
    virtual uint8_t  getLastDevCh()       const { return 0xFF; }
    // 現在発音中の全ノート(キーボードビュー等、ポリフォニー表示向け)。
    // ノート番号の昇順や発音順は規定しない。デフォルトは空(対応不要な
    // チャンネル種別向け)。
    virtual std::vector<ActiveNoteInfo> getActiveNotes() const { return {}; }

    virtual bool isInst()   const { return false; }
    virtual bool isRhythm() const { return false; }
    virtual bool isThru()   const { return false; }
};

// ================================================================
//  PortaCtrl: ポルタメント制御
// ================================================================
class PortaCtrl {
public:
    enum class State { Idle, Running };

    PortaCtrl() = default;

    void start(uint8_t dst)  { end_ = dst; state_ = State::Running; count_ = 0; }
    void setSource(uint8_t s){ start_ = current_ = s; fine_ = 0; }
    void stop()              { state_ = State::Idle; }
    void enable(bool e)      { enabled_ = e; }
    void setSpeed(uint8_t s) { speed_ = s; }
    void update();

    bool    isEnabled()     const { return enabled_; }
    bool    isRunning()     const { return state_ == State::Running; }
    uint8_t getCurrentNote()const { return current_; }
    uint8_t getCurrentFine()const { return fine_; }
    uint8_t getSpeed()      const { return speed_; }

private:
    uint8_t start_   = 0;
    uint8_t end_     = 0;
    uint8_t current_ = 0;
    uint8_t fine_    = 0; // kfs単位 (0-63、1半音未満の端数)
    uint8_t speed_   = 64;
    bool    enabled_ = false;
    State   state_   = State::Idle;
    uint32_t count_  = 0;
};

// ================================================================
//  CInstCh: 通常音色チャンネル
//  マルチレイヤーパッチ対応版
// ================================================================
class CInstCh : public IMidiCh {
public:
    CInstCh(uint8_t ch, CFITOM* parent);
    ~CInstCh() override;

    // ─── チャンネル割り当て ─────────────────────────────────────────
    // ポリフォニー数(poly_)はここでは設定せず、progChange()実行時に
    // 解決されたパッチのデバイスチャンネル数から動的に決定される。
    void setup(PatchManager* pm, CFITOM* fitom);

    // ─── MIDI メッセージ ───────────────────────────────────────────
    void progChange(uint8_t prog) override;
    void noteOn(uint8_t note, uint8_t vel) override;
    void noteOff(uint8_t note) override;
    void allNoteOff() override;   // CC#123
    void allSoundOff() override;  // CC#120: forceDamp で即座に消音
    void resetAllCtrl() override;
    void refreshPitch() override;

    // ─── コントロールチェンジ ──────────────────────────────────────
    void setVolume(uint8_t vol) override;
    void setExpression(uint8_t exp) override;
    void setPanpot(uint8_t pan) override;
    void setPitchBend(uint16_t pb) override;
    void setSustain(uint8_t sus) override;
    void setModulation(uint8_t dep) override;
    void setFootCtrl(uint8_t dep) override;
    void setBreathCtrl(uint8_t dep) override;
    void setPortamento(bool on) override;
    void setPortTime(uint8_t pt) override;
    void setPortamentoSource(uint8_t note) override;
    void setLegato(bool leg) override;
    void setSostenuto(bool sos) override;
    void setForceDamp(bool fd) override;
    void bankSelMSB(uint8_t msb) override;
    void bankSelLSB(uint8_t lsb) override;
    void setHwLfoDepth(uint8_t dep) override;
    void setHwLfoRate(uint8_t rate) override;
    void setSoftLfoRate(uint8_t rate) override;
    void setSoftLfoDepth(uint8_t depth) override;
    void setSoftLfoDelay(uint8_t delay) override;
    bool mergeHwPatchOverride(uint8_t layer, const std::string& jsonText) override;
    void clearHwPatchOverrides() override;
    bool mergeSwPatchOverride(uint8_t layer, const std::string& jsonText) override;
    void clearSwPatchOverrides() override;
    void setBendRange(uint8_t range) override;
    void setFineTune(uint16_t tune) override;
    void setCoarseTune(uint16_t tune) override;
    void setRPNRegister(uint16_t reg, uint16_t val) override;
    void setNRPNRegister(uint16_t reg, uint16_t val) override;
    void dataIncrement(uint16_t reg, bool isNrpn) override;
    void dataDecrement(uint16_t reg, bool isNrpn) override;
    void setMonoMode(uint8_t voices) override;
    void setPolyMode() override;

    // ─── コールバック ──────────────────────────────────────────────
    void timerCallback(uint32_t tick) override;
    void midiClockCallback(uint32_t tick) override;

    // ─── モニタリング ──────────────────────────────────────────────
    uint8_t  getLastNote()   const override;
    uint8_t  getProgramNo()  const override { return programNo_; }
    uint16_t getBankNo()     const override { return bankSelL_; }
    uint8_t  getBankSelMSB() const override { return bankSelM_; }
    uint8_t  getVolume()     const override { return volume_; }
    uint8_t  getExpression() const override { return expression_; }
    uint8_t  getPanpot()     const override { return panpot_; }
    uint16_t getPitchBend()  const override { return pitchBend_; }
    bool     getSustain()    const override { return sustain_; }
    uint8_t  getPoly()       const override { return poly_; }
    bool     isMonoMode()    const override { return mono_; }
    uint8_t  getLastDeviceIndex() const override;
    uint8_t  getLastDevCh()       const override;
    std::vector<ActiveNoteInfo> getActiveNotes() const override;
    bool     isInst()        const override { return true; }

    // 現在のレイヤー数 (GUI モニタリング用)
    int activeLayerCount() const { return resolver_.layerCount(); }

private:
    // ─── ノート履歴 ────────────────────────────────────────────────
    struct NoteHist {
        uint8_t        layerIdx = 0xFF;
        // サンプル系のレイヤーで、重なったゾーンのうちどの重ねを鳴らしているか
        // (SampleZonePatch::zoneLayers の添字)。重ねの無いレイヤーでは0。
        uint8_t        zoneLayer = 0;
        uint8_t        devCh   = 0xFF;
        // 受信したMIDIノート番号。NoteOffの一致判定に使う。
        uint8_t        note    = 0xFF;
        // 実際にデバイスへ渡した(=鳴っている)ノート番号。ToneLayer.transpose
        // とSwPatch.fineTransposeの半音成分を反映済みで、noteとは異なりうる。
        // ピッチ再計算(applyPitchBendToAll)はこちらを使わなければならない
        // (noteの方を渡すと、トランスポーズを持つレイヤー/音色で
        //  ピッチベンドやRPN受信の瞬間に音程が飛ぶ)。
        uint8_t        devNote = 0xFF;
        ISoundDevice*  dev     = nullptr;
        // Sostenuto (CC#66): ペダル押下時に鳴っていたノートに立つフラグ。
        // true の間、MIDI NoteOff が来ても実際の noteOff() を遅延させる。
        bool sostenutoHeld  = false;
        // MIDI NoteOff は来たが sostenutoHeld のため noteOff() を保留中。
        // ペダルが離されたタイミングで実際に noteOff() する。
        bool pendingRelease = false;
        // ボイス数上限スティール用の発音順シーケンス番号。同一NoteOn
        // イベントで生成された全レイヤーのエントリは同じ値を持つ
        // (noteOn()の先頭で1回だけ採番するため)。
        uint32_t seq = 0;
        // SwPatch.fineTransposeの半音未満の端数(kfs単位)。レイヤーごとに
        // 異なりうるためノートごとに保持する。noteOn()以降にピッチベンド
        // やRPNで再計算(applyPitchBendToAll)が走った際、この端数を
        // 取りこぼさないために必要。
        int16_t swFineKfs = 0;
        // 発音した時点のpatchSerial_。モノの次のノートが、このノートの
        // デバイスチャンネルを同じ音色のまま引き継げるかの判定に使う。
        uint32_t patchSerial = 0;
        bool isValid() const { return devCh != 0xFF; }
    };
    // 1チャンネルで同時に鳴らすノートの上限(poly_とCC#126のMの上限)。
    static constexpr int MAX_NOTES = 16;
    // notes_[]の件数。1ノートがレイヤーとサンプル系の重ねの数だけ件数を使うので、
    // ノートの上限より多く持つ。
    static constexpr int MAX_NOTE_ENTRIES = 32;
    std::array<NoteHist, MAX_NOTE_ENTRIES> notes_;
    int timbres_ = 0;   // 現在発音中のレイヤーエントリ数(notes_[]の有効件数)
    uint32_t noteSeq_ = 0;  // enterNote()の発音順を追跡する単調増加カウンタ
    // 次のノートオンから使うHwPatch/SwPatchの選択が変わるたびに増やす
    // (プログラムチェンジ、NRPN 96,3、NRPN 97のhwprog、SwPatchの上書き)。
    // CC#76/78は選択ではなく演奏時のオフセットなので増やさない。
    uint32_t patchSerial_ = 0;

    NoteHist* findNote(uint8_t note, int layerIdx = -1);
    void enterNote(int layerIdx, int zoneLayer, uint8_t devCh, uint8_t note, uint8_t devNote,
                   ISoundDevice* dev, uint32_t seq, int16_t swFineKfs);

    // ボイス数上限(voiceLimit_)によるスティール。noteOn()の先頭で、
    // 新しいノートを受け付ける前に呼ぶ。現在保持中の「ノート」
    // (notes_[]はレイヤー単位のエントリのため、複数レイヤーを持つ
    // 音色は複数エントリになるが、ここではnote番号ごとにユニークな
    // 1ボイスとして数える)が上限に達していれば、発音順が最も古い
    // ノート(seqが最小)が使う全レイヤーを丸ごと解放する。
    // モノフォニックモード(mono_)時は、既存の同一レイヤー内スティール
    // (noteOn()内のmono_分岐)で対応するため、この関数は呼ばれない。
    void stealOldestNoteIfNeeded();

    // NRPN 96,1 (0x3001) + Data Entry MSB受信時の物理チャンネル固定。
    // 「モノフォニック かつ 直接モードで有効なデバイスを選択中」の場合
    // のみ、指定チャンネルがそのデバイスのチャンネル数(スパニングされて
    // いる場合は合算後の値、ISoundDevice::getChCount()が既に反映済み)
    // の範囲内であれば、DVAをバイパスして常にその物理チャンネルへ
    // 割り当てる(phyCh_に設定)。条件を満たさない、または範囲外の場合は
    // 解除状態(phyCh_=127)のままになる。この状態は、新たなNRPN96,1+
    // Data Entry受信(この関数自体)・プログラムチェンジ・バンクセレクト
    // のいずれかで都度クリアされる(呼び出し元がクリアする)。
    void applyPhyChOverride(uint8_t requestedCh);
    // NRPN 97,n (0x3080-0x309F): ToneLayerオーバーライド。
    // 詳細は下記ToneLayerOverrideのコメント参照。
    void applyToneLayerOverride(uint16_t reg, uint16_t val);
    // Sostenuto OFF 時: pendingRelease 中のノートを実際に noteOff() する。
    // ボイススティールで devCh が別の発音に再利用されていないか
    // isChOwnedBy() で確認してから解放する。
    void releaseSostenutoNotes();
    void leaveNote(int histIdx);

    // ─── 内部ヘルパー ──────────────────────────────────────────────
    ISoundDevice* getLayerDevice(int layerIdx) const;
    void applyVolExpToAll();
    void applyPanpotToAll();
    void applyPitchBendToAll();
    void applyLFOToAll();
    // チャンネル全体に共通のピッチオフセット(kfs単位、1半音=64)。
    // ピッチベンド(RPN#0のセンシティビティ込み)+ RPN#1チャンネル
    // ファインチューニング + RPN#2チャンネルコースチューニングの合計。
    // ノートごとに異なる成分(スケールチューニング・SwPatchの端数)は
    // 含まないため、呼び出し側で加算する。noteOn()・applyPitchBendToAll()・
    // ポルタメント更新の3経路が同じ値を使うための共通実装。
    int16_t commonFineKfs() const;
    // Scale/Octave Tuning (Universal SysEx) のノート別オフセット(kfs単位)。
    int16_t scaleTuningKfs(uint8_t note) const;

    // ─── MIDI チャンネル状態 ───────────────────────────────────────
    uint8_t  ch_;
    uint8_t  programNo_  = 0;
    // CC#0: モード選択子。
    //   0        : 通常モード (bankSelL_ が PatchBank番号)
    //   0x01-0x6F: 直接モード (この値自体が VoicePatchType、
    //              bankSelL_ がそのVoicePatchType用のHwBankインデックス)
    //   0x78/0x79: MidiProcessor層で消費済み。ここには現れない
    //              (GM2リズム/メロディ切替)。
    uint8_t  bankSelM_   = 0;
    // CC#32: bankSelM_の値によって意味が変わる (上記参照)。
    //   通常モード時: PatchBank番号
    //   直接モード時: HwBankインデックス
    uint8_t  bankSelL_   = 0;
    uint8_t  volume_     = 100;
    uint8_t  expression_ = 127;
    uint8_t  panpot_     = 64;
    uint16_t pitchBend_  = 8192;
    uint8_t  bendRange_  = 2;
    uint16_t tuning_     = 8192;      // RPN#1 Channel Fine Tuning (14bit, center=0x2000, ±100cents)
    uint16_t coarseTune_ = 8192;      // RPN#2 Channel Coarse Tuning (MSBのみ有効, center=0x40, ±64semitones)
    bool     sustain_    = false;
    bool     legato_     = false;
    bool     sostenuto_  = false;
    // CC#84: 次の NoteOn のグライド元ノート (one-shot, 0xFF=未指定)
    uint8_t  portaSourceNote_ = 0xFF;
    bool     forceDamp_  = false;
    uint8_t  poly_       = 1;
    // 実効ボイス数上限。progChange()実行時、voiceLimitOverride_==falseなら
    // poly_と同じ値に初期化される。CC#126(Mono Mode On, M>=2 または M=0)
    // で明示的に上書きでき、CC#127(Poly Mode On)で解除されpoly_に戻る。
    // mono_==trueの間は参照されない(noteOn()内の既存のモノ処理が別途
    // 優先される)。
    uint8_t  voiceLimit_ = 1;
    // trueの間、progChange()によるpoly_再計算時もvoiceLimit_を上書き
    // しない(CC#126で明示指定した値をパッチ切替後も維持する。MIDI規格上
    // チャンネルモードメッセージはプログラムチェンジで暗黙にリセット
    // されないため)。
    bool     voiceLimitOverride_ = false;
    bool     mono_       = false;
    // CC#1(モジュレーション)。ソフトウェアLFO(setCC1Modulation経由の
    // ピッチ揺れ)専用。ハードウェアLFO(HW LFO搭載チップの
    // enablePM/setLFODepth等、CC#14/#15)には関与しない。
    uint8_t  pmDepth_        = 0;
    int16_t  modDepthRange_  = 32; // RPN#5: CC#1=127 時の最大デプス [Fnum steps]
    // CC#14/#15(非標準)。HW LFO搭載チップ(OPM/OPZ等)のDepth/Rateを
    // 直接設定する。チップ内に1系統のみの共有リソースのため、AM/PM
    // どちらとして効くかはチャンネルではなくボイス自身のAMS/PMSが
    // 決める(noteOn()でenablePM/enableAMを無条件に呼び、各デバイス側が
    // 自分のAMS/PMS値に応じて実質的な有効/無効を判断する)。
    uint8_t  hwLfoDepth_ = 0;
    uint8_t  hwLfoRate_  = 0;

    // CC#76/78(ソフトウェアLFO Rate/Delay)。GM2規格のSound Controller
    // 同様、値64を中央(補正なし)とするオフセット方式(GM2準拠のDAWは
    // Sound Controller群を既定値64へリセットする定型初期化を送るため、
    // 絶対値で上書きする方式だと、音色データがLFOを使わない設定
    // [sw.LFR=0]でもLFOが起動してしまう)。0=補正なし、音色データ
    // (sw.LFR/LFD)にこの値を加算したものを実際に使う(clampして0-127に
    // 収める)。LFO(再)始動時にしか
    // 意味を持たない(=次のノートオンから反映される)ため、Depthのように
    // CC受信時に発音中のノートへ即座にpushする経路は持たない。noteOn()側で
    // SwPatchの一時コピーへ焼き込んでからassignCh/allocChへ渡す
    // (VoiceProcessor::onNoteOn()はassignCh()の内部で、CInstChがdevChを
    // 受け取るより前に呼ばれてしまうため、後からch単位でpushする方式
    // では最初のノートに間に合わない)。
    int16_t  lfoRateOverride_  = 0;
    int16_t  lfoDelayOverride_ = 0;
    // CC#77(ソフトウェアLFO Depth)。GM2規格のSound Controller同様、値64を
    // 中央(補正なし)とするオフセット方式(理由はlfoRateOverride_の
    // コメント参照)。0=補正なし、音色データ
    // (sw.depthCents)に加算するオフセット値[セント]として扱う。
    // VoiceProcessor側で毎tick再計算されるため、こちらはCC受信時に発音中の
    // 全ノートへ即座にpushできる(setLfoDepthOverride参照)。
    int16_t  lfoDepthOverrideCents_ = 0;
    uint8_t  phyCh_      = 127;

    // NRPN 96,2(パフォーマンスバンクセレクト)/96,3(パフォーマンス
    // プログラムセレクト)。このチャンネルが使うSwPatch(演奏特性)を、
    // 現在選択中のHwPatch(音色)本来の参照先とは無関係に、明示的に
    // 指定したバンク/プログラムへ差し替える。値はDataEntry MSBのみ
    // 使う(0x3001等と同じ規約)。
    // pendingSwBankOverride_はNRPN96,2受信時に一時保存されるだけで、
    // まだ確定しない。NRPN96,3受信時に、その時点のpendingSwBankOverride_
    // とNRPN96,3自身の値(DataEntry MSB)を組にして確定させる
    // (setNRPNRegister参照)。
    int8_t   pendingSwBankOverride_ = -1;
    // 確定した上書き値。-1=上書きなし(HwPatch本来の参照先を使う)。
    // 次のプログラムチェンジ受信まで有効(progChange()でクリアされる)。
    int8_t   swBankOverride_ = -1;
    int8_t   swProgOverride_ = -1;

    // SysExによるHwPatchパラメータオーバーライド(target-type=0x00)。
    // レイヤーごとに独立して保持する。有効なレイヤーは
    // hwPatchOverrideActive_[layer]==trueの間、noteOn()で
    // rl->hwPatchの代わりにhwPatchOverride_[layer]を使う。
    // 初回のマージ時は、その時点でこのチャンネルが実際に使っている
    // HwPatch(resolver_.layer(layer)->hwPatch)を起点にする。
    // 次のプログラムチェンジ受信まで有効(clearHwPatchOverrides参照)。
    std::array<HwPatch, MAX_TONE_LAYERS> hwPatchOverride_{};
    std::array<bool, MAX_TONE_LAYERS>    hwPatchOverrideActive_{};

    // SysExによるSwPatchパラメータオーバーライド(target-type=0x00、
    // sub-cmd=0x02)。hwPatchOverride_と全く同じ規約
    // (初回マージ時はrl->swPatchを起点にコピー、次のプログラム
    // チェンジまで有効)。ただしHwPatchと異なり、発音中ノートへの
    // 即時プッシュ手段(ISoundDevice::setVoice()相当)を持たないため、
    // 反映は次のノートオンから(noteOn()のbaseSwPatch決定チェーンに
    // 組み込む、CC#76/78のRate/Delayオフセットと同じ制約)。
    std::array<SwPatch, MAX_TONE_LAYERS> swPatchOverride_{};
    std::array<bool, MAX_TONE_LAYERS>    swPatchOverrideActive_{};

    // NRPN 97,*(ToneLayerオーバーライド)。
    // 「レイヤードパッチバンクが選択されているチャンネル」(bankSelM_==0)
    // でのみ有効。直接モード(bankSelM_!=0)のチャンネルでは、
    // setNRPNRegister()内で全て無視する(何もしない)。
    //
    // レイヤーあたり8パラメータ、NRPN LSB = layer*8 + パラメータ番号
    // (MSB=97固定): 0=voice_patch_type(保持のみ)、1=hwbank(保持のみ)、
    // 2=hwprog(受信時にpending中の0/1とセットでデバイス/HwPatch選択を
    // 確定・上書き)、3=transpose、4=note range lo、5=note range hi、
    // 6=volume offset、7=pan offset(3-7はいずれも受信時に即座に上書き
    // 値として確定するが、実際に音へ反映されるのは次のノートオンから)。
    struct ToneLayerOverride {
        // 0/1番: hwprog(2番)受信まで確定しない一時保存値。
        uint8_t pendingVoicePatchType = 0;
        uint8_t pendingHwBank         = 0;
        // 2番受信で確定: patchActive=trueになり、以後resolved.layers[0]
        // (resolveDirect()と全く同じ経路で解決した単層ResolvedPatch)を
        // rl(ResolvedLayer)の代わりに使う。directStorageはその実体
        // (PatchResolver::directStorage_と同じ役割のストレージ)。
        bool patchActive = false;
        Patch directStorage;
        ResolvedPatch resolved;

        // 3-7番: 個別に独立したオーバーライド。有効フラグが立っている
        // 間、レイヤード(またはpatchActive時は上記resolved)のToneLayer
        // が持つ値の代わりにこちらを使う。
        bool    transposeActive = false;    int8_t  transpose = 0;
        bool    noteRangeLoActive = false;  uint8_t noteRangeLo = 0;
        bool    noteRangeHiActive = false;  uint8_t noteRangeHi = 127;
        bool    volumeOffsetActive = false; int8_t  volumeOffset = 0;
        bool    panOffsetActive = false;    int8_t  panOffset = 0;
    };
    std::array<ToneLayerOverride, MAX_TONE_LAYERS> layerOverride_;
    // 全レイヤーのオーバーライドを解除する(progChange()で呼ばれる、
    // 次のプログラムチェンジまで有効という仕様のため)。
    void clearToneLayerOverrides() { layerOverride_.fill(ToneLayerOverride{}); }

    // ─── パッチ管理 ────────────────────────────────────────────────
    PatchManager*  patchMgr_  = nullptr;
    CFITOM*        fitom_     = nullptr;
    PatchResolver  resolver_;
    // バンクセレクトLSB直接指定モード用: resolveDirect() が構築する
    // 単層Patchの実体。ResolvedPatch::patch はこれを指すため、
    // 寿命が続く限りここに保持する。
    Patch          directPatch_;

    // ─── ポルタメント ──────────────────────────────────────────────
    PortaCtrl portamento_;

    // ─── RPN / NRPN ────────────────────────────────────────────────
    uint16_t rpnReg_  = 0x3FFF;
    uint16_t nrpnReg_ = 0x3FFF;
    uint8_t  dataLSB_ = 0;
};

// ================================================================
//  CRhythmCh: リズムチャンネル
//  Program Change → DrumPatch 選択
//  Note On → DrumNote に従い発音
// ================================================================
class CRhythmCh : public IMidiCh {
public:
    CRhythmCh(uint8_t ch, CFITOM* parent);
    ~CRhythmCh() override;

    void progChange(uint8_t prog) override;
    void bankSelMSB(uint8_t msb) override;
    void bankSelLSB(uint8_t lsb) override;
    void setVolume(uint8_t vol) override;
    void noteOn(uint8_t note, uint8_t vel) override;
    void noteOff(uint8_t note) override;
    void allNoteOff() override;
    // CC#120 (All Sound Off): CInstCh::allSoundOff() と同じ方針で forceDamp
    // を使い即座に消音する。ADPCM-A/OPNA 内蔵リズムのように NoteOff では
    // 止まらないデバイスがあるため、既定実装 (allNoteOff) では鳴り止まない。
    void allSoundOff() override;
    void resetAllCtrl() override;
    void timerCallback(uint32_t tick) override;
    void setRPNRegister(uint16_t reg, uint16_t val) override;
    void setNRPNRegister(uint16_t reg, uint16_t val) override;
    void dataIncrement(uint16_t reg, bool isNrpn) override;
    void dataDecrement(uint16_t reg, bool isNrpn) override;

    uint8_t  getLastNote()  const override { return lastNote_; }
    uint8_t  getProgramNo() const override { return programNo_; }
    uint8_t  getVolume()    const override { return volume_; }
    bool     isRhythm()     const override { return true; }
    // 直近ノート(lastNote_)が使う全レイヤーのうち、最初にアクティブな
    // ものを代表として返す (CRhythmChはISoundDevice*のみ保持するため、
    // devices[]インデックスはfitom_->findDeviceIndex()で逆引きする)。
    // CFITOMは前方宣言のみのためMidiCh.cppに実装する。
    uint8_t  getLastDeviceIndex() const override;
    uint8_t  getLastDevCh()       const override;
    std::vector<ActiveNoteInfo> getActiveNotes() const override;

    int activeNoteCount() const;

private:
    // ─── レイヤー発音単位 ─────────────────────────────────────────
    // 1 受信ノートが、レイヤーごと(サンプル系で重なったゾーンがあれば、
    // さらにその重ねごと)に1本ずつ発音を持つ。
    //
    // dev/devCh は「発音管理としてのアクティブ状態」(active) とは独立に、
    // ノートオフ/ゲートタイム満了の後も『直前の発音への参照』として残す。
    // ドラムのゲートタイムはごく短く、ゲート満了時点ではチップ側でまだ
    // 音が鳴っている(FM のリリース中 / ADPCM のサンプル再生中)のが普通
    // なので、ここで参照を捨ててしまうと後から止める手段が無くなる
    // (チョークグループが機能しなくなる)ため。
    // 保持した参照は次の 2 つの用途に使う:
    //   ① 同一ノートの再打鍵時に同じ物理チャンネルを取り直す
    //      (assignCh() が Key Off + 各ドライバの wasReleasing 事前ダンプを
    //       挟むため、前の音は物理的なリトリガーで自然に切れる)
    //   ② チョークグループによる強制ダンプ (forceDamp)
    struct LayerSlot {
        ISoundDevice* dev    = nullptr;
        uint8_t       devCh  = 0xFF;
        uint8_t       layerIdx = 0;
        uint8_t       zoneLayer = 0;   // SampleZonePatch::zoneLayers の添字
        // 割り当て時の ChState::noteOnSeq。参照がまだ「自分のあの発音」を
        // 指しているかの世代トークンとして使う (isValidRef 参照)。
        uint32_t      noteOnSeq = 0;
        bool          active = false;

        bool isActive() const { return active && dev != nullptr; }

        // 保持している dev/devCh が今も『自分が鳴らしたあの発音』を指して
        // いるか。isChOwnedBy() だけでは不十分な点に注意 — CRhythmCh は
        // 128 ノート分をまたぐ単一の IMidiCh なので、同じ CRhythmCh の
        // 別のドラムノートへ再配分された devCh も owner 一致となり、
        // 無関係なドラム音を誤って止めて(あるいは奪って)しまう。
        // noteOnSeq はノートオンのたびに単調増加するため、そのチャンネルが
        // 一度でも再ノートオンされていれば O(1) で検出できる。
        bool isValidRef(const IMidiCh* owner) const {
            if (!dev || !dev->isChOwnedBy(devCh, owner)) return false;
            const ChState* cs = dev->getChState(devCh);
            return cs && cs->noteOnSeq == noteOnSeq;
        }
    };

    // ─── ノート発音履歴 ───────────────────────────────────────────
    // noteHist_[midiNote] = そのノートが持つ全レイヤーの発音状態
    struct NoteSlots {
        // 件数はレイヤーの数と重ねの数で決まり、上限を設けないので可変長。
        // 参照を消すときも要素は残し(choke())、空いた要素を使い回す。
        std::vector<LayerSlot> layers;
        uint16_t gateRem = 0;   // 残りゲートタイム (全レイヤー共通)

        // (レイヤー、重ね)の発音への参照。無ければnullptr。
        LayerSlot* find(int layerIdx, int zoneLayer) {
            for (auto& l : layers) {
                if (l.dev && l.layerIdx == layerIdx && l.zoneLayer == zoneLayer) return &l;
            }
            return nullptr;
        }
        // (レイヤー、重ね)の発音を記録する要素。既存の参照、空いた要素、
        // 新しい要素の順に選ぶ。
        LayerSlot& slotFor(int layerIdx, int zoneLayer) {
            if (LayerSlot* l = find(layerIdx, zoneLayer)) return *l;
            for (auto& l : layers) {
                if (!l.dev) return l;
            }
            return layers.emplace_back();
        }
        bool anyActive() const {
            for (const auto& l : layers) if (l.isActive()) return true;
            return false;
        }

        // 通常の発音終了 (NoteOff / ゲートタイム満了)。dev/devCh は上記の
        // とおり参照として残す。
        void release(const IMidiCh* owner) {
            for (auto& l : layers) {
                if (!l.isActive()) continue;
                if (l.isValidRef(owner)) {
                    l.dev->noteOff(l.devCh);
                    l.dev->releaseCh(l.devCh);
                }
                l.active = false;
            }
            gateRem = 0;
        }

        // チョーク: まだ鳴っている可能性のある発音を強制的に消音し、参照
        // ごと破棄する。noteOff() ではなく forceDamp() を使うのは、
        // 「即座に消音する」ことがチョークの定義そのものだから
        // (FM 系は RR 最大化、ADPCM-A/OPNA 内蔵リズムはダンプビット)。
        void choke(const IMidiCh* owner) {
            for (auto& l : layers) {
                if (l.isValidRef(owner)) l.dev->forceDamp(l.devCh);
                l = LayerSlot{};
            }
            gateRem = 0;
        }
    };

    // ─── ノートごとのリアルタイム調整 (NRPN) ─────────────────────
    struct NoteAdj {
        int16_t pan   = 0;
        int16_t vel   = 0;
        int16_t pitch = 0;
    };

    std::array<NoteSlots, 128> noteSlots_;
    std::array<NoteAdj,   128> noteAdj_;

    // ─── ノートごとの PatchResolver キャッシュ ───────────────────
    // progChange 時に全ノートのリゾルバを更新するのは重いため、
    // NoteOn 時にオンデマンドで解決してキャッシュする
    struct NoteCache {
        uint8_t       voicePatchType = 0xFF; // キャッシュキー(モード変更検知用)
        uint8_t       patchBank = 0xFF;
        uint8_t       patchProg = 0xFF;
        int8_t        swBank = -2;   // キャッシュキー(-2=未初期化、-1は正当な値のため使えない)
        int8_t        swProg = -2;
        ResolvedPatch resolved;
        Patch         directStorage; // 直接モード時、resolveDirect()のstorage引数用
        // DrumNote.swBank/swProg上書き解決後の実効SwPatch(layer[0]専用の
        // 制約)。resolveNote()で計算し、applyNoteOnがassignCh/allocChへ
        // 渡す(以降はChState側にキャッシュされ、ソフトLFO/トレモロの
        // 更新はCSoundDevice::timerCallback()がそれを使って行う)。
        const SwPatch* effectiveSwPatch0 = nullptr;
        bool isValid() const { return resolved.isValid(); }
    };
    std::array<NoteCache, 128> noteCache_;

    CFITOM*  fitom_     = nullptr;
    uint8_t  ch_        = 9;
    uint8_t  lastNote_  = 0xFF;
    uint8_t  volume_    = 100;
    uint8_t  programNo_ = 0;
    // bankSelM_/bankSelL_ は未使用 (CC#0/CC#32 はリズムチャンネルでは
    // 無視する。bankSelMSB()/bankSelLSB()は共に
    // no-op。ドラムバンクは固定バンク番号(0)を使い、Prog Chg.のみで
    // ドラムキット(DrumPatch)を選択する)。フィールド自体は将来の
    // 拡張に備えて残す。
    uint8_t  bankSelM_  = 0;
    uint8_t  bankSelL_  = 0;

    const DrumPatch* currentPatch_ = nullptr;

    // NoteOn 内部処理
    void applyNoteOn(uint8_t midiNote, uint8_t vel, const DrumNote& dn);
    // ノートの ResolvedPatch を取得（キャッシュ優先）
    const ResolvedPatch* resolveNote(uint8_t midiNote, const DrumNote& dn);
    // キャッシュ全クリア（progChange 時）
    void clearNoteCache();
};

} // namespace fitom
