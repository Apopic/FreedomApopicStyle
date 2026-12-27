// FreedomApopicStyle MultiServer
// 1 ルーム (最大 4 人) を管理するオンラインプレイ用サーバー (GUI)。
//
// 使い方: FreedomApopicStyleServer.exe [ポート番号] [--public <IPv4 アドレス>] [--upnp | --no-upnp] [--autostart] [--minimized] [--parent <プロセス ID>]
//   ポート番号   : 待ち受けポート (省略時は前回の設定)
//   --public     : 外部 (インターネット) から参加してもらう時のアドレス (接続先の一覧に表示する)
//   --upnp       : ルーターのポートを自動で開ける (省略時は前回の設定。初めは開ける)。--no-upnp で開けない
//   --autostart  : 起動と同時に待ち受けを開始する
//   --minimized  : 最小化して起動する
//   --parent     : 指定したプロセス (ゲーム本体) が終了し、ルームが空になったら自動で終了する
//
// ゲーム本体の「サーバーを起動してホストになる」は --autostart --minimized --parent を付けて起動する。
// 通信はすべて暗号化され (Library/Net.hpp)、配布される譜面・音源はメモリ上だけで扱いディスクには書き込まない。

#include "Server.hpp"
#include "Upnp.hpp"
#include "resource.h"
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace fasnet;
using namespace fasserver;

namespace {

    // ------------------------------------------------------------ 文字コード

