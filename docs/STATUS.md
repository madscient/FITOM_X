# FITOM_X 実装状況

このファイルには現在の状態だけを書く。変更・修正・調査の経緯は`docs/worklog/`
(月ごとに1ファイル)に、設計の詳細は各設計文書に書く。

確度の印: **確認済み**(何で確かめたかを添える) / **未検証** / **推測**(根拠を添える)。
印の無い記述は、過去のセッションが実装・テストした結果の記録である。

---

## 1. 構成要素

### プラグイン SDK (`plugin_sdk/`)
| ファイル | 状態 | 内容 |
|---|---|---|
| `IHWPlugin.h` | ✅ | HW I/F DLL C API。部位ごとのゲイン(任意の組)、オフライン描画(任意の組)を含む |
| `IMidiPlugin.h` | ✅ | MIDI バックエンド DLL C API |

### コアライブラリ (`core/`)

#### インフラ層
| ファイル | 状態 | 内容 |
|---|---|---|
| `include/fitom/fitom_core.h` | ✅ | stdafx.h 代替・共通インクルード |
| `include/fitom/IPort.h` / `IPort.cpp` | ✅ | ハードウェア I/O 抽象 |
| `include/fitom/PluginLoader.h` | ✅ | DLL 動的ロード RAII |
| `include/fitom/HWPort.h` / `.cpp` | ✅ | HWPlugin → IPort アダプター (実機/エミュレータ共通、HWPluginRegistryで複数管理)。シャドウレジスタ(レジスタダンプモニター用)と部位の一覧を持つ |
| `include/fitom/MidiManager.h` / `.cpp` | ✅ | MIDI バックエンド DLL 管理 |
| `include/fitom/Log.h` / `Log.cpp` | ✅ | Boost.Log ラッパー |
| `include/fitom/VolumeUtils.h` / `.cpp` | ✅ | CalcLinearLevel / Linear2dB / ROM テーブル |
| `include/fitom/FnumUtils.h` | ✅ | F-number テーブルキャッシュ |
| `include/fitom/Fnum.h`、`src/Fnum.h` / `Fnum.cpp` | ✅ | F-number テーブルの種別(`FnumTableType`)と、テーブルの実体(`CFnumTable`) |
| `include/fitom/FITOMdefine.h` | ✅ | デバイス種別の定数(`DEVICE_*`) |

#### ボイスデータ
| ファイル | 状態 | 内容 |
|---|---|---|
| `include/fitom/VoiceData.h` | ✅ | HwPatch / SwPatch / FmHwOp / FmSwOp |
| `include/fitom/VoiceProcessor.h` / `.cpp` | ✅ | ベロシティ感度・ソフト LFO 処理 |
| `include/fitom/PatchData.h` | ✅ | Patch / ToneLayer / HwBank / SwBank |
| `include/fitom/DrumData.h` | ✅ | DrumPatch / DrumNote(ドラムキット) |
| `include/fitom/PcmBankData.h` | ✅ | PCMバンク・サンプルゾーンバンク |
| `include/fitom/SccWaveData.h` | ✅ | SCCの波形バンク |
| `include/fitom/PatchManager.h` / `.cpp` | ✅ | バンク管理・JSON I/O |

#### 音源デバイス
設計は`docs/design/chip-drivers.md`(共通の仕組み)と`docs/design/chip-notes.md`(チップ別)。

| ファイル | 状態 | 内容 |
|---|---|---|
| `include/fitom/ISoundDevice.h` / `SoundDevImpl.cpp` | ✅ | CSoundDevice 共通実装 |
| `OPN_new.cpp` | ✅ | COPN (YM2203, FXモード対応) |
| `OPM_new.cpp` | ✅ | OPM / OPP / OPZ (REV/EGS対応)。Y8960のOPMも`chip:"OPM"`としてそのまま扱う |
| `OPN2_new.cpp` | ✅ | COPNA/COPN2 (CSpanDevice、6ch) / COPNB (YM2610無印、ch0/ch3無効化した実効4ch) / COPNARhythm |
| `OPL_new.cpp` | ✅ | OPL/OPL2/COPL3(4OPモード)/COPL3_2(2OP、CSpanDevice)/COPLRhythm(内蔵リズム5パート)/COPL2EX(Y8960拡張OPL2部、chごとの定位つき)+COPL2EXRhythm |
| `OPLL_new.cpp` | ✅ | OPLL/OPLL2/OPLLP/OPLLX/VRC7/COPLLRhythm/COPLLEX(Y8960拡張OPLL部。chごとのROMプリセットバンク選択と定位)+COPLLEXRhythm。ROMプリセットの解決規則は`docs/design/patch-resolution.md` |
| `PSG_new.cpp` | ✅ | SSG/EPSG/DCSG/SCC/SAA1099と、SSG互換部を持つチップ: CSSGS(YMZ705=SSGS / YMZ732=SSGS2)、CSSGS3(YMZ771=SSGS3。AMM部は非対応)、CSSGEX(Y8960のSSG部)。CSCCはY8960のSCC部(SCCEX)も担当する |
| `DSG_new.cpp` | 🚧 | CDSG (YM2163楽音4ch) / CDSGRhythm (内蔵リズム5パート)。ROM固定の20音色をPatchManagerが暗黙のバンクとして生成する。GUIは未確認(3節) |
| `OPL4.cpp` | ✅ | COPL4AWM (YMF278のAWM部) |
| `MultiDev_new.cpp` / `include/fitom/MultiDevice.h` | ✅ | CMultiDevice/CSpanDevice/CUnison/CLinearPanDevice |
| `ADPCM_new.cpp` | ✅ | CYmDelta(Y8950/OPNA/OPNB。OPL2EX内蔵ADPCM-BはCY8960Delta)/CAdPcm2610A/CAdPcmZ280/CSSGSAdPcm |
| └ `CSSGSAdPcm` | 🚧 | YMZ705/YMZ732内蔵ADPCM 8ch(`docs/design/chip-notes.md`)。コーデック・音量4bitの解釈・サンプリング周波数のビット対応はデータシートに記載が無く、実機で確かめていない(エミュレータの前提は4節「チップドライバ」) |
| `include/fitom/DeviceFactory.h` / `.cpp` | ✅ | IPort → ISoundDevice ファクトリ |

