#pragma once
// 落ちた時の記録。crash フォルダに、落ちた理由・場所 (関数の呼び出し順)・その時の画面と譜面などを書いたテキストを残す
// (Windows はデバッガーで開けるミニダンプも)。どこにも送らず、この機器の中にだけ置く。
#include <filesystem>
#include <string>

namespace crash {

    enum class Info { Scene, Chart, Graphics, Audio, Count };

    // 起動の最初に 1 回だけ呼ぶ。dir はゲームのフォルダ (この中の crash に書く)
    void Install(const std::filesystem::path& dir);

    // 落ちた時に書く情報。落ちてからでは安全に調べられないものを、変わった時に渡しておく
    void Set(Info info, const std::string& text);

    // 受け止めた例外や描画デバイスの喪失など、落ちる前に分かった時の記録。書いたファイルのパスを返す (書けなければ空)。
    // notice: 次の起動で知らせる。thrown: メインスレッドで最後に例外を投げた場所も書く (Windows のみ)
    std::filesystem::path Report(const std::string& reason, bool notice, bool thrown = false);

    // 前回落ちた時の記録のパス (無ければ空)。1 回だけ返す
    std::filesystem::path TakeNotice();
}
