// fitom/OPL4.cpp
// YMF278 (OPL4) の AWM(PCM)部ドライバ実装。
//
// OPL4はFM部(OPL3完全互換, YMF278内蔵)とAWM部(PCM/波形メモリ, YRW801外付け
// またはYMF278内蔵ROM連携)を持つ複合チップ。FM部は OPL_new.cpp の COPL3/COPL3_2 が
// (FITOMConfig::resolveCompositeSpec 経由の sub-device 自動生成で) 別途担当する。
// 本ファイルは AWM部 (COPL4AWM) のみを扱う。

#include "fitom/ISoundDevice.h"
#include "fitom/FITOMdefine.h"
#include "fitom/VolumeUtils.h"
#include "fitom/Log.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fitom {

// ================================================================
//  COPL4AWM: YMF278 (OPL4) の AWM(PCM)部。
//  CSoundDeviceを直接継承する (CAdPcmBaseは継承しない)。波形は、番地や
//  長さを書いたヘッダごとチップのメモリに置かれていて番号だけで選べるため、
//  CAdPcmBaseが提供するユーザーPCMロード機構(loadVoice/PcmBankRegistry/
//  maxMem等)を一切使わず、恩恵がないため。
//
//
//  レジスタマップ (YMF278アプリケーションノートによる):
//    0x02: DeviceID(bit7-5,読み出し専用) | 波形384番以降のヘッダ表の位置(bit4-2,512KiB単位)
//          | 番地とチップセレクトの対応(bit1) | CPUからのメモリアクセス(bit0)
//    0x08-0x1F: 波形番号 下位8bit (ch0-23)
//    0x20-0x37: F_NUMBER下位7bit(bit7-1) | 波形番号bit8(bit0)
//    0x38-0x4F: Octave(bit7-4) | PseudoReverb(bit3) | F_NUMBER上位3bit(bit2-0)
//    0x50-0x67: TotalLevel(bit7-1) | LevelDirect(bit0)
//    0x68-0x7F: KEYON(bit7) | DAMP(bit6) | LFORST(bit5) | CH(bit4,出力ピン選択,常に0) | Panpot(bit3-0,2の補数符号付き4bit,0=中央)
//    0x80-0x97: LFO(bit5-3) | VIB(bit2-0)
//    0x98-0xAF: AR(bit7-4) | D1R(bit3-0)
//    0xB0-0xC7: DL(bit7-4) | D2R(bit3-0)
//    0xC8-0xDF: RateCorrection(bit7-4) | RR(bit3-0)
//    0xE0-0xF7: AM(bit2-0)
//    0xF8: Mixing FM_R(bit5-3)/FM_L(bit2-0、3bitずつ、bit7-6は未使用)
//    0xF9: Mixing PCM_R(bit5-3)/PCM_L(bit2-0、3bitずつ、bit7-6は未使用)
//          (4bitニブルではない。ymfm[extern/ymfm/src/ymfm_pcm.h ch_mix_*()]・
//          ALSA[OPL4_MIX_LEFT_MASK=0x07/OPL4_MIX_RIGHT_MASK=0x38]とも3bitずつ。
//          値は0=最大音量[ymfmのs_mix_scale[0]=0x7fa]〜7=無音の8段階テーブル
//          からの選択式で、線形の減衰量ではない)
//
//  音色選択は VOICE_PATCH_AWM 用の SampleZonePatch (プロファイル
//  config/profiles/opl4awm_yrw801_gm.samplezonebank.json 等からロード)
//  経由で行う。ChState::samplePatch のキーゾーン (+ベロシティレイヤー)
//  をノート/ベロシティで線形探索し、該当する SampleZone::waveIndex を
//  実際の波形番号としてレジスタに書く。
//  RAMへの波形の書き込みはHW I/Fプラグインの役目で、ここでは行わない。
// ================================================================
class COPL4AWM : public CSoundDevice {
public:
    COPL4AWM(IPort* port, int sampleRate)
        : CSoundDevice(DEVICE_OPL4AWM, 24, port,
                       sampleRate, 0,
                       FNUM_OFFSET, FnumTableType::None, 0x100)
    {
        opCount_ = 1;
    }