#### MIDI 処理
| ファイル | 状態 | 内容 |
|---|---|---|
| `include/fitom/MidiCh.h` / `MidiCh.cpp` | ✅ | CInstCh / CRhythmCh (マルチレイヤー) |

#### 設定・コア
| ファイル | 状態 | 内容 |
|---|---|---|
| `include/fitom/Config.h` / `Config.cpp` | ✅ | FITOMConfig (ISoundDevice 対応版)。プロファイルの読み込みと、GUIで変えた値の書き戻し |
| `include/fitom/CFITOM.h` / `CFITOM.cpp` | ✅ | コアシングルトン / MidiProcessor。物理チップの列挙(レジスタダンプ・レベルメーター・部位ゲイン用) |
| `include/fitom/Sf2BankRegistry.h` / `Sf2BankRegistry.cpp` | ✅ | SF2直行パスのバンク解決とプリセット名(`phdr`)の読み出し |

### バックエンド DLL

| ファイル | 状態 | 内容 |
|---|---|---|
| `backends/midi_rtmidi/` | ✅ | RtMidi (Windows/Linux/macOS共通) |
| `backends/midi_pipe/` | ✅ | 内部用MIDIパイプ (`fitom_midi_pipe`、名前付きパイプ/UNIXソケット、パッチエディタ連携用、既定OFF)。`-DFITOM_BUILD_BACKEND_MIDI_PIPE=ON`でビルドするとプロファイルの設定と無関係に常時有効。最大16本まで同時接続でき、接続直後にチャンネル割り当てをプライベートSysEx(sub-cmd 0x03)で通知する。詳細は`docs/interfaces/plugin-midi-pipe.md` |
| `backends/hw_if/CMakeLists.txt` | ✅ | `HWIF_SOURCE_DIR`で外部のHW I/Fソースを取り込む口だけを持つ。実際の`fitom_hw.dll`はFitomHwIF(別リポジトリ)がビルドする(**確認済み**: FitomHwIFのCMakeLists.txtとREADMEを読んで確認) |

### SMF→WAV 変換器

| ファイル | 状態 | 内容 |
|---|---|---|
| `apps/fitom_render/` | 🚧 | `fitom_render`。プロファイルでSMFを演奏してWAVへ書き出す。全HWプラグインがオフライン描画の組(`HWPlugin_InitOffline`/`HWPlugin_Render`)を持つときだけ変換する。SMFの読み込み・WAVの書き出し・時間の進め方は静的ライブラリ`fitom_render_lib`に分けてテストしている。FitomEmuIF・FitomSf2IFは組を実装済みで、実際のプロファイルとの組み合わせは未確認(3節)。利用者向けは`docs/manuals/render-reference.md` |

### GUI

| ファイル | 状態 | 内容 |
|---|---|---|
| `gui/bridge/FITOMBridge.h` / `.cpp` | ✅ | UIフレームワーク非依存のコアブリッジAPI |
| `apps/fitom_gui/` | 🚧 | Dear ImGui + GLFW + OpenGL3。下表のとおり |

`apps/fitom_gui`で実装済みの画面・機能:

- **MIDIモニターバンド**(ルート画面): CH毎のBank/Program/Volume/Note/Device/Fnumber、MPU切替、128ノートのキーボードビューと発光エフェクト。SF2直行パスのチャンネルは、解決したパッチ名と送出したMIDIバイト列を表示する
- **CH設定ダイアログ**(CH番号をクリック): Volume/Panpot/Expression(即時プレビュー、キャンセルで復元)、リズム⇔インストゥルメント、Poly⇔Mono、パッチ選択、SF2直行パスの窓のON/OFF。値の適用はGUIからsetterを叩かず、`FITOMBridge`のMIDI送信経由でコアのMIDI処理経路を通す
- **パッチピッカー**: CC#0→CC#32→Prog.chgの階層ブラウジング(直接デバイス選択モード、リズムチャンネルのドラムキット一覧を含む)。行を押している間だけC4を鳴らす試聴。確定は「選択」ボタンだけで行う
- **外部パッチエディタの起動**(Bank/Programをダブルクリック): `<profile.json> <kind> <bank-file> <prog>`(`kind`="device"/"layered"/"drum")でキオスクモード起動する
- **MIDIポート設定ダイアログ**(ポート名をクリック): MPU 4面分のMIDI入力ポートの割り当て。OKで即時反映し、プロファイルへ書き戻す
- **システム設定ダイアログ**(左上の歯車): マスターボリューム、マスターピッチ(430〜450Hz)、HWプラグインの部位ごとのL/Rゲイン。OKでプロファイルへ書き戻す
- **レジスタダンプモニター**(`RegisterDumpWindow`)と**チャンネルレベルメーター**(`LevelMeterPanel`、ステレオのL/R分割表示つき)
- **プロファイル**: 引数省略時の起動時選択画面(`fitom.conf.json`の`profiles.root`配下)、実行中の切替、読み込み失敗時のフォールバック(第2引数)、ウィンドウタイトルへのプロファイル名表示。実行中の切替は、自分自身を新しいプロセスとして起動し直す方式で、理由は`apps/fitom_gui/main.cpp`のコメントにある
- **未着手**: デバイス一覧・パッチ一覧(フラット表示)・音色エディタ等、他画面への導線(該当する描画関数は`[[maybe_unused]]`で温存)

設定ファイルとバンクファイルのスキーマは`config_schema/`にある。文書の一覧は`README.md`の「ドキュメント」。

---

## 2. 機能

