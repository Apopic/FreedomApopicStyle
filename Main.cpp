#include "System.h"

#ifndef __ANDROID__
int WINAPI WinMain(_In_ HINSTANCE hInstance, _In_opt_  HINSTANCE hPrevInstance, _In_ LPSTR lpCmdLine, _In_ int nShowCmd) {
	// 想定していない例外で落ちる時も、原因をダイアログに出し、記録を残してから終わる
	crash::Install(GetExecutablePath());
	auto fail = [](const std::string& reason) {
		const fs::path log = crash::Report(reason, false, true);
		ShowErrorDialog("エラーのため終了します。\n原因: " + reason + (log.empty() ? "" : "\n\n記録: crash\\" + pathtext::ToU8(log.filename())));
	};
	try {
		// --check-replays <フォルダ> [--report <ファイル>]: リプレイを画面なしで再生して、判定の結果が変わっていないかを確かめる (System/Verify.cpp)
		// --script <台本> [--report <ファイル>]: 台本どおりに動かして、選曲・演奏・記録・リプレイを確かめる (System/ScriptTest.cpp)
		fs::path checkFolder, report, script;
		int argc = 0;
		if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
			for (int i = 1; i + 1 < argc; ++i) {
				if (std::wstring_view(argv[i]) == L"--check-replays") { checkFolder = argv[++i]; }
				else if (std::wstring_view(argv[i]) == L"--script") { script = argv[++i]; }
				else if (std::wstring_view(argv[i]) == L"--report") { report = argv[++i]; }
			}
			LocalFree(argv);
		}
		std::unique_ptr<Game> game = std::make_unique<Game>(!checkFolder.empty());
		if (!checkFolder.empty()) { game->VerifyBegin(checkFolder, report); }
		else if (!script.empty()) { game->ScriptBegin(script, report); }
		game->Main();
		if (game->Verify.Active) { return game->Verify.Done ? game->Verify.ExitCode : 1; }
		if (game->Script.Active) { return game->Script.Done ? game->Script.ExitCode : 1; }
	}
	catch (const std::exception& e) {
		fail(DescribeException(e));
		return 1;
	}
	catch (...) {
		fail("不明な例外");
		return 1;
	}
	return 0;
}
#else
#include <android_native_app_glue.h>
#include "Platform/Android/AndroidInternal.hpp"
// NativeActivity の入口 (native_app_glue がゲーム用のスレッドで呼ぶ)
void android_main(android_app* app) {
	andr::Attach(app);
	crash::Install(GetExecutablePath());
	try {
		std::unique_ptr<Game> game = std::make_unique<Game>();
		game->Main();
	}
	catch (const std::exception& e) {
		crash::Report(DescribeException(e), false);
		ShowErrorDialog(std::string("エラーのため終了します。\n原因: ") + DescribeException(e));
	}
	catch (...) {
		crash::Report("不明な例外", false);
		ShowErrorDialog("エラーのため終了します。\n原因: 不明な例外");
	}
	// ゲームが終わったらアクティビティも閉じ、破棄の知らせが来るまでイベントを処理する
	ANativeActivity_finish(app->activity);
	while (!app->destroyRequested) {
		int events = 0;
		android_poll_source* source = nullptr;
		if (ALooper_pollOnce(100, nullptr, &events, (void**)&source) >= 0 && source) { source->process(app, source); }
	}
}
#endif