    std::string getDescriptor() const override { return "OPL4 AWM (YRW801 ROM) 24ch"; }

    // reg 0xF8/0xF9はAWM側のレジスタバンク(getHighBankOffset()により
    // アドレス0x200以降にオフセットされる側)にしか存在せず、FM部
    // (COPL3、別バンク)からは書き込めない。このためFM出力のミキサーレベルも
    // COPL3側ではなく、このinit()が初期化する唯一の経路である。
    // 両方とも0=最大音量(ymfmのs_mix_scale[0]=0x7fa、8段階テーブルの先頭)
    // を指定する。
    void init() override {
        setReg(0xF8, 0x00, true); // FMミキサーレベル最大
        setReg(0xF9, 0x00, true); // PCMミキサーレベル最大
    }

protected:
    // OPL4 AWM(PCM)部のFnumber/Octaveは、OPN/OPM系FM合成のFnum位相累算器
    // (getFnumberFromHz()が実装するもの)とは全く別物である。実際は
    // ymfm(extern/ymfm/src/ymfm_pcm.cpp pcm_channel::cache_operator_data())が
    //   int32_t octave = int8_t(ch_octave(choffs) << 4) >> 4;  // 符号付き4bit(-8〜+7)
    //   step = ((0x400 | fnum) << (octave + 7)) >> 2;          // ROM上のバイトを
    //                                                           // 1出力サンプルあたり
    //                                                           // 何byte進めるか
    // という「ROMバイトの消費レートを、符号付きoctaveで表すオクターブと
    // 1024〜2047に正規化されたfnumで指数/仮数表現する」形式であり、
    // Octave(reg 0x38 bit7-4)は0〜7にクランプされる不動小数点ではなく
    // 符号付き4bit(2の補数)である(ALSAのsound/drivers/opl4/opl4_synth.c
    // snd_opl4_update_pitch()も`octave = pitch/0x600 - 8`と明示的に符号付き
    // 計算している)。
    //
    // さらに、ROM波形は「どのfnum/octaveで鳴らせば正しい絶対音高になるか」
    // が波形ごとに実測でしか分からない(ROM側にそれを示す情報が無いため)。
    // ALSAドライバはYRW801実機向けに実測したpitch_offset(100/128セント
    // 単位)・key_scaling(%)をwave_index(tone)ごとに埋め込んだ表
    // (sound/drivers/opl4/yrw801.c)を持ち、これをSampleZone::pitchOffset/
    // keyScalingとして移植してある(config/profiles/opl4awm_yrw801_*.
    // samplezonebank.json)。
    //
    // このため getFnumberFromHz()[OPN用] は使えない(波形ごとの校正が
    // 反映されず、負のoctaveも表現できない)。
    ChState::Fnum getFnumber(uint8_t ch, int16_t offset = 0) const override {
        ChState::Fnum ret;
        const auto& s = chState_[ch];
        if (s.lastNote >= 128) return ret;

        const SampleZone* zone = s.samplePatch
            ? s.samplePatch->resolveZone(s.lastNote, s.velocity) : nullptr;
        double keyScaling       = zone ? static_cast<double>(zone->keyScaling) / 100.0 : 1.0;
        double pitchOffset128th = zone ? static_cast<double>(zone->pitchOffset) : 0.0;

        // s.fineFreq/offset/チャンネルLFOはkfs単位(1半音=64、他チップと共通の
        // 規約)。ALSAと同じ「1/128半音」単位へ変換する。
        int32_t totalOffset = static_cast<int32_t>(s.fineFreq) + offset
                             + (s.proc.channelLfoActive() ? s.proc.channelLfoValue() : 0);
        double fineOffset128th = static_cast<double>(totalOffset) * 128.0 / 64.0;

        // ALSA snd_opl4_update_pitch()と同じ基準点(note=60, offset=0 →
        // pitch=60*128=7680)からの計算式。
        double pitch = (static_cast<double>(s.lastNote) - 60.0) * 128.0 * keyScaling
                     + 60.0 * 128.0
                     + pitchOffset128th
                     + fineOffset128th;
        pitch = std::clamp(pitch, 0.0, static_cast<double>(0x5fff));

        int32_t ipitch  = static_cast<int32_t>(std::llround(pitch));
        int32_t octave  = ipitch / 0x600 - 8;               // 符号付き(-8〜+7)
        int32_t within  = ipitch % 0x600;                   // オクターブ内位置(0〜1535)
        // snd_opl4_pitch_map[]と等価な閉形式(1024*(2^(x/1536)-1))。
        double fnumD = 1024.0 * (std::pow(2.0, static_cast<double>(within) / 1536.0) - 1.0);

        ret.fnum  = static_cast<uint16_t>(std::clamp<long long>(std::llround(fnumD), 0, 1023));
        // 2の補数4bitとしてそのまま使われる(updateFreq()の`fnum.block & 0xF`参照)。
        ret.block = static_cast<uint8_t>(octave);
        return ret;
    }