| 機能 | 状態 | 関連ドキュメント |
|---|---|---|
| ベロシティ感度 (VTL + VAR〜VRR、全FMチップ + PSG) | ✅ | `docs/design/voice-processor.md` |
| ソフトウェアLFO (LfoControl) | ✅ | `docs/design/voice-processor.md` |
| CC#1 Modulation → LFR=0音色専用のCC駆動LFO | ✅ | `docs/design/midi-processing.md` |
| マスターピッチ可変 (430-450Hz) | ✅ | — |
| ダイナミックボイスアサイン (findBestCh 1パス) | ✅ | — |
| Sustain (CC#64、チップ依存実装) | ✅ | `docs/design/midi-processing.md` |
| Sostenuto (CC#66) | ✅ | `docs/design/midi-processing.md` |
| Portamento/Legato (モノフォニック専用) | ✅ | `docs/design/midi-processing.md` |
| Portamento Rate テーブル (GM2グラフ準拠、セント単位遷移) | ✅ | `docs/design/midi-processing.md` |
| CC#120 forceDamp (全チップ、ALGキャリア判定込み) | ✅ | `docs/design/midi-processing.md` |
| RPN#1 チャンネルファインチューニング | ✅ | `docs/design/midi-processing.md` |
| VoicePatchType システム (音色パッチ互換性分類)。HwBankの登録キーはチップ種別(VoicePatchType)単位 | ✅ | `docs/design/patch-resolution.md` |
| バンクセレクトLSB直接指定モード | ✅ | `docs/design/patch-resolution.md` |
| 無音バンク (CC#0=127、`VOICE_PATCH_SILENCE`) | ✅ | `docs/design/patch-resolution.md` |
| PSGソフトウェアエンベロープ (SoftEnvelope, FM実機準拠ADSR) | ✅ | `docs/design/voice-processor.md` |
| AY-3-8910 HW EG (ext.HWEP)、AY8930拡張モードのバンク切り替え | ✅ | `docs/design/chip-notes.md` |
| リズムモード汎用フィールド (`rhythm_mode`)、内蔵リズムのプロファイル明示化(`auto_devices`経由を含む) | ✅ | `docs/manuals/profile-reference.md` |
| HWデバイス レイテンシ同期 (GetLatencySamples/SetDelaySamples) | ✅ | `docs/interfaces/plugin-hwif.md` |
| HWPlugin_Shutdown (任意API、二重実行防止) | ✅ | `docs/interfaces/plugin-hwif.md` |
| HWプラグインへ渡すレジスタアドレスは常に実チップのもの(契約) | ✅ | `docs/interfaces/plugin-hwif.md` |
| HWプラグインの部位ごとのゲイン (任意の組、プロファイルの`part_gains`に保存) | 🚧 | `docs/interfaces/plugin-hwif.md`, `docs/manuals/profile-reference.md` |
| マスターボリュームのHWプラグインへの受け渡し (任意の`HWPlugin_SetMasterVolume`、デバイスごと、0-127)。チップのレジスタには掛けない | 🚧 | `docs/interfaces/plugin-hwif.md` |
| SMF→WAVのオフライン変換 (`fitom_render`。HWプラグインの任意の組`HWPlugin_InitOffline`/`HWPlugin_Render`、描画したサンプル数で1msタイマーを進める。MIDIイベントは64フレームの格子に揃えて送る。SMFの`FF 21` MIDI Portでトラックごとに送り先のMPUを選び、無ければMPU0。4以上は警告して捨てる) | 🚧 | `docs/manuals/render-reference.md`, `docs/interfaces/plugin-hwif.md` |
| Sub-device自動生成 (OPNA→FM+SSG+ADPCM-B+Rhythm 等) | ✅ | `docs/design/chip-drivers.md` |
| 同種デバイス自動束ね (CSpanDevice、VoicePatchType基準、チップ試行順はローテーション) | ✅ | `docs/design/chip-drivers.md` |
| リニアステレオ化 (CLinearPanDevice、`stereo_pair`)。左右の分離は2方式: `true`=プラグイン側の出力ルーティング(`pan:1/2`) / `"L"`・`"R"`=チップ自身のL/R出力ビット | ✅ | `docs/design/chip-drivers.md`, `docs/manuals/profile-reference.md` |
| OPL3 4OPモード (COPL3) + 疑似デチューン(`PDT`) | ✅ | `docs/design/chip-notes.md` |
| OPN FXモード (3rd channel special mode、疑似デチューン/非整数倍率/固定周波数) | ✅ | `docs/design/chip-notes.md` |
| 内蔵リズム音源 (COPNARhythm / COPLRhythm / COPLLRhythm、独立レジスタ体系) | ✅ | `docs/design/chip-notes.md` |
| リリース中再トリガー対策 (wasReleasing、OPM/OPN/OPL/OPL3) | ✅ | `docs/design/chip-drivers.md` |
| ADPCM RegMap (Y8950/OPNA/OPNB個別マップ) | ✅ | `docs/design/chip-notes.md` |
| OPLL EGT/RR静的変換 (`SR>0`ならEGT=0+RRレジスタ=SR。OPL系とは別方式。動的制御が実チップで効かないことをFITOM_Xとは別の環境で確かめた確定仕様) | ✅ | `docs/design/chip-notes.md`, `docs/manuals/hwpatch-reference.md` |
| ドラムのチョークグループ (`DrumPatch::chokeGroups`) | ✅ | `docs/design/patch-resolution.md` |
| PCMバンクの複数併用、パッチピッカー用named patchの自動合成 | ✅ | `docs/design/patch-resolution.md`, `docs/manuals/bank-reference.md` |
| サンプル系の重なったゾーン (ノートとベロシティに当たるゾーンを全部同時に鳴らす。旋律・ドラムとも。鳴らすゾーンはノートオンで決め、発音中のピッチベンド・ポルタメントでは変えない) | ✅ | `docs/design/patch-resolution.md`「サンプル系」, `docs/manuals/hwpatch-reference.md` |
| pcmbank/samplezonebankへのSwPatch紐づけ (AWMは非対応、4節) | ✅ | `docs/design/patch-resolution.md`, `docs/manuals/bank-reference.md`, `docs/manuals/hwpatch-reference.md` |
| プロファイルの`banks`の外部ファイル分離、`bank_overrides` | ✅ | `docs/manuals/profile-reference.md` |
| SF2直行パス (FITOM_X本体側: 設定・MIDIディスパッチ・プライベートSysEx・`phdr`パース・GUI表示) | ✅ | `docs/design/sf2-direct-path.md`, `docs/manuals/midi-message-reference.md` |
| 内部用MIDIパイプ (多接続、チャンネル自動割り当て) | ✅ | `docs/interfaces/plugin-midi-pipe.md` |
| MIDIバックエンドのRtMidi単一実装 | ✅ | `docs/interfaces/plugin-midi.md` |
| Y8960の拡張ブロック (OPLLEX/OPL2EX/SSGEX/SCCEX、chごとの8bit定位。仕様書への追従は5節) | 🚧 | `docs/design/chip-notes.md`「Y8960 の拡張ブロック」、`docs/interfaces/plugin-hwif.md`「Y8960 の拡張レジスタ」 |

---

## 3. 未確認事項

作ったが、エミュレータの音、またはGUIの目視で確かめていないもの。
ビルドとテストが通ることまでは確かめてある。音程・音量・発音の有無のように波形から数値で決まるものは、`fitom_render`で鳴らして`tools/render_measure/`で測る。音色の良し悪しとGUIの表示は人間が確かめる。
確かめたら行を消し、結果を`docs/worklog/`に書く(不具合が見つかったら4節へ移す)。

実機(FitomHwIF)では、まだ何も鳴らしていない。環境が整っていないため、実機での確認は項目ごとには載せない。

プロファイル名はFITOM_stagingの`config/profiles/`のもの(**確認済み**: FITOM_staging `45b5517`の各プロファイルの`devices[].chip`を数えた。見出しにはSF2を書いていない)。

**準備**
- [ ] FITOM_stagingの`bin/`を、FITOM_Xの今のビルドに入れ替える。FITOM_stagingで`setup.ps1 -Pull -Build`を走らせると、全リポジトリをpullし、ビルドして配置する。`-Pull`はFITOM_staging自身をpullしないので、先にFITOM_stagingをpullしておく(`7552175`より前の`setup.ps1`は、写す元をカレントディレクトリから引くので、FITOM_stagingのルート以外から走らせると別の`fitom.conf.json`が`bin/`に入る)。`bin/`はgit管理外でマシンごとに中身が違う。OPL4 AWMの直し(LFOのリセット・DAMP・重なったゾーン・発音中のピッチベンド)まで入れ替えたのは2台のうち1台だけ(**確認済み**: 2026年12月23日、`setup.ps1 -Build`の後の`bin/build_info.json`がFitomX `f016062`・YMEngine `0e16efd`で、dirtyは全部false)。入れ替えたかは、`bin/build_info.json`のFitomXが`f016062`以降、YMEngineが`0e16efd`以降かで分かる。`setup.ps1`はFITOM_Xを`windows-vs2026-x64-gui-imgui`の構成から配置するので、そのマシンでこの構成を一度作っておく。手で入れ替えるときは、次の組を揃える
  - 実行ファイルと`fitom_midi_rtmidi.dll`(実行ファイルだけだと、長い日本語のMIDIポート名が途中で切れる)、`glfw3.dll`、Boost 1.92のDLL
  - `YMFMEngine.dll`はYMEngine `e08120b`以降。それより前のDLLでは、OPZが全く鳴らない(**確認済み**: `fitom_render`で、YMEngine `3600db7`の頃のDLLと組み合わせて無音になった)。OPL4 AWMのエンベロープ・ビブラート・LFOのリセットが実チップと同じになるのは`0e16efd`以降(`docs/design/chip-notes.md`「OPL4 AWM」)。YMEngineを手で更新するときは、`git submodule sync`と`git submodule update --init`をする
  - `fitom_render`で使うFitomEmuIF.dllは`3d16a0f`以降、FitomSf2IF.dllは`12803b9`以降

**`emu_ibmpc`(SAA×2 / OPL2 / OPL3 / OPM / DCSG)**
- [ ] SAA1099: システム設定ダイアログ(GUI)でマスターピッチを430/450Hzへ変えると、発音中の音程が追従する。A4・ピッチベンド・ファインチューン・ビブラートと、プロファイルの`master_pitch`での追従は`tools/render_measure/pitch_controls.py`で測って確かめた

**`emu_psg_stereo`(SAA / SSGS / SSGS2 / SSGS3 / DSG / EPSG / SCC / DCSG)**
- [ ] DSG(YM2163)のGUI: パッチピッカーのDSGカテゴリにビルトインの20音色が並ぶ。内蔵リズム(CC#0=0x70)の一覧にDSGが出る。楽音と内蔵リズムの5パートが鳴ることは`tools/render_measure/presence.py`で測って確かめた

**`emu_opl` / `emu_opl_stereo`(OPL3 / OPL4 / Y8950[リズム])**
- [ ] Y8950のチャンネル名がGUIで`FM1`〜と表示される。`fitom_cli`のデバイス一覧では`Y8950`。YM3526(`chip: "OPL"`)を使うプロファイルはstagingに無い

**`emu_opll` / `emu_opll_stereo`(OPLL[リズム] / OPLLX / OPLLP / VRC7 / OPLLEX)**
- [ ] パッチピッカーのOPLLEX: CH番号→パッチ選択→カテゴリ「OPLLEX」→バンク「ROM Preset」に、`OPLL: `/`OPLLX: `/`OPLLP: `/`VRC7: `の接頭辞つきで60音色が並ぶ。試聴でその音色が鳴る。確定後、MIDIモニターのパッチ名も同じ表記になる。`FITOMBridge`にはテストが無く、ビルドが通ることまで確かめた

**プロファイルを問わないもの**
- [ ] vcpkgから取ったDear ImGui 1.92.8・GLFW 3.5.1で組んだ`fitom_gui`(GUI)が起動し、表示と操作が前と変わらない。版はサブモジュールのときと同じだが、GLFWは共有ライブラリになり、`glfw3.dll`が実行ファイルの隣に置かれる。ビルドとテストまでは確かめた
- [ ] システム設定ダイアログの部位ゲインのスライダー(GUI)と、その音。実物のFitomEmuIFと名前指定の部位ゲインに対応したエンジン(YMEngine/DSGemuEngine/DSAemuEngine)を組み合わせて鳴らしたことは無い。`CFITOM`/`FITOMBridge`層(物理チップの添字からポートへの対応とロック)はテストが通っておらず、`HWPlugin_Write`と並行しないことはロックを取る箇所を読んで判断しただけ
- [ ] 日本語のフォルダに置いたプロファイルで、`fitom_gui`(GUI)が起動し、プロファイル選択画面・ウィンドウタイトル・実行中のプロファイルの切替・パッチエディタの起動が正しく動く。パッチエディタは、FITOM_patch_editor `3adafeb`以降のビルドで見る(それより前は、日本語名のバンクを読めない)。`fitom_render`と`fitom_cli`では、日本語とハングルのフォルダで確かめた。`fitom_gui`は、同じマニフェストが入っていることだけをテストで確かめている
- [ ] 名前に日本語を含むMIDIポート(「USB オーディオ デバイス」等)が、MIDIポート設定ダイアログ(GUI)に最後まで表示され、保存したプロファイルから開ける。名前をUnicode版のAPIで取るようにした。英数字だけの名前の列挙は確かめた
- [ ] SF2直行パスのMIDIモニター表示と、CH設定ダイアログの窓の切替(GUI)
- [ ] レジスタダンプモニターのスクロールバー、チャンネルレベルメーターの束ねられたチップの表示(GUI。いずれも修正後の再確認)
- [ ] RtMidi 6.1.0(`vcpkg-ports/rtmidi`)で、実際のMIDI鍵盤からの入力で鳴る。鳴らしながらMIDIポート設定ダイアログ(GUI)でポートを付け替えても、終了しても落ちない。Windowsでのビルドと、WinMMのポートの列挙(`fitom_midi_rtmidi.dll`を直接呼んで、WinMMが返すポート数と一致)は確かめた。Linux(ALSA)・macOS(CoreMIDI)ではビルドしていない
- [ ] YMZ280B(PCMD8)で、CC#7を上げるほど大きく鳴る。PCMD8を使うプロファイルはstagingに無い。FitomEmuIFはPCMD8へ外部メモリのイメージを渡さないので、エミュレータでは鳴らせず、測れない(5節)

**外部との連携**
- [ ] 外部パッチエディタの4引数キオスク起動が、layered/device/drumそれぞれで正しい編集画面を開くこと。`kind="device"`は、プロファイルの`devices[]`に対応するHWプラグインDLLがロードできないと解決に失敗する(`FITOMConfig::buildDevice()`がDeviceEntryを作らないため)が、その場合の挙動は未検証
- [ ] 内部用MIDIパイプと実際のパッチエディタとの接続(PowerShellの簡易クライアントでの疎通確認までは実施済み)
- [ ] 内部用MIDIパイプの10本目の接続(ch9、起動時はリズムチャンネル)で、`CC#0=0x79`によりメロディチャンネルへ切り替えてから直接デバイス選択で試聴できること。コードを読んで判断しただけ
- [ ] マスターボリューム: システム設定ダイアログ(GUI)のスライダーで、エミュレータの出力の音量が変わる。マスターボリュームのSysExでの変化は`tools/render_measure/levels.py`で測って確かめた(FitomEmuIF `3d16a0f`、全チップで`40·log10(v/127)`と0.01dB以内)
- [ ] SF2直行パスのFitomSf2IFとFITOM_Xを組み合わせて、実時間(音声デバイス)で鳴らす。`fitom_render`のオフライン描画では鳴ること、`sf2_channel_windows`への振り分けは`tools/render_measure/sf2_render.py`で測って確かめた(FitomSf2IF `12803b9`のビルド)
- [ ] `fitom_render`: stagingのプロファイルでSMFを変換し、WAVを聴いて実時間で鳴らしたときと同じ音・同じテンポになっていること。`s16`/`s24`/`f32`それぞれが一般的なプレイヤーで開けること。FITOM_X側は、検証用プラグインで組の扱い・時刻とタイマーの位置・WAVのヘッダとサンプル値をテストで確かめた。実物のFitomEmuIF(`3d16a0f`のビルド)・FitomSf2IF(`12803b9`のビルド)と組み合わせて、変換が通り、FM/PSGの音程・音量、SF2で鳴ること、SF2とFMの発音の時刻が揃うこと(差0.1ms)、`FF 21`でMPU1へ送ったトラックがMPU1の`sf2_channel_windows`で鳴ることは、`tools/render_measure/`で測って**確認済み**

---

## 4. 既知の未対応・将来課題

**MIDI**
- SF2直行パスには、起動時にプロファイルの`master_volume`/`master_pitch`を送らない(値が変わったときだけSysExで送る)。HWプラグインへは起動時にも`HWPlugin_SetMasterVolume`で渡すので、SF2だけ扱いが違う。**確認済み**: `CFITOM::initDevices()`と`setMasterVolume()`/`setMasterPitch()`を読んで確認
- Poly Pressure / Channel Pressure
- CC#67 Soft Pedal(FM音源に対応するパラメータが無いため意図的に非対応)
- CC#2/CC#4 の変数分離
- `CInstCh::getLastDeviceIndex()`(GUIのMIDIモニターと`fitom_cli`のDevice表示)は、ノートが実際に鳴っているデバイス(`NoteHist::dev`)ではなく、レイヤーが解決したデバイス(`deviceIndex`)を返す。空きが無くフォールバック先のデバイスへ渡ったノートでは、表示が実際と食い違うはず。**確認済み**: コードを読んで確認。表示では確かめていない
- 外部MIDIクロック(0xF8)への同期は無い。コアには受け口(`MidiProcessor`の`clockEnabled_`→`CInstCh::midiClockCallback()`)があるが処理は空で、RtMidiバックエンドはTiming Clockを受信時に捨てている(`ignoreTypes`)。**確認済み**: コードを読んで確認

**チップドライバ**
- OPN2/OPNA系のハードウェアLFOは使わない。`COPNA::init()`がレジスタ`$22`に0を書き、`$B4+ch`にはL/Rのビットだけを書くので、音色の`hw.AMS`/`hw.PMS`とCC#14/15は効かない(**確認済み**: `OPN2_new.cpp`・`OPN_new.cpp`を読んだ)。対応するなら、OPM/OPZのハードウェアLFO(`docs/proposals/opm-opz-hw-lfo.md`)と揃える
- OPK(YM7116)/OPK2(YM7129)のドライバ(旧実装は`legacy/src/OPK.cpp`にある。**確認済み**: `DeviceFactory.cpp`に生成処理が無く、`Config.cpp`に`chip`名の対応も無いことをgrepで確認)
- SD1/MA3/MA5/MA7のドライバ(パッチ種別とVoiceGroupの対応表だけがある。**確認済み**: `DeviceFactory.cpp`に生成処理が無いことと`Config.cpp`の対応表を読んで確認)
- チップファミリーをまたぐフォールバック(旧FITOMの互換リスト相当)。ファミリー内のフォールバックは`acceptsFallback`で実装済み(`docs/design/chip-drivers.md`「フォールバック」)。OPLL系のROMプリセットは、OPLLEXへ落ちるもの以外はチップ間でフォールバックしない(ROMの中身が実機ごとに違うため)
- OPM/OPZ ハードウェアLFO: 設計検討完了。着手前の土台(`$38+ch`のドライバ側保持、`reset()`のLFOレジスタ初期化)は済み。波形・SELECTのCCと第2LFOは未着手。`docs/proposals/opm-opz-hw-lfo.md`
- SCCの波形バンク番号が常に0: `CSCC::setWaveBankNo()`がどこからも呼ばれておらず、複数の`sccwave`バンクを音色データ側から使い分ける経路が無い。バンク0だけなら動作する
- AWM(YMF278)はSwPatchの参照を解決するが音に反映しない。チャンネルLFOも動かないので、SwPatchのビブラートもCC#1のビブラートも効かない(**確認済み**: `tools/render_measure/pitch_controls.py`で±0.1セント)。波形ヘッダが持つビブラートとトレモロ(ROMの音色の一部)は掛かる。ピッチベンドとファインチューン(RPN#1)は効く。`COPL4AWM`は音量計算・`onNoteOn()`の対象外で、実機のLFO/VIBビット(レジスタ`0x80-0x97`)と波形側の設定を整合させる設計が要る(`docs/design/patch-resolution.md`)
- OPL4 AWMのRAMに置いた波形(384〜511番、バンクファイルの`wave_table_header`)は、エミュレータでだけ鳴る。実機のRAMへ波形を書き込むのはHWプラグインの役目だが、FitomHwIFにOPL4のRAMへの書き込みがまだ無い(**確認済み**: 2026年12月21日のソースを読んだ)。実機での鳴り方は**未検証**(`docs/design/chip-notes.md`「OPL4 AWM」)
- CAdPcmZ280 (YMZ280B/PCMD8) の旧FITOM実装との詳細突き合わせ
- OPL系・OPLL系のF-Numberの精度が粗く、低めにずれる(**未確認の候補**、計算のみ)。F-Numberの表はA4を内部値580(OPL2、3.579545MHz)のように1024未満の値で持ち、`updateFreq()`がそれを切り捨てで縮めてレジスタへ書く(OPLは`>>1`、OPLLは`>>2`)。OPLLのレジスタ値は1オクターブで約85〜172しか使わず、低い側の音で最大十数セント低くなる計算。全ノートについて、レジスタ値から実チップの周波数を求めてセントの誤差を並べれば決まる(`tests/test_fm_clock.cpp`の換算式が使える)。直すなら、blockを1つ下げて上位ビットを使うか、丸めて縮める
- `DEVICE_OPN3_L3`(YMF297のOPL3部)のクロックの換算は、OPL3と同じ÷4にしている(**未確認の候補**: YMF297のクロックとFM部の分周を確かめていない)。stagingにこのチップを使うプロファイルは無い
- OPLLEX: hwbank.jsonの`builtin`エントリ(`patch_type="OPLLEX"`)経由の名指し参照は未配線(ALGフィールドからは0-7を直接指定できる)
- SSGS3のAMM(MPEG Audioコーデック)部
- OPZの固定周波数モード: 利用者向けマニュアルは未対応としている。`COPM::updateVoice()`は`ext.FIX`が0でないときレジスタ`$80`のbit5を立ててDT2を書かない。OPZはこれで固定周波数モードに入り、音程はノートによらず一定になる。周波数は、`$40`の上位(fix range、R)・下位(fix frequency、F)と、裏の`$40`の下位(FINE)で決まり、約`16Hz × 2^R × (F + FINE/16)`(F=0は0.5として数える)。位置はOPMのDT1・MULとOPZの`DT3`と同じなので、音色の`DT1`・`MUL`・`DT3`で変わる(**確認済み**: `fitom_render`とYMEngine `e08120b`のDLLで、R=3・F=4と、R=5・F=0・FINE=8が、どちらも512.05Hz。前者はノート48/60/72で同じ)。固定周波数を音色でどう指定するかは決めていない
- SSGS/SSGS2のADPCM部のコーデックは、エミュレータ(EPSGemuEngine)がYMZ280Bと同じ4bit ADPCMと仮定している。鳴ることは測って確かめたが、実機と同じ音かは分からない
- 周期で音程を決めるPSG系(DCSG・SCC等)は、共有の周期テーブルを高いオクターブへ右シフトで縮めるときに切り捨てるので、A6付近で約+15セントずれる(**確認済み**: `tools/render_measure/`で測った。DCSGはA2〜A5で+1.7セント、A6で+15.4セント)。シフトで四捨五入すれば、ずれはそのオクターブの1段の半分以内になる
- OPL4 AWMはマスターピッチを読まない。`COPL4AWM::getFnumber()`はALSAと同じ基準点からの計算で、F-numberテーブルもマスターピッチも使わない。ROM波形の校正値(`pitch_offset`)は440Hz基準で、マスターピッチを変えてもAWMだけ音程が変わらない。**確認済み**: コードを読み、`tools/render_measure/pitch_controls.py`で測った(GMバンク16番のA4が440.23Hz、`master_pitch`を430/450にしても変わらない)
- SCC・SAA1099・ADPCM-B・YMZ280Bは、ラウドネス(GM2の`40·log10(L/127)`dBの目盛り)を線形のゲインのレジスタへそのまま写しているので、CC#7・ベロシティのdB上の効きがFM・SSG・DCSGの半分になる。**確認済み**(SCC・SAA1099。`tools/render_measure/levels.py`): CC#7=16でSCCは-17.8dB、SAA1099は-20.9dB、OPNA・SSG・DCSGは-36〜-39dB(DCSGは-28dBより下を消音にする)。SCC・SAA1099は実機も線形の掛け算(`docs/design/chip-notes.md`「音量レジスタの変換則」)。実機のレジスタが線形かは**未確認の候補**(YMZ280Bのエミュレータ[EPSGemuEngine、MAME由来]は線形。ADPCM-Bのエミュレータの扱いは見ていない。YMZ280Bのデータシートは記載が無い)。実機の出力を測るか、YM2608のアプリケーションマニュアル等でADPCM-Bのボリュームの定義を見れば決まる。直すなら、レジスタへ`(L/127)^2`に比例する値を書く

**パッチの解決**
- レイヤーの`voice_patch_type`に0x70(内蔵リズム)を書くと効く。`PatchManager::resolveTriple()`が値の範囲を見る前に0x70を内蔵リズムの解決へ回すため。`hw_bank`がチップの選択、`hw_prog`がchの番号として働く。`docs/manuals/layered-patch-reference.md`(「実際に使うのは1–0x6Fと0x7F」)と`patchbank.schema.json`(「0x70-0x7Eは予約」)は効かない前提で書いている。コードと文書のどちらに合わせるかは未決(`docs/plans/code-review-findings.md`の2-31)。**確認済み**: `resolve()`と`resolveTriple()`を読んで確認。鳴らしてはいない

**設定の読み込み**
- YMZ771(SSGS3)の`stereo_pair`は組になる。`FITOMConfig::subDeviceAcceptsStereoPair()`はSSGS3を組の対象外にしているが、この判定は複合デバイスのサブデバイスにしか掛からず、SSGS3は複合デバイスに展開されないため。`docs/manuals/profile-reference.md`の`stereo_pair`の注意は「YMZ771は組にならない」と書いている。コードと文書のどちらに合わせるかは未決(`docs/plans/code-review-findings.md`の2-10)。**確認済み**: `FITOMConfig::buildDevice()`の単独のチップの分岐と、組み合わせ処理を読んで確認。プロファイルを読み込んではいない
- `auto_devices`が返すデバイスは`hw_plugins`のループの中で作られ、`loadSf2Banks()`より前になるので、`chip:"SF2"`を返しても`soundfonts`の一覧は空で渡る。SF2の宣言の数え上げも`devices[]`しか見ないので、`sf2_banks`があるとSF2が宣言されていないとして扱われる(`docs/plans/code-review-findings.md`の2-11)。**確認済み**: `FITOMConfig`の読み込みの順を読んで確認。FitomSf2IFの`HWPlugin_Enumerate`は`chip`を持たないエントリを返すので、今は未知のチップとして作られる(FitomSf2IF `ae15e91`を読んだ結果。originの最新は見ていない)

**HWプラグインの部位ごとのゲイン**
- `devices[]`側の記述を変えると`params`が一致しなくなり、保存済みの`part_gains`が掛からなくなる(読み込み時に警告は出る)。GUIから付け替える手段は無い
- `extra_slot`の2ポート目(`port2`)の部位は扱わない
- `fitom_cli`には値を変える手段が無い(保存済みの値は読み込み時に適用される)
- 同じparamsのデバイスを同時に2つ開けないことを前提にしている(FitomEmuIFは1チップ1ハンドル)。崩れるとparamsでは1台に決まらない

**Y8960**
- カートリッジ側のミキサー(ブロックごとの音量 0x7FF7-0x7FFE)はカートリッジのメモリマップドI/Oで、チップドライバの対象外。扱うならHW I/Fプラグイン側の部位ゲインとして実装する
- OPL2EX内蔵ADPCM-Bの分周比をY8950と同一としているのは**推測**(仕様書に記載が無い。レジスタ配置がY8950と同一であることから類推)。DSAemuEngineも同じ前提で、同じ波形・同じノートをY8950(YMFMEngine)と同じ速さで再生する(**確認済み**: `tools/render_measure/presence.py`、差は+0.07セント)

**GUI**
- 他画面(デバイス一覧・パッチ一覧・音色エディタ等)への導線
- 内部用MIDIパイプ経由の音色試聴連携(GUIからのSysEx送出、パッチエディタ本体との結合)
- `sf2_channel_windows`を一覧編集する専用ダイアログ(チャンネル単位の切替はCH設定ダイアログにある。`docs/design/sf2-direct-path.md`「GUI」)
- チャンネルレベルメーターのサブデバイスの表示順(現状はConfig側の生成順)

**記録・出力**
- VGMレコーディング: 設計検討完了・実装未着手。`docs/proposals/vgm-recording.md`。SMFからのVGM出力は、サンプル単位の時計を持つ`fitom_render`に足す方針

**ビルド**
- `vcpkg-ports/rtmidi`は、上流のvcpkgのrtmidiが6.0.0までしか無いことと、Windowsのポート名をUnicode版のAPIで取らせる(`UNICODE`を定義して組む)ために持っているoverlay port。上流が6.1.0以上になり、`UNICODE`の定義も要らなくなったら、このディレクトリと`vcpkg.json`の`overlay-ports`を消す
- 依存ライブラリをvcpkgから取る構成は、Windows(`windows-vs2026-x64`、x64-windows)でだけ組んだ。Linux・macOSでは組んでいない(vcpkgの既定のtripletは静的リンクで、Boost.Logのリンク方式の定義はvcpkgのBoostが伝える前提)
- 呼び出し元の無いコード: `ISoundDevice::reset()`(複合デバイスが子へ転送するだけ)、`core/src/Fnum.h`/`Fnum.cpp`の`CFnumTable`(グローバル`theFnum`は生成される)、`CFITOM::getDeviceVoiceType()`、`calcEffectiveLevel`(宣言のみで定義が無い)と`linearToDb`(`VoiceProcessor.h`)、`CAdPcmBase::resolvePcmEntry()`、`PatchManager::loadDrumBankJson()`(実際に使うのは`loadDrumKitJson()`)、内部用MIDIパイプの`MidiInDevice::listenPipe`。**確認済み**: grepで参照を数えて確認

**設定スキーマ**
- `profile.schema.json`の`hw_banks[].group`の`enum`は`EPSG`/`DCSG`/`SAA`/`SCC`/`SCCP`を許すが、読み込みは警告を出してそのバンクを捨てる(PSG系は`SSG`のバンク空間を共有するため)。スキーマの検証は通るのに読まれない。`enum`から外すか、説明に書くかは未決(**確認済み**: `FITOMConfig::loadDrumBanks()`のPSG系の分岐と、スキーマの`enum`を読んだ)

---

## 5. 周辺リポジトリの追従状況

各行は、その行に書いた版(コミット)を読んだ時点の状態。FitomEmuIF・FitomHwIF・FitomSf2IF・FITOM_stagingは2026年10月25〜26日、Y8960_Cartridgeは11月9日に見直した(**確認済み**: 各リポジトリをfetchし、origin側の最新を読んで確認)。

| リポジトリ | 状況 |
|---|---|
| FitomEmuIF | 部位ゲインに追従済み。外部メモリの対応表にOPL2EXの`ADPCM_B`、SSGS/SSGS2の`PCM`がある(`2d0e443`)。`HWPlugin_SetMasterVolume`(振幅は(値/127)²)とオフライン描画の組を実装済み(`3d16a0f`)。PCMD8(YMZ280B)へは外部メモリのイメージを渡さない(`pcm_mappings_for_chip()`に項目が無い。**確認済み**: ソースを読んだ)ので、エミュレータのYMZ280Bは波形が無く鳴らない。`IHWPlugin.h`の写しは`faaf183`の版。現行との差は、オフライン描画の書き込みの反映を「64フレームの境界まで遅らせてよい」とするコメントだけで、ABIは同じ |
| FitomHwIF | 部位ゲインに追従済み(部位を0個返す実装)。`HWPlugin_SetMasterVolume`とオフライン描画の組は、実機なので実装しない。`IHWPlugin.h`の写しは`faaf183`の版(`5a97edc`)。現行との差はオフライン描画のコメントだけで、FitomHwIFには関係しない |
| FitomSf2IF | オフライン描画の組を実装済み(`12803b9`)。部位ゲインと`HWPlugin_SetMasterVolume`はエクスポートしない(SF2のデバイスにはマスターボリュームをSysExで送る)。`IHWPlugin.h`の写しは`faaf183`の版と同一。fluidsynthが64フレーム単位で合成するので、書き込みの反映は次の64フレームの境界まで遅れる(FitomSf2IFのテストで**確認済み**、`b64b307`)。契約はこれに合わせて、書き込みの反映を次の64フレームの境界まで遅らせてよいとしており、`fitom_render`はMIDIイベントを64フレームの格子に揃えて送る。`fitom_render`と組み合わせて鳴り、FMと発音の時刻が揃うことを測った(`12803b9`のビルド、`tools/render_measure/sf2_render.py`)。FitomSf2IFの`docs/STATUS.md`は同期の方法を「描画の頭に空フレームを置く」と書いていて、実際の方法と食い違う。FitomSf2IF側で直す |
| DSAemuEngine | Y8960のSSG部を`SSGEX`の名前で公開し、旧名`SSGS`を受け付けない(`46c2fbe`) |
| FITOM_staging | `config_schema/`の写しはFITOM_Xの`8e60629`の版(`b4c8f15`。**確認済み**: 11本とも中身が一致)。`emu_msx2pp`プロファイルは、Y8960の5ブロック(OPLLEX/OPL2EX/SSGEX/SCCEX/OPM)を1個ずつ載せている(10月25日にorigin `ef55367`まで読んで確認) |
| YMEngine | `e08120b`(2026年12月14日)で、ymfmを上流からフォークのymfm-fix(`b0c1d2a`)に替えた。OPZは実チップの実測とYM2414-LLEに合わせてあり、`COPZ`はこの割り当てで書く(`docs/design/chip-notes.md`「OPM系」)。OPLL系のEG、OPN系のSSG-EG、ADPCM-Bの終端の扱いも変わった(YMEngineの`doc/CHANGELOG.md`)。FM系の音程・発音の有無・音量・チャンネルの再利用・音程の操作は、替える前後のDLLで変わらない(**確認済み**: `tools/render_measure/`の5本。持続音が中心なので、EGとADPCM-Bの終端の違いは測れていない)。`e205dc1`と`0e16efd`(12月22日)でymfm-fixを`7c4ea3a`まで進め、OPL4 AWMのエンベロープ(前は2倍の速さ)・ビブラート・LFOのリセット・DAMP・疑似リバーブが実チップに合った。`COPL4AWM`のLFOのリセットとDAMPの書き方は、この版に合わせてある。ymfmのAWMは、KEYON=1のままreg 0x68を書いた後、同じ描画のKEYON=0を取りこぼす(`docs/design/chip-notes.md`「OPL4 AWM」。発音中のCC#10とノートオフが同時に来ると音が止まらない) |
| FmGenEngine | A4の音程が、出力のサンプルレートによって数セントずれる。`emu_fmgen_opn`のOPN系(7,159,090Hz)で、44.1kHzでは-3.6セント、48kHzでは+5.5セント、96kHzでは-7.6セント(**確認済み**: `tools/render_measure/fm_pitch.py`で測定)。同じドライバ・同じクロック・同じレートのYMFMEngineは±0.1セント以内なので、FITOM_Xの外の問題。**推測**: FmGenEngine(fmgen)のレート変換の丸め。コードは読んでいない |
| FITOM_patch_editor | Windowsで日本語などのパスを扱えるようにした(`3adafeb`。FITOM_Xと同じマニフェスト。日本語名とハングル名のバンクの読み書きは、FITOM_patch_editorのセッションが走らせて確かめた。GUIは起動していない)。コードにOPLLEX/SSGEX/SCCEXが無い。SSGS_ADPCMとSILENCEは手元に写した`chip-capabilities.json`に出てくるだけ |
| Y8960_Cartridge | 仕様書`doc/spec/Y8960_Specifications.xlsx`の`e9094fa`(10月26日、v0.9.4)の版に追従済み(**確認済み**: 仕様書の各シートの番地を、設計文書・契約の表とドライバのコードに突き合わせた)。仕様は変更が続いている。仕様書が変わったかは、Y8960_Cartridgeで`git log -1 --format=%h -- doc/spec/Y8960_Specifications.xlsx`が`e9094fa`のままかで分かる。変わっていたら`docs/interfaces/plugin-hwif.md`「Y8960 の拡張レジスタ」と`docs/design/chip-notes.md`「Y8960 の拡張ブロック」を見直す |

