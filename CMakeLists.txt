cmake_minimum_required(VERSION 3.24)

# GUIの依存(Dear ImGui / GLFW)はvcpkg.jsonの"gui"機能に分けてある。vcpkgの
# ツールチェーンはproject()の中でマニフェストを解決するため、機能の選択は
# project()より前に決めておく。
option(FITOM_GUI_IMGUI "Dear ImGui GUI (apps/fitom_gui) をビルド" OFF)
if(FITOM_GUI_IMGUI)
    list(APPEND VCPKG_MANIFEST_FEATURES "gui")
endif()

project(FITOM VERSION 2.0.0 LANGUAGES CXX)

if(NOT VCPKG_TOOLCHAIN)
    message(FATAL_ERROR
        "依存ライブラリは vcpkg で取得します。vcpkg のツールチェーンが指定されていません。\n"
        "  環境変数 VCPKG_ROOT に vcpkg のルートを設定してプリセットで configure するか、\n"
        "  -DCMAKE_TOOLCHAIN_FILE=<vcpkg のルート>/scripts/buildsystems/vcpkg.cmake を指定してください。")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# MSVC: 複数ソースファイルの並列コンパイル時、複数のcl.exeプロセスが
# 同一の.pdbファイルへ同時書き込みしようとして衝突する
# (C1041: プログラム データベースを開けません) ことがあるため、
# mspdbsrv.exe経由でPDB書き込みを直列化する /FS を全ターゲットに適用する。
# (サブディレクトリ側のターゲットにも確実に適用されるよう、トップレベルで
#  グローバルに設定する)
if(MSVC)
    add_compile_options(/FS)
endif()

# -------------------------------------------------------
#  ビルドオプション
# -------------------------------------------------------
option(FITOM_BUILD_BACKEND_HWIF      "HW I/F バックエンド DLL をビルド"           ON)
# RtMidi によるクロスプラットフォームMIDIバックエンド。
# Windows(WinMM API)/Linux(ALSA)/macOS(CoreMIDI)を1つのDLLでカバーする。
option(FITOM_BUILD_BACKEND_MIDI_RTMIDI "RtMidi MIDI バックエンド DLL (クロスプラットフォーム)" ON)
# 名前付きパイプ(Windows)/UNIXドメインソケット(Linux/macOS)経由の内部専用
# MIDIバックエンド。外部プロセス(例: 別プロジェクトのパッチエディタ)から
# ローカルのみでFITOM_Xへメッセージを送るための、クロスプラットフォームな
# バックエンド。詳細はdocs/interfaces/plugin-midi-pipe.md参照。
option(FITOM_BUILD_BACKEND_MIDI_PIPE "内部用MIDIパイプ バックエンド DLL (クロスプラットフォーム)" OFF)
option(FITOM_BUILD_TESTS             "Catch2 テストをビルド"                       ON)

# -------------------------------------------------------
#  コンパイラ設定
# -------------------------------------------------------
if(MSVC)
    add_compile_options(/utf-8 /W4 /wd4100 /wd4505)
    add_compile_definitions(
        # 重要: vcpkgのboost-logバイナリはWindows 8以降を対象にビルドされて
        # おり、Boost.Logは対象Windowsバージョンに応じて内部名前空間を
        # 切り替える設計になっている (Windows7以下=v2_mt_nt6、
        # Windows8以降=v2_mt_nt62)。_WIN32_WINNT=0x0601(Windows7)のまま
        # だと、ヘッダー側がv2_mt_nt6名前空間でコンパイルされる一方、
        # リンクされるバイナリはv2_mt_nt62名前空間のシンボルしか持たず、
        # 全てのBoost.Logシンボルが未解決になる (LNK2001/LNK2019多発)。
        # vcpkgのビルド環境に合わせて0x0602(Windows8)以上を指定する。
        _WIN32_WINNT=0x0602
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

# -------------------------------------------------------
#  依存ライブラリ(すべて vcpkg.json から取得する)
#  Boost: コードが使うのは log(と date_time)と format だけ。
#         format はヘッダオンリー。thread はコードから直接は使っていないが、
#         find_package の必須コンポーネントに残っている。
# -------------------------------------------------------
find_package(nlohmann_json CONFIG REQUIRED)

# Boost.Log は共有ライブラリか静的ライブラリかで名前空間が変わる
# (v2_mt_* / v2s_mt_*)。vcpkg の Boost::log はリンク方式に合った
# BOOST_LOG_DYN_LINK を自分で伝えるので、ここでは定義しない(vcpkg の既定の
# triplet は、Windows が共有、Linux/macOS が静的)。
find_package(Boost 1.71 REQUIRED COMPONENTS
    thread
    log             # Boost.Log (ロギング)
    log_setup
)

# -------------------------------------------------------
#  サブプロジェクト
# -------------------------------------------------------

# プラグイン SDK (ヘッダのみ: IMidiPlugin.h / IHWPlugin.h)
add_subdirectory(plugin_sdk)

# コアライブラリ (fitom_core static lib)
add_subdirectory(core)

# 実行ファイルのコードページをUTF-8にする(Windowsのみ)。JSONの中のパスはUTF-8で、
# コアもHWプラグインもそれをcharの文字列のままファイルのAPIへ渡す。Windowsでは
# charのAPIがプロセスのコードページで読むため、これが無いと日本語などのパスが
# 開けない。コードページはプロセスに1つで、読み込んだDLLにも効く。
function(fitom_use_utf8_codepage target)
    if(MSVC)
        target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/apps/utf8_codepage.manifest")
    endif()
endfunction()

# CLIモニターツール (コア機能を評価するためのテキストコンソール版)
option(FITOM_BUILD_CLI "fitom_cli (テキストコンソールモニター) をビルド" ON)
if(FITOM_BUILD_CLI)
    add_subdirectory(apps/fitom_cli)
endif()

# SMF→WAV のヘッドレス変換器 (オフライン描画に対応したHWプラグインを使う)
option(FITOM_BUILD_RENDER "fitom_render (SMF→WAV 変換器) をビルド" ON)
if(FITOM_BUILD_RENDER)
    add_subdirectory(apps/fitom_render)
endif()

# バックエンド DLL (各自が fitom_core に非依存の独立 DLL)
if(FITOM_BUILD_BACKEND_HWIF)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/backends/hw_if/CMakeLists.txt")
        add_subdirectory(backends/hw_if)
    else()
        message(WARNING
            "FITOM_BUILD_BACKEND_HWIF=ON ですが backends/hw_if/ が存在しません。"
            " HW I/F バックエンド DLL のビルドをスキップします。"
            " FitomHwIF の共有ライブラリを別途ビルドして配置してください。")
    endif()
endif()
if(FITOM_BUILD_BACKEND_MIDI_RTMIDI)
    add_subdirectory(backends/midi_rtmidi)
endif()
if(FITOM_BUILD_BACKEND_MIDI_PIPE)
    add_subdirectory(backends/midi_pipe)
endif()

# GUI
if(FITOM_GUI_IMGUI)
    # vcpkgのglfw3は、waylandの機能を選ばない限りLinuxではX11だけで組まれる。
    find_package(glfw3 CONFIG REQUIRED)
    find_package(imgui CONFIG REQUIRED)
    find_package(OpenGL REQUIRED)

    add_subdirectory(gui/bridge)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/apps/fitom_gui/CMakeLists.txt")
        add_subdirectory(apps/fitom_gui)
    else()
        message(WARNING "FITOM_GUI_IMGUI=ON ですが apps/fitom_gui/ が存在しません。スキップします。")
    endif()
endif()

# テスト
if(FITOM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