    // 波形番号bit8(reg 0x20)を、下位8bit(reg 0x08)より先に書く必要がある。
    // ymfm(pcm_engine::write())はreg 0x08-0x1F(波形番号下位8bit)への書き込みで
    // 即座にload_wavetable()をトリガーし、その時点のreg 0x20+ch bit0を上位
    // 1bitとして結合して波形テーブルヘッダを読みに行く。順序を逆にすると、
    // 新しい波形番号のbit8が反映される前(=1つ前のノートのbit8のまま)で
    // ロードが実行され、意図した波形と異なる(wavenumが256ずれた)波形が
    // 鳴ってしまう(extern/ymfm/src/ymfm_pcm.cppのload_wavetable()呼び出し
    // 箇所参照)。
    void updateVoice(uint8_t ch) override {
        const auto& s = chState_[ch];
        const SampleZone* zone = s.samplePatch
            ? s.samplePatch->resolveZone(s.lastNote, s.velocity) : nullptr;
        uint16_t waveNum = zone ? zone->waveIndex : 0;
        // ヘッダ表の位置はチップに1つしか無く、下のreg 0x08の書き込みで始まる
        // ヘッダの読み込みの時にだけ使われる。鳴らすバンクごとに違ってよいよう、
        // init()ではなく読み込みの直前に合わせる。bit1は0(番地0x200000から後ろを
        // 続けて使える対応)、bit0も0(1の間はヘッダが正しく読まれない)にする。
        if (waveNum >= 384) {
            setReg(0x02, static_cast<uint8_t>((s.samplePatch->waveTableHeader & 0x07) << 2), false);
        }
        uint8_t reg20cur = getReg(static_cast<uint16_t>(0x20 + ch)) & 0xFE;
        setReg(static_cast<uint16_t>(0x20 + ch),
               static_cast<uint8_t>(reg20cur | ((waveNum >> 8) & 1)), true);
        setReg(static_cast<uint16_t>(0x08 + ch), static_cast<uint8_t>(waveNum & 0xFF), true);
        // LFORST(reg 0x68 bit5)は、発音の準備の間だけ1にし、updateKey(true)で0に
        // 戻す(ALSAのsnd_opl4_note_on()と同じ順)。実チップは1の間LFOを0に止めた
        // ままにするので、立てたままキーオンするとビブラートもトレモロも掛からない。
        // 準備中に立てておくのは、ヘッダの読み込みの間ずっと1を保ち、短すぎる
        // パルスにしないため。KEYONが立っている間(発音中の呼び出し)は触らない。
        uint8_t misc = getReg(static_cast<uint16_t>(0x68 + ch));
        if ((misc & 0x80) == 0) {
            setReg(static_cast<uint16_t>(0x68 + ch), static_cast<uint8_t>((misc & 0x0F) | 0x20), true);
        }
        updateVolExp(ch);
        updatePanpot(ch);
    }