    std::wstring Widen(const std::string& s) {
        if (s.empty()) { return {}; }
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring out(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
        return out;
    }
    std::string Narrow(const std::wstring& s) {
        if (s.empty()) { return {}; }
        const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string out(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
        return out;
    }

    // ------------------------------------------------------------ 画面 (Win32)

    enum ControlId : int {
        IdPort = 100, IdPublic, IdStartStop, IdCodes, IdCopy, IdPlayers, IdLogs, IdStatus,
        IdLabelPort, IdLabelPublic, IdLabelCodes, IdLabelPlayers, IdLabelLogs, IdHint, IdUpnp,
    };
    constexpr UINT_PTR RefreshTimer = 1;

    struct App {
        HWND Window = nullptr;
        HFONT Font = nullptr;
        UINT Dpi = 96;
        std::unique_ptr<Server> Srv;
        std::thread Thread;
        uint64_t ShownSerial = 0;
        bool WasRunning = false;
        std::wstring LastError;
        std::wstring Notice;                // 「コピーしました」など、しばらく出すお知らせ
        Clock::time_point NoticeUntil{};
        std::map<int, std::vector<std::string>> Lists;      // 一覧に表示中の内容
        Snapshot Shown;
        HANDLE Parent = nullptr;            // --parent のプロセス
        bool ParentGone = false;
        std::wstring IniPath;
    } g;

    HWND Ctrl(int id) { return GetDlgItem(g.Window, id); }
    int Scale(int v) { return MulDiv(v, (int)g.Dpi, 96); }

    void SetText(int id, const std::wstring& text) {
        wchar_t buf[512]{};
        GetWindowTextW(Ctrl(id), buf, 512);
        if (text != buf) { SetWindowTextW(Ctrl(id), text.c_str()); }
    }
    std::wstring GetText(int id) {
        const int n = GetWindowTextLengthW(Ctrl(id));
        std::wstring s(n + 1, L'\0');
        GetWindowTextW(Ctrl(id), s.data(), n + 1);
        s.resize(n);
        return s;
    }

    // 内容が変わった時だけ一覧を作り直す (選択位置を保つ。ログは末尾へスクロール)
    void SetList(int id, const std::vector<std::string>& items, bool scrolltoend) {
        auto& shown = g.Lists[id];
        if (shown == items) { return; }     // 同じ内容で作り直すと、ちらつき・スクロール位置が戻る
        shown = items;
        HWND list = Ctrl(id);
        const int sel = (int)SendMessageW(list, LB_GETCURSEL, 0, 0);
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (const auto& item : items) {
            SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)Widen(item).c_str());
        }
        if (scrolltoend && !items.empty()) {
            SendMessageW(list, LB_SETTOPINDEX, items.size() - 1, 0);
        }
        else if (sel >= 0 && sel < (int)items.size()) {
            SendMessageW(list, LB_SETCURSEL, sel, 0);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
    }

    void UpdateFont() {
        const HFONT old = g.Font;
        NONCLIENTMETRICSW ncm{ sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, g.Dpi);
        g.Font = CreateFontIndirectW(&ncm.lfMessageFont);
        for (HWND child = GetWindow(g.Window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            SendMessageW(child, WM_SETFONT, (WPARAM)g.Font, TRUE);
        }
        if (old) { DeleteObject(old); }     // 使われなくなってから消す
    }

    void Layout() {
        RECT rc{};
        GetClientRect(g.Window, &rc);
        const int m = Scale(10), h = Scale(24), gap = Scale(6);
        const int w = rc.right - m * 2;
        int y = m;
        auto place = [](int id, int x, int y, int w, int h) { MoveWindow(Ctrl(id), x, y, std::max(w, 1), std::max(h, 1), TRUE); };

        int x = m;
        place(IdLabelPort, x, y + Scale(4), Scale(48), h); x += Scale(50);
        place(IdPort, x, y, Scale(70), h); x += Scale(80);
        place(IdLabelPublic, x, y + Scale(4), Scale(80), h); x += Scale(82);
        place(IdPublic, x, y, Scale(130), h); x += Scale(142);
        place(IdUpnp, x, y, Scale(220), h); x += Scale(226);
        place(IdStartStop, std::max<int>(x, (int)rc.right - m - Scale(100)), y, Scale(100), h);
        y += h + gap;
        place(IdStatus, m, y, w, h);
        y += h + gap;
        place(IdHint, m, y, w, h);
        y += h + gap;

        place(IdLabelCodes, m, y, w - Scale(110), h);
        place(IdCopy, rc.right - m - Scale(100), y - Scale(2), Scale(100), h);
        y += h;
        const int codes = Scale(80);
        place(IdCodes, m, y, w, codes);
        y += codes + gap;

        place(IdLabelPlayers, m, y, w, h);
        y += h;
        const int players = Scale(90);
        place(IdPlayers, m, y, w, players);
        y += players + gap;

        place(IdLabelLogs, m, y, w, h);
        y += h;
        place(IdLogs, m, y, w, std::max<int>(rc.bottom - m - y, Scale(60)));
    }

    bool UpnpChecked() { return SendMessageW(Ctrl(IdUpnp), BM_GETCHECK, 0, 0) == BST_CHECKED; }

    void SaveSettings() {
        WritePrivateProfileStringW(L"Server", L"Port", GetText(IdPort).c_str(), g.IniPath.c_str());
        WritePrivateProfileStringW(L"Server", L"Public", GetText(IdPublic).c_str(), g.IniPath.c_str());
        WritePrivateProfileStringW(L"Server", L"Upnp", UpnpChecked() ? L"1" : L"0", g.IniPath.c_str());
    }

    bool IsRunning() { return g.Srv != nullptr; }

    void StopServer() {
        if (!g.Srv) { return; }
        g.Srv->Stop();
        if (g.Thread.joinable()) { g.Thread.join(); }
        g.Shown = g.Srv->GetSnapshot();
        g.Srv.reset();
    }

    void StartServer() {
        if (IsRunning()) { return; }
        ServerOptions options;
        const auto port = ParsePort(Narrow(GetText(IdPort)));
        if (!port) {
            g.LastError = L"ポート番号が正しくありません (1～65535)";
            return;
        }
        options.Port = *port;
        const std::string pub = Narrow(GetText(IdPublic));
        if (!pub.empty()) {
            options.PublicIp = ParseIPv4(pub);
            if (!options.PublicIp) {
                g.LastError = L"外部アドレスが正しくありません (例: 203.0.113.5)";
                return;
            }
        }
        // 外部アドレスを入れた時は、手動で開放済みとみなす
        if (!options.PublicIp && UpnpChecked()) { options.Mapper = std::make_shared<UpnpPortMapper>(); }
        auto server = std::make_unique<Server>(options);
        std::string error;
        if (!server->Start(error)) {
            g.LastError = Widen(error);
            return;
        }
        g.LastError.clear();
        SaveSettings();
        g.Srv = std::move(server);
        g.Thread = std::thread([srv = g.Srv.get()] { srv->Run(); });
    }

    std::wstring HintText(bool running) {
        if (!running) { return L"「開始」すると、参加する人に伝える接続先が表示されます"; }
        switch (g.Shown.PortMap) {
        case PortMapState::Working:
            return L"ルーターのポートを自動で開けています… (LAN からはもう参加できます)";
        case PortMapState::Failed:
            return L"自動で開けられません: " + Widen(g.Shown.PortMapMessage);
        case PortMapState::Open:
            return L"インターネットから参加する人には「外部」、同じ LAN の人には「LAN」の接続先を伝えてください";
        default:
            return g.Shown.HasPublic
                ? L"接続先を選んで「コピー」し、参加する人に伝えてください (ゲームのオンライン画面で入力します)"
                : L"インターネットから参加してもらう時は、「ポートを自動で開ける」を選ぶか、手動で開放して外部アドレスを入れてください";
        }
    }

    void Refresh() {
        const bool running = IsRunning();
        if (running) {
            Snapshot snap = g.Srv->GetSnapshot();
            if (snap.Serial != g.ShownSerial || running != g.WasRunning) {
                g.ShownSerial = snap.Serial;
                std::vector<std::string> codes;
                for (const auto& a : snap.Addresses) {
                    codes.push_back(a.Label + "    " + a.Text());
                }
                SetList(IdCodes, codes, false);
                SetList(IdPlayers, snap.Players, false);
                if (snap.Logs != g.Shown.Logs) {
                    SetList(IdLogs, { snap.Logs.begin(), snap.Logs.end() }, true);
                }
                g.Shown = std::move(snap);
            }
        }
        else if (g.WasRunning) {
            SetList(IdCodes, {}, false);
            SetList(IdPlayers, {}, false);
            SetList(IdLogs, { g.Shown.Logs.begin(), g.Shown.Logs.end() }, true);
        }

        std::wstring status;
        if (!g.LastError.empty()) {
            status = L"エラー: " + g.LastError;
        }
        else if (running) {
            const auto& s = g.Shown;
            status = Widen(std::format("待ち受け中  ポート {}  /  稼働 {:%H:%M:%S}  /  ルーム: {}  /  プレイヤー {}/{}",
                s.Port, std::chrono::hh_mm_ss{ s.Uptime }.to_duration(), s.Room, s.PlayerCount, MaxPlayers));
        }
        else {
            status = L"停止中  (「開始」で待ち受けを始めます)";
        }
        SetText(IdStatus, status);
        SetText(IdHint, Clock::now() < g.NoticeUntil ? g.Notice : HintText(running));
        SetText(IdStartStop, running ? L"停止" : L"開始");
        for (int id : { IdPort, IdPublic, IdUpnp }) {
            EnableWindow(Ctrl(id), !running);
        }
        EnableWindow(Ctrl(IdCopy), running && !g.Shown.Addresses.empty());
        g.WasRunning = running;

        // ゲーム本体から起動された場合: ゲームが終了し、ルームが空になったら自動で終了する
        if (g.Parent != nullptr && !g.ParentGone && WaitForSingleObject(g.Parent, 0) == WAIT_OBJECT_0) {
            g.ParentGone = true;
        }
        if (g.ParentGone && (!running || g.Srv->PlayerCount() == 0)) {
            StopServer();
            DestroyWindow(g.Window);
        }
    }

    void CopySelectedCode() {
        if (g.Shown.Addresses.empty()) { return; }
        int sel = (int)SendMessageW(Ctrl(IdCodes), LB_GETCURSEL, 0, 0);
        if (sel < 0 || sel >= (int)g.Shown.Addresses.size()) { sel = 0; }
        const std::wstring code = Widen(g.Shown.Addresses[sel].Text());
        auto notice = [](const std::wstring& text) {
            g.Notice = text;
            g.NoticeUntil = Clock::now() + std::chrono::seconds(4);
            SetText(IdHint, text);
        };
        if (!OpenClipboard(g.Window)) {
            notice(L"コピーできませんでした (ほかのプログラムがクリップボードを使用中です)");
            return;
        }
        EmptyClipboard();
        const size_t bytes = (code.size() + 1) * sizeof(wchar_t);
        if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (void* p = GlobalLock(mem)) {
                std::memcpy(p, code.c_str(), bytes);
                GlobalUnlock(mem);
                if (!SetClipboardData(CF_UNICODETEXT, mem)) { GlobalFree(mem); }
            }
            else {
                GlobalFree(mem);
            }
        }
        CloseClipboard();
        g.LastError.clear();
        notice(L"接続先をコピーしました: " + code);
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE: {
            g.Window = hwnd;
            g.Dpi = GetDpiForWindow(hwnd);
            const HINSTANCE inst = ((CREATESTRUCTW*)lp)->hInstance;
            auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
                CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)id, inst, nullptr);
            };
            make(L"STATIC", L"ポート", 0, IdLabelPort);
            make(L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, IdPort, WS_EX_CLIENTEDGE);
            make(L"STATIC", L"外部アドレス", 0, IdLabelPublic);
            make(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, IdPublic, WS_EX_CLIENTEDGE);
            make(L"BUTTON", L"ポートを自動で開ける (UPnP)", WS_TABSTOP | BS_AUTOCHECKBOX, IdUpnp);
            make(L"BUTTON", L"開始", WS_TABSTOP | BS_PUSHBUTTON, IdStartStop);
            make(L"STATIC", L"", SS_ENDELLIPSIS, IdStatus);
            make(L"STATIC", L"", SS_ENDELLIPSIS, IdHint);
            make(L"STATIC", L"接続先 (アドレス:ポート)", 0, IdLabelCodes);
            make(L"BUTTON", L"コピー", WS_TABSTOP | BS_PUSHBUTTON, IdCopy);
            make(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, IdCodes, WS_EX_CLIENTEDGE);
            make(L"STATIC", L"プレイヤー", 0, IdLabelPlayers);
            make(L"LISTBOX", L"", WS_VSCROLL | LBS_NOSEL | LBS_NOINTEGRALHEIGHT, IdPlayers, WS_EX_CLIENTEDGE);
            make(L"STATIC", L"ログ", 0, IdLabelLogs);
            make(L"LISTBOX", L"", WS_VSCROLL | WS_HSCROLL | LBS_NOSEL | LBS_NOINTEGRALHEIGHT, IdLogs, WS_EX_CLIENTEDGE);
            SendMessageW(Ctrl(IdPort), EM_SETLIMITTEXT, 5, 0);
            SendMessageW(Ctrl(IdLogs), LB_SETHORIZONTALEXTENT, 2000, 0);
            UpdateFont();
            Layout();
            SetTimer(hwnd, RefreshTimer, 250, nullptr);
            return 0;
        }
        case WM_SIZE:
            Layout();
            return 0;
        case WM_DPICHANGED: {
            g.Dpi = HIWORD(wp);
            const RECT* r = (const RECT*)lp;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            UpdateFont();
            Layout();
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* info = (MINMAXINFO*)lp;
            info->ptMinTrackSize = { Scale(860), Scale(460) };
            return 0;
        }
        case WM_TIMER:
            if (wp == RefreshTimer) { Refresh(); }
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
            case IdStartStop:
                if (IsRunning()) {
                    if (g.Srv->PlayerCount() > 0 && MessageBoxW(hwnd, L"接続中のプレイヤーがいます。サーバーを停止しますか?", L"MultiServer", MB_YESNO | MB_ICONQUESTION) != IDYES) {
                        break;
                    }
                    StopServer();
                }
                else {
                    StartServer();
                }
                Refresh();
                break;
            case IdCopy:
                CopySelectedCode();
                break;
            case IdCodes:
                if (HIWORD(wp) == LBN_DBLCLK) { CopySelectedCode(); }
                break;
            }
            return 0;
        case WM_CLOSE:
            if (IsRunning() && g.Srv->PlayerCount() > 0
                && MessageBoxW(hwnd, L"接続中のプレイヤーがいます。サーバーを終了しますか?", L"MultiServer", MB_YESNO | MB_ICONQUESTION) != IDYES) {
                return 0;
            }
            StopServer();
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, RefreshTimer);
            if (g.Font) { DeleteObject(g.Font); g.Font = nullptr; }
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    // 設定ファイル (前回のポートなど) は実行ファイルと同じフォルダ
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g.IniPath = exe;
    g.IniPath = g.IniPath.substr(0, g.IniPath.find_last_of(L"\\/") + 1) + L"MultiServer.ini";

    wchar_t buf[256]{};
    GetPrivateProfileStringW(L"Server", L"Port", std::to_wstring(DefaultPort).c_str(), buf, 256, g.IniPath.c_str());
    std::wstring port = buf;
    GetPrivateProfileStringW(L"Server", L"Public", L"", buf, 256, g.IniPath.c_str());
    std::wstring publicip = buf;
    bool upnp = GetPrivateProfileIntW(L"Server", L"Upnp", 1, g.IniPath.c_str()) != 0;
    bool autostart = false, minimized = false;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv != nullptr && i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--public" && i + 1 < argc) { publicip = argv[++i]; }
        else if (arg == L"--upnp") { upnp = true; }
        else if (arg == L"--no-upnp") { upnp = false; }
        else if (arg == L"--autostart") { autostart = true; }
        else if (arg == L"--minimized") { minimized = true; }
        else if (arg == L"--parent" && i + 1 < argc) {
            const DWORD pid = (DWORD)_wtoi(argv[++i]);
            g.Parent = pid != 0 ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
        }
        else if (ParsePort(Narrow(arg))) { port = arg; }
    }
    if (argv) { LocalFree(argv); }

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_SERVER));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_SERVER), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wc.lpszClassName = L"FASMultiServer";
    RegisterClassExW(&wc);

    const std::wstring title = L"FreedomApopicStyle MultiServer (protocol " + std::to_wstring(ProtocolVersion) + L")";
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 900, 620, nullptr, nullptr, inst, nullptr);
    if (hwnd == nullptr) {
        return 1;
    }
    // 作成後に DPI に合わせた大きさにする
    SetWindowPos(hwnd, nullptr, 0, 0, Scale(900), Scale(620), SWP_NOMOVE | SWP_NOZORDER);

    SetWindowTextW(Ctrl(IdPort), port.c_str());
    SetWindowTextW(Ctrl(IdPublic), publicip.c_str());
    SendMessageW(Ctrl(IdUpnp), BM_SETCHECK, upnp ? BST_CHECKED : BST_UNCHECKED, 0);

    ShowWindow(hwnd, minimized ? SW_SHOWMINNOACTIVE : show);
    UpdateWindow(hwnd);
    if (autostart) {
        StartServer();
        if (!g.LastError.empty() && minimized) {
            ShowWindow(hwnd, SW_RESTORE);   // 起動に失敗したら理由が見えるように戻す
        }
    }
    Refresh();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    StopServer();
    if (g.Parent) { CloseHandle(g.Parent); }
    return 0;
}
