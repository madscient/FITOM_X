// tests/test_windows_codepage.cpp
// Windowsの実行ファイルが、ASCII以外の文字を含むパスを扱えることのテスト。
//
// コードページは実行ファイルのマニフェストで決まり、プロセスに1つしか無い。
// テスト本体はシステムのコードページで動くので、ここでは作った実行ファイルの
// マニフェストを読み、fitom_renderは別のプロセスとして走らせる。

#include <catch2/catch_test_macros.hpp>
#include "fitom/Config.h"
#include "fitom/PatchManager.h"
#include <nlohmann/json.hpp>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

std::wstring widen(const std::string& utf8)
{
    if (utf8.empty()) return {};
    const int size = static_cast<int>(utf8.size());
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), size, nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), size, w.data(), static_cast<int>(w.size()));
    return w;
}

std::string toUtf8(const fs::path& path)
{
    return path.u8string();
}

std::string manifestOf(const fs::path& exe)
{
    HMODULE module = LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (!module) return {};
    std::string text;
    // 1 = 実行ファイル自身のマニフェスト(CREATEPROCESS_MANIFEST_RESOURCE_ID)、24 = RT_MANIFEST。
    if (HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(24))) {
        if (HGLOBAL data = LoadResource(module, found)) {
            text.assign(static_cast<const char*>(LockResource(data)), SizeofResource(module, found));
        }
    }
    FreeLibrary(module);
    return text;
}

void writeJson(const fs::path& path, const json& j)
{
    std::ofstream(path) << j.dump(2);
}

std::string readAll(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

#if defined(FITOM_TEST_RENDER_EXE)
// 終了コードを返す。起動できない・終わらないときは-1。
long run(const fs::path& exe, const std::vector<fs::path>& args, const fs::path& cwd)
{
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    for (const auto& a : args) cmd += L" \"" + a.wstring() + L"\"";

    // 子プロセスに引き継がれる。異常終了したときにダイアログを出さず、終了コードで分かるようにする。
    const UINT previousMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                                        CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi);
    SetErrorMode(previousMode);
    if (!started) return -1;

    long result = -1;
    DWORD code = 0;
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    } else if (GetExitCodeProcess(pi.hProcess, &code)) {
        result = static_cast<long>(code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return result;
}
#endif

} // namespace

TEST_CASE("Windows executables declare UTF-8 as their active code page", "[windows][codepage]")
{
    std::istringstream list(FITOM_TEST_EXECUTABLES);
    int count = 0;
    for (std::string exe; std::getline(list, exe, '|');) {
        if (exe.empty()) continue;
        ++count;
        INFO(exe);
        const std::string manifest = manifestOf(widen(exe));
        CHECK(manifest.find("activeCodePage") != std::string::npos);
        CHECK(manifest.find(">UTF-8<") != std::string::npos);
    }
    CHECK(count > 0);
}

#if defined(FITOM_TEST_RENDER_EXE)
TEST_CASE("fitom_render reads the profile, bank, plugin config and SMF from non-ASCII paths",
          "[windows][codepage][render]")
{
    // 「表」「ソ」はCP932の2バイト目が'\\'になる文字、ハングルはCP932に無い文字。
    const fs::path dir = fs::temp_directory_path() / widen("fitom_test_日本語 表ソ_한국어");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / widen("バンク"));

    writeJson(dir / widen("バンク") / widen("波形.samplezonebank.json"), {
        {"name", "codepage test bank"},
        {"patches", json::array({
            {{"prog", 0}, {"name", "p"}, {"zones", json::array({ {{"wave_index", 1}} })}}
        })}
    });
    const fs::path pluginConfig = dir / widen("プラグイン.json");
    writeJson(pluginConfig, json::object());

    const fs::path profile = dir / widen("設定.profile.json");
    writeJson(profile, {
        {"profile_name", "codepage test"},
        {"devices", json::array()},
        {"hw_plugins", json::array({
            {{"name", "stub"}, {"dll", FITOM_TEST_HWPLUGIN_PARTS},
             {"profile", toUtf8(pluginConfig)}, {"auto_devices", true}}
        })},
        {"banks", {{"hw_banks", json::array({
            {{"group", "AWM"}, {"bank", 0}, {"file", "バンク/波形.samplezonebank.json"}}
        })}}}
    });

    // 1拍だけの空のSMF。
    const unsigned char smf[] = {
        'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
        'M', 'T', 'r', 'k', 0, 0, 0, 4, 96, 0xFF, 0x2F, 0
    };
    const fs::path midi = dir / widen("曲.mid"), wav = dir / widen("出力.wav");
    std::ofstream(midi, std::ios::binary).write(reinterpret_cast<const char*>(smf), sizeof(smf));

    const long code = run(widen(FITOM_TEST_RENDER_EXE), {profile, midi, wav}, dir);
    // ログは作業ディレクトリに出る。バンクが開けなくても終了コードは0なので、ログで確かめる。
    const std::string log = readAll(dir / "fitom_render.log");
    INFO(log);
    CHECK(code == 0);
    CHECK(fs::exists(wav));
    CHECK(log.find("SampleZoneBank loaded: codepage test bank") != std::string::npos);
    CHECK(log.find("Cannot open") == std::string::npos);

    fs::remove_all(dir, ec);
}
#endif

TEST_CASE("FITOMConfig::loadProfile returns false when a path cannot be converted",
          "[windows][codepage][config]")
{
    // UTF-8のこのバイト列を、このプロセスのコードページで読めないときだけ意味がある
    // (CP932では読めない。1バイトの文字だけのコードページでは読めてしまう)。
    const std::string name = "日本語 表ソ.samplezonebank.json";
    try {
        const fs::path convertible = name;
        SUCCEED("このコードページでは変換できる");
        return;
    } catch (const std::system_error&) {
    }

    const fs::path path = fs::temp_directory_path() / "fitom_test_unconvertible.profile.json";
    writeJson(path, {
        {"profile_name", "unconvertible"},
        {"devices", json::array()},
        {"banks", {{"hw_banks", json::array({
            {{"group", "AWM"}, {"bank", 0}, {"file", name}}
        })}}}
    });
    fitom::FITOMConfig cfg;
    fitom::PatchManager pm;
    bool loaded = true;
    CHECK_NOTHROW(loaded = cfg.loadProfile(path, &pm));
    CHECK_FALSE(loaded);
}