    void updateFreq(uint8_t ch, const ChState::Fnum* fn) override {
        ChState::Fnum fnum = fn ? *fn : getFnumber(ch);
        uint16_t fn10 = fnum.fnum & 0x3FF; // Fnumberは10bit
        uint8_t reg20cur = getReg(static_cast<uint16_t>(0x20 + ch)) & 0x01; // 波形番号bit8保持
        setReg(static_cast<uint16_t>(0x20 + ch),
               static_cast<uint8_t>(reg20cur | ((fn10 & 0x7F) << 1)), true);
        uint8_t reg38cur = getReg(static_cast<uint16_t>(0x38 + ch)) & 0x08; // PseudoReverb保持
        setReg(static_cast<uint16_t>(0x38 + ch),
               static_cast<uint8_t>(((fnum.block & 0xF) << 4) | reg38cur | ((fn10 >> 7) & 0x07)),
               true);
    }

    // ALSA sound/drivers/opl4/opl4_seq.cの`volume_boost`(既定値8、
    // 「Additional volume for OPL4 wavetable sounds」)と同じ、AWM全体への
    // 固定音量ブースト。volumeFactor(254=無補正)は波形ごとに254未満の
    // 値が付くことが大半(GMデータでは概ね140〜240)であるため、これを
    // 適用しただけではCC#7/CC#11/velocityを全て最大にしてもレジスタ上の
    // 最大音量(TotalLevel=0)に到達できず、AWM全体が常に一定量だけ
    // 静かになる。実チップ向けのALSAドライバもこれを見込んで固定の
    // ブースト値を既定で加えているため、同じ値をここでも適用する
    // (reg 0xF8/0xF9[ミキサーレベル]はinit()で既に最大値にしてあり、
    // そちらでは補えない)。
    static constexpr int kVolumeBoost = 8;

    // toneAttenuate(加算)・volumeFactor(「最大からの余白」への乗算、
    // 254=無補正)は波形ごとの音量校正値。ALSA snd_opl4_update_volume()
    // (sound/drivers/opl4/yrw801.cのopl4_sound::tone_attenuate/
    // volume_factor)と同じ規約で、CC#7/CC#11/velocity由来の減衰量
    // (calcVolExpVel、GM準拠のdBログ加算)に対して波形固有の補正を
    // 追加で適用する(GM楽器間の音量バランスを取るための校正値で、
    // 無いと一部楽器が相対的に大きすぎ/小さすぎに聞こえる)。
    void updateVolExp(uint8_t ch) override {
        const auto& s = chState_[ch];
        const SampleZone* zone = s.samplePatch
            ? s.samplePatch->resolveZone(s.lastNote, s.velocity) : nullptr;
        uint8_t loudness = fitom::calcVolExpVel(s.volume, s.expression, s.velocity);
        int rawTotalLevel = 127 - static_cast<int>(loudness); // 7bit、大きいほど減衰
        int totalLevel = rawTotalLevel;
        if (zone) {
            totalLevel += zone->toneAttenuate;
            totalLevel = 127 - (127 - totalLevel) * zone->volumeFactor / 254;
        }
        totalLevel -= kVolumeBoost;
        // ALSAのsnd_opl4_update_volume()と同じ上限(0x7e、0x7fではない)。
        totalLevel = std::clamp(totalLevel, 0, 0x7e);

        // LevelDirect(reg 0x50 bit0): ymfm(pcm_channel::clock())はLevelDirect=0の
        // 場合、TotalLevelを即座に反映せず「最大→最小156.4ms/最小→最大78.2ms」
        // かけて徐々に補間する(CC#7/CC#11のリアルタイム変化を滑らかにする
        // ための仕様)。ALSAのsnd_opl4_note_on()はノートオン時の最初の音量
        // セットだけlevel_direct=1(即時反映)にし、それ以降のCC由来の更新
        // ではlevel_direct=0(補間)に戻している。常にLevelDirect=0で書くと、
        // チャンネル再利用時など直前のTotalLevelと新しいノートの目標値が
        // 離れているとき、最大78.2msかけてゆっくり音量が立ち上がる(短い
        // ノートだと立ち上がりきる前に終わり、聴感上大幅に音量が低い/
        // エンベロープの違う箇所を聴いているように感じる)。
        // 判定にChState::isRunning()は使えない(s.run()がupdateKey(true)
        // より前に呼ばれるため、まだ実際のKEY ONレジスタ書き込み前なのに
        // trueになる)。代わりにreg 0x68のKEYONビット(bit7)を直接見る:
        // 現在KEYONが立っていなければ(未発音チャンネルのノートオン処理中、
        // またはKEY OFF後の再利用)ALSAと同じくLevelDirect=1で即時反映し、
        // 既にKEYONが立っていれば(発音中のCC#7/CC#11リアルタイム変化)
        // LevelDirect=0で滑らかに補間する。
        bool levelDirect = (getReg(static_cast<uint16_t>(0x68 + ch)) & 0x80) == 0;
        setReg(static_cast<uint16_t>(0x50 + ch),
               static_cast<uint8_t>(((static_cast<uint8_t>(totalLevel) & 0x7F) << 1)
                                     | (levelDirect ? 1 : 0)), false);
    }

    void updatePanpot(uint8_t ch) override {
        int8_t pan = chState_[ch].panpot; // -64..63
        // 4bit符号付き2の補数表現 (-7〜+7、-8は未使用、0=中央)。
        // 正=右パン(L側が3dB/stepで減衰)、負=左パン(R側が3dB/stepで減衰)。
        // (実機データシート記載の Panpot テーブルに準拠)
        int p7 = std::clamp((static_cast<int>(pan) * 7) / 63, -7, 7);
        uint8_t pan4 = static_cast<uint8_t>(p7 & 0xF); // 負値は自動的に2の補数表現になる
        uint8_t cur = getReg(static_cast<uint16_t>(0x68 + ch)) & 0xF0;
        setReg(static_cast<uint16_t>(0x68 + ch),
               static_cast<uint8_t>(cur | pan4), false);
    }

    void updateSustain(uint8_t /*ch*/) override {}
    void updateTL(uint8_t, uint8_t, uint8_t) override {}

    // reg 0x68 の KEYON(bit7)/DAMP(bit6)/LFORST(bit5)。CH(bit4)は常に0(FMとミックス)。
    // キーオンは KEYON だけを立て、準備中に立てた LFORST(updateVoice()参照)と
    // 前の音の DAMP を下ろす。キーオフは DAMP を保つ: forceDamp() が立てた DAMP は
    // 次のキーオンまで立てておかないと効かない(ymfm はエンベロープを進めるときに
    // レジスタの値を見るので、立ててすぐ下ろすと見落とす)。
    void updateKey(uint8_t ch, bool keyOn) override {
        uint8_t cur = getReg(static_cast<uint16_t>(0x68 + ch));
        uint8_t val = keyOn ? static_cast<uint8_t>((cur & 0x0F) | 0x80)
                            : static_cast<uint8_t>(cur & 0x4F);
        setReg(static_cast<uint16_t>(0x68 + ch), val, true);
    }

    // CC#120・チョークの強制ダンプ。ALSAのsnd_opl4_terminate_voice()と同じく、
    // KEYON=0 と DAMP=1 を1回で書く。続く noteOff() は ChState を Releasing へ
    // 移すためで、updateKey(false) は DAMP を保つ。
    void forceDamp(uint8_t ch) override {
        if (ch >= maxChs_) return;
        uint8_t cur = getReg(static_cast<uint16_t>(0x68 + ch));
        setReg(static_cast<uint16_t>(0x68 + ch),
               static_cast<uint8_t>((cur & 0x0F) | 0x40), true);
        noteOff(ch);
    }
};

// ================================================================
//  ファクトリ関数
// ================================================================
std::unique_ptr<ISoundDevice> createCOPL4AWM(IPort* p, int sr) {
    return std::make_unique<COPL4AWM>(p, sr);
}

} // namespace fitom
