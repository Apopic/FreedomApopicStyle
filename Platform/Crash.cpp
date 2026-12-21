// 落ちた時の記録 (Crash.hpp)。
// 落ちた後は、メモリの確保やロックをすると止まってしまうことがある。なるべく先に用意しておき、
// 確実に書けるもの (理由・場所) から順に書く。
#include "Crash.hpp"
#include "../Library/PathText.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#ifndef __ANDROID__
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <csignal>
#include <cstdlib>
#else
#include <csignal>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unwind.h>
#endif

namespace fs = std::filesystem;

namespace crash {
    namespace {

        constexpr size_t KeepCount = 10;        // 残す記録の数 (古いものから消す)
        constexpr int MaxFrames = 48;

        char Infos[(size_t)Info::Count][512]{};
        char ExceptionText[512]{};              // 例外の説明 (terminate の時に分かったもの)
        fs::path Directory;

        // メモリを確保しない文字列の組み立て
        struct Text {
            char Buffer[8192];
            size_t Length = 0;
            Text& operator<<(const char* s) {
                while (*s && Length < sizeof(Buffer) - 1) { Buffer[Length++] = *s++; }
                return *this;
            }
            Text& Number(uint64_t value, int width = 1) {
                char digits[24];
                int n = 0;
                do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value);
                while (n < width && n < 24) { digits[n++] = '0'; }
                while (n > 0 && Length < sizeof(Buffer) - 1) { Buffer[Length++] = digits[--n]; }
                return *this;
            }
            Text& Hex(uint64_t value) {
                *this << "0x";
                int shift = 60;
                while (shift > 0 && !(value >> shift)) { shift -= 4; }
                for (; shift >= 0 && Length < sizeof(Buffer) - 1; shift -= 4) { Buffer[Length++] = "0123456789ABCDEF"[(value >> shift) & 15]; }
                return *this;
            }
            const char* Z() { Buffer[Length] = 0; return Buffer; }
        };

        struct DateTime { int Year, Month, Day, Hour, Minute, Second; };

        void WriteDate(Text& t, const DateTime& d, bool filename) {
            const char* sep = filename ? "" : "/", * colon = filename ? "" : ":";
            t.Number((uint64_t)d.Year, 4) << sep;
            t.Number((uint64_t)d.Month, 2) << sep;
            t.Number((uint64_t)d.Day, 2) << (filename ? "_" : " ");
            t.Number((uint64_t)d.Hour, 2) << colon;
            t.Number((uint64_t)d.Minute, 2) << colon;
            t.Number((uint64_t)d.Second, 2);
        }

        void WriteInfos(Text& t) {
            static const char* labels[] = { "画面", "譜面", "描画", "音声" };
            static_assert(std::size(labels) == (size_t)Info::Count);
            for (size_t i = 0; i < std::size(labels); ++i) {
                if (Infos[i][0]) { t << labels[i] << ": " << Infos[i] << "\n"; }
            }
        }

        // UTF-8 の途中で切れないように写す
        void Copy(char* out, size_t size, const char* text, size_t length) {
            size_t n = std::min(length, size - 1);
            if (n < length) { while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) { --n; } }
            std::memcpy(out, text, n);
            out[n] = 0;
        }

        // 処理中の例外があれば、その説明を控える (terminate・abort の時)
        void CopyCurrentException() {
            static const char unknown[] = "不明な例外";
            try { if (auto e = std::current_exception()) { std::rethrow_exception(e); } }
            catch (const std::exception& e) { Copy(ExceptionText, sizeof(ExceptionText), e.what(), std::strlen(e.what())); }
            catch (...) { Copy(ExceptionText, sizeof(ExceptionText), unknown, sizeof(unknown) - 1); }
        }

        // この機能が作った名前 (20261220_123456.txt) か
        bool IsLog(const fs::path& path) {
            const std::string name = pathtext::ToU8(path.filename());
            return path.extension() == ".txt" && name.size() >= 19 && name[8] == '_'
                && std::all_of(name.begin(), name.begin() + 8, [](char c) { return c >= '0' && c <= '9'; });
        }

        void RemoveOld() {
            std::error_code ec;
            std::vector<fs::path> logs;
            for (fs::directory_iterator it(Directory, ec), end; !ec && it != end; it.increment(ec)) {
                if (IsLog(it->path())) { logs.push_back(it->path()); }
            }
            if (logs.size() <= KeepCount) { return; }
            std::sort(logs.begin(), logs.end());
            for (size_t i = 0; i + KeepCount < logs.size(); ++i) {
                fs::remove(logs[i], ec);
                fs::remove(fs::path(logs[i]).replace_extension(".dmp"), ec);
            }
        }

        std::atomic<bool> Crashing{ false };

#ifndef __ANDROID__
        // ================================================================= Windows

        wchar_t Folder[1024]{};
        char ExeTime[64]{};
        HANDLE Wake = nullptr, Finished = nullptr;
        EXCEPTION_POINTERS* Pointers = nullptr;
        DWORD CrashThread = 0, WorkerThread = 0;
        const char* Reason = nullptr;

        // メインスレッドで最後に投げられた C++ の例外の場所 (受け止めた後は呼び出し順が分からなくなるので控えておく)
        DWORD MainThread = 0;
        void* ThrowFrames[MaxFrames]{};
        int ThrowCount = 0;

        constexpr DWORD CppException = 0xE06D7363, HeapCorruption = 0xC0000374, SelfAbort = 0xE0000001;

        HMODULE DbgHelp = nullptr;

        const char* ExceptionName(DWORD code) {
            switch (code) {
            case EXCEPTION_ACCESS_VIOLATION: return "不正なメモリへのアクセス";
            case EXCEPTION_STACK_OVERFLOW: return "スタックがあふれた";
            case EXCEPTION_INT_DIVIDE_BY_ZERO: return "0 での割り算";
            case EXCEPTION_ILLEGAL_INSTRUCTION: return "不正な命令";
            case EXCEPTION_IN_PAGE_ERROR: return "ファイルやメモリの読み込みの失敗";
            case EXCEPTION_DATATYPE_MISALIGNMENT: return "そろっていないアドレス";
            case EXCEPTION_BREAKPOINT: return "ブレークポイント";
            case HeapCorruption: return "ヒープが壊れている";
            case CppException: return "受け止められなかった例外";
            case SelfAbort: return "異常終了";
            default: return "その他のエラー";
            }
        }

        // 例外のオブジェクトが std::exception なら説明を取り出す (x64 の例外の情報をたどる)
        bool CppExceptionWhat(const EXCEPTION_RECORD* record, Text& t) {
#ifdef _M_X64
            __try {
                if (record->ExceptionCode != CppException || record->NumberParameters < 4) { return false; }
                char* object = (char*)record->ExceptionInformation[1];
                const char* base = (const char*)record->ExceptionInformation[3];
                const int* info = (const int*)record->ExceptionInformation[2];      // attributes, unwind, compat, catchable types
                if (!object || !info || !base) { return false; }
                const int* array = (const int*)(base + info[3]);
                for (int i = 0; i < array[0] && i < 16; ++i) {
                    const int* type = (const int*)(base + array[1 + i]);            // properties, type, mdisp, pdisp, vdisp, ...
                    const char* name = base + type[1] + 16;                         // TypeDescriptor の名前
                    if (std::strcmp(name, ".?AVexception@std@@") == 0) {
                        const char* what = reinterpret_cast<std::exception*>(object + type[2])->what();
                        t << "例外: " << what << "\n";
                        return true;
                    }
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
            return false;
        }

        // 関数の呼び出し順。シンボルの読み込みもメモリの確保もしない
        int Walk(const CONTEXT* from, void** frames) {
            int count = 0;
#ifdef _M_X64
            CONTEXT context = *from;
            __try {
                while (count < MaxFrames && (context.Rip || count == 0)) {      // 0 番地への移動で落ちた時も、呼び出し元までたどる
                    frames[count++] = (void*)context.Rip;
                    DWORD64 base = 0;
                    if (RUNTIME_FUNCTION* function = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
                        void* handler = nullptr;
                        DWORD64 frame = 0;
                        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handler, &frame, nullptr);
                    }
                    else {
                        // 表に無い (末端の関数・おかしな番地への移動): 戻り先はスタックの先頭にある
                        context.Rip = *(DWORD64*)context.Rsp;
                        context.Rsp += 8;
                    }
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
            return count;
        }

        void WriteModule(Text& t, void* address) {
            MEMORY_BASIC_INFORMATION memory{};
            wchar_t path[MAX_PATH]{};
            if (VirtualQuery(address, &memory, sizeof(memory)) && memory.AllocationBase && GetModuleFileNameW((HMODULE)memory.AllocationBase, path, MAX_PATH)) {
                const wchar_t* name = wcsrchr(path, L'\\');
                char utf8[MAX_PATH * 3]{};
                WideCharToMultiByte(CP_UTF8, 0, name ? name + 1 : path, -1, utf8, sizeof(utf8), nullptr, nullptr);
                t << utf8 << "+";
                t.Hex((uint64_t)address - (uint64_t)memory.AllocationBase);
            }
            else { t.Hex((uint64_t)address); }
        }

        void Flush(HANDLE file, Text& t) {
            DWORD written = 0;
            WriteFile(file, t.Buffer, (DWORD)t.Length, &written, nullptr);
            FlushFileBuffers(file);
            t.Length = 0;
        }

        // pdb がある時だけ、関数の名前と行を書き足す
        void WriteSymbols(HANDLE file, Text& t, void* const* frames, int count) {
            if (!DbgHelp) { return; }
            const auto init = (decltype(&SymInitializeW))GetProcAddress(DbgHelp, "SymInitializeW");
            const auto cleanup = (decltype(&SymCleanup))GetProcAddress(DbgHelp, "SymCleanup");
            const auto options = (decltype(&SymSetOptions))GetProcAddress(DbgHelp, "SymSetOptions");
            const auto symbol = (decltype(&SymFromAddr))GetProcAddress(DbgHelp, "SymFromAddr");
            const auto line = (decltype(&SymGetLineFromAddr64))GetProcAddress(DbgHelp, "SymGetLineFromAddr64");
            if (!init || !cleanup || !options || !symbol || !line) { return; }
            options(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
            wchar_t exe[1024]{};
            GetModuleFileNameW(nullptr, exe, 1023);
            if (wchar_t* name = wcsrchr(exe, L'\\')) { *name = 0; }
            if (!init(GetCurrentProcess(), exe, TRUE)) { return; }      // 探すのは exe のフォルダだけ (外のサーバーへ取りに行かない)
            t << "\n関数の名前 (pdb がある時だけ正確):\n";
            for (int i = 0; i < count; ++i) {
                alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512]{};
                auto* info = (SYMBOL_INFO*)buffer;
                info->SizeOfStruct = sizeof(SYMBOL_INFO);
                info->MaxNameLen = 511;
                DWORD64 displacement = 0;
                DWORD column = 0;
                IMAGEHLP_LINE64 source{ sizeof(IMAGEHLP_LINE64) };
                const DWORD64 address = (DWORD64)frames[i] - (i > 0 ? 1 : 0);       // 戻り先なので、呼び出した行は 1 つ前
                t << "  ";
                t.Number((uint64_t)i, 2) << " ";
                if (symbol(GetCurrentProcess(), address, &displacement, info)) { t << info->Name; }
                else { t << "?"; }
                if (line(GetCurrentProcess(), address, &column, &source)) {
                    const char* name = std::strrchr(source.FileName, '\\');
                    t << "  (" << (name ? name + 1 : source.FileName) << ":";
                    t.Number(source.LineNumber) << ")";
                }
                t << "\n";
                if (t.Length > sizeof(t.Buffer) - 1200) { Flush(file, t); }
            }
            Flush(file, t);
            cleanup(GetCurrentProcess());
        }

        struct Request {
            EXCEPTION_POINTERS* Pointers = nullptr;
            DWORD Thread = 0;
            const char* Reason = nullptr;
            bool Dump = false, Notice = false, Thrown = false;
        };

        // 記録を書く。落ちた時は、落ちたスレッドとは別のスレッドから呼ぶ (スタックがあふれた時も書けるように)
        bool Write(const Request& request, wchar_t* written, size_t writtenSize) {
            static Text t;
            static Text date;
            static void* frames[MaxFrames];
            t.Length = date.Length = 0;
            SYSTEMTIME now{};
            GetLocalTime(&now);
            const DateTime time{ now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond };
            WriteDate(date, time, true);
            CreateDirectoryW(Folder, nullptr);

            wchar_t base[1100]{}, path[1120]{};
            HANDLE file = INVALID_HANDLE_VALUE;
            for (int i = 0; i < 10 && file == INVALID_HANDLE_VALUE; ++i) {      // 同じ秒に 2 つ書く時は番号を付ける
                if (i == 0) { swprintf_s(base, L"%ls\\%hs", Folder, date.Z()); }
                else { swprintf_s(base, L"%ls\\%hs_%d", Folder, date.Z(), i + 1); }
                swprintf_s(path, L"%ls.txt", base);
                file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            }
            if (file == INVALID_HANDLE_VALUE) { return false; }
            if (written) { wcscpy_s(written, writtenSize, path); }

            t << "\xEF\xBB\xBF" "FreedomApopicStyle のエラーの記録\n\n日時: ";
            WriteDate(t, time, false);
            t << "\n";
            if (request.Reason) { t << "理由: " << request.Reason << "\n"; }
            if (ExceptionText[0]) { t << "例外: " << ExceptionText << "\n"; }

            int count = 0;
            if (request.Pointers) {
                const EXCEPTION_RECORD& record = *request.Pointers->ExceptionRecord;
                if (record.ExceptionCode != SelfAbort) {
                    t << "エラー: " << ExceptionName(record.ExceptionCode) << " (";
                    t.Hex(record.ExceptionCode) << ")\n";
                }
                if ((record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && record.NumberParameters >= 2) {
                    const auto kind = record.ExceptionInformation[0];
                    t << "番地 ";
                    t.Hex(record.ExceptionInformation[1]) << (kind == 0 ? " を読もうとした\n" : kind == 1 ? " に書こうとした\n" : " を実行しようとした\n");
                }
                CppExceptionWhat(&record, t);
                t << "スレッド: ";
                t.Number(request.Thread) << (request.Thread == MainThread ? " (メイン)\n" : "\n");
                count = Walk(request.Pointers->ContextRecord, frames);
            }
            else if (request.Thrown) {
                count = ThrowCount;
                std::copy_n(ThrowFrames, ThrowCount, frames);
            }
            WriteInfos(t);
            t << "実行ファイル: " << ExeTime << "\n";
            OSVERSIONINFOW os{ sizeof(os) };
            if (const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
                const auto version = (LONG(WINAPI*)(OSVERSIONINFOW*))GetProcAddress(ntdll, "RtlGetVersion");
                if (version && version(&os) == 0) {
                    t << "Windows: ";
                    t.Number(os.dwMajorVersion) << ".";
                    t.Number(os.dwMinorVersion) << ".";
                    t.Number(os.dwBuildNumber) << "\n";
                }
            }
            MEMORYSTATUSEX memory{ sizeof(memory) };
            if (GlobalMemoryStatusEx(&memory)) {
                t << "メモリの空き: ";
                t.Number(memory.ullAvailPhys >> 20) << " / ";
                t.Number(memory.ullTotalPhys >> 20) << " MB\n";
            }
            Flush(file, t);
            if (count > 0) {
                t << (request.Pointers ? "\n場所 (落ちた所から、呼び出した順にさかのぼる):\n" : "\n最後に例外を投げた場所:\n");
                for (int i = 0; i < count; ++i) {
                    t << "  ";
                    t.Number((uint64_t)i, 2) << " ";
                    WriteModule(t, frames[i]);
                    t << "\n";
                }
                Flush(file, t);
            }
            if (request.Notice) {
                wchar_t mark[1100]{};
                swprintf_s(mark, L"%ls\\notice", Folder);
                const HANDLE h = CreateFileW(mark, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h != INVALID_HANDLE_VALUE) {
                    for (const wchar_t* p = wcsrchr(path, L'\\') + 1; *p; ++p) { t.Buffer[t.Length++] = (char)*p; }     // 名前は英数字だけ
                    Flush(h, t);
                    CloseHandle(h);
                }
            }
            // ここから先は失敗しても、上の内容は残る
            if (request.Dump && DbgHelp) {
                if (const auto write = (decltype(&MiniDumpWriteDump))GetProcAddress(DbgHelp, "MiniDumpWriteDump")) {
                    swprintf_s(path, L"%ls.dmp", base);
                    const HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (h != INVALID_HANDLE_VALUE) {
                        MINIDUMP_EXCEPTION_INFORMATION info{ request.Thread, request.Pointers, FALSE };
                        const BOOL ok = write(GetCurrentProcess(), GetCurrentProcessId(), h, (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules),
                            request.Pointers ? &info : nullptr, nullptr, nullptr);
                        CloseHandle(h);
                        if (!ok) { DeleteFileW(path); }
                    }
                }
            }
            if (count > 0) { WriteSymbols(file, t, frames, count); }
            CloseHandle(file);
            return true;
        }

        DWORD WINAPI Worker(void*) {
            WaitForSingleObject(Wake, INFINITE);
            Write({ Pointers, CrashThread, Reason, true, true, false }, nullptr, 0);
            SetEvent(Finished);
            return 0;
        }

        // 落ちたスレッドから呼ぶ。書き終わるまで待つ (書けないまま止まった時は 20 秒であきらめる)
        void Record(EXCEPTION_POINTERS* pointers, const char* reason) {
            const DWORD self = GetCurrentThreadId();
            if (Crashing.exchange(true)) {
                // 別のスレッドも落ちた: 先の記録が終わるのを待つ。記録の処理の中で落ちたなら、待っても終わらないので戻る
                if (self != CrashThread && self != WorkerThread) { WaitForSingleObject(Finished, 20000); }
                return;
            }
            Pointers = pointers;
            Reason = reason;
            CrashThread = self;
            SetEvent(Wake);
            WaitForSingleObject(Finished, 20000);
        }

        void RecordHere(const char* reason) {
            CONTEXT context{};
            RtlCaptureContext(&context);
            EXCEPTION_RECORD record{};
            record.ExceptionCode = SelfAbort;
#ifdef _M_X64
            record.ExceptionAddress = (void*)context.Rip;
#endif
            EXCEPTION_POINTERS pointers{ &record, &context };
            Record(&pointers, reason);
        }

        LONG WINAPI OnUnhandled(EXCEPTION_POINTERS* pointers) {
            Record(pointers, nullptr);
            return EXCEPTION_CONTINUE_SEARCH;       // Windows のエラー報告にも、いつもどおり渡す
        }

        void OnAbort(int) {
            // std::terminate もここへ来る
            if (!Crashing) { CopyCurrentException(); }
            RecordHere("プログラムが自分で異常終了した (受け止められなかった例外など)");
        }

        void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
            RecordHere("標準ライブラリの関数に不正な値を渡した");
            TerminateProcess(GetCurrentProcess(), 0xC0000417);
        }

        void OnPureCall() {
            RecordHere("無くなったオブジェクトの関数を呼んだ");
            TerminateProcess(GetCurrentProcess(), 0xC0000025);
        }

        LONG CALLBACK OnThrow(EXCEPTION_POINTERS* pointers) {
            const DWORD code = pointers->ExceptionRecord->ExceptionCode;
            if (code == HeapCorruption) { Record(pointers, nullptr); }      // OnUnhandled を通らずに終わるので、ここで記録する
            else if (code == CppException && GetCurrentThreadId() == MainThread && !Crashing) {
                ThrowCount = Walk(pointers->ContextRecord, ThrowFrames);
            }
            return EXCEPTION_CONTINUE_SEARCH;
        }
#else
        // ================================================================= Android

        char Folder[512]{};
        long UtcOffset = 0;
        std::terminate_handler PreviousTerminate = nullptr;
        constexpr int Signals[] = { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGTRAP };
        struct sigaction Previous[std::size(Signals)] {};

        // シグナルの中では localtime が使えないので、控えておいた時差から計算する
        DateTime Now() {
            const int64_t seconds = (int64_t)time(nullptr) + UtcOffset;
            const int rest = (int)(seconds % 86400);
            const int64_t z = seconds / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
            const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
            const int month = (int)(mp < 10 ? mp + 3 : mp - 9);
            return { (int)(yoe + era * 400 + (month <= 2 ? 1 : 0)), month, (int)(doy - (153 * mp + 2) / 5 + 1), rest / 3600, rest / 60 % 60, rest % 60 };
        }

        struct Frames { uintptr_t Address[MaxFrames]; int Count = 0; };

        _Unwind_Reason_Code OnFrame(_Unwind_Context* context, void* data) {
            auto& frames = *(Frames*)data;
            if (const uintptr_t ip = _Unwind_GetIP(context)) { frames.Address[frames.Count++] = ip; }
            return frames.Count < MaxFrames ? _URC_NO_REASON : _URC_END_OF_STACK;
        }

        void Flush(int file, Text& t) {
            size_t done = 0;
            while (done < t.Length) {
                const ssize_t n = write(file, t.Buffer + done, t.Length - done);
                if (n <= 0) { break; }
                done += (size_t)n;
            }
            t.Length = 0;
        }

        const char* SignalName(int signal) {
            switch (signal) {
            case SIGSEGV: return "不正なメモリへのアクセス (SIGSEGV)";
            case SIGABRT: return "プログラムが自分で異常終了した (SIGABRT)";
            case SIGBUS: return "不正なメモリへのアクセス (SIGBUS)";
            case SIGFPE: return "計算のエラー (SIGFPE)";
            case SIGILL: return "不正な命令 (SIGILL)";
            case SIGTRAP: return "異常の検出 (SIGTRAP)";
            default: return "その他のシグナル";
            }
        }

        bool Write(int signal, const siginfo_t* info, const char* reason, bool notice, char* written, size_t writtenSize) {
            static Text t, name;
            t.Length = name.Length = 0;
            const DateTime date = Now();
            mkdir(Folder, 0775);
            name << Folder << "/";
            const size_t start = name.Length;
            WriteDate(name, date, true);
            const size_t stem = name.Length;
            int file = -1;
            for (int i = 0; i < 10 && file < 0; ++i) {      // 同じ秒に 2 つ書く時は番号を付ける
                name.Length = stem;
                if (i > 0) { name << "_"; name.Number((uint64_t)i + 1); }
                name << ".txt";
                file = open(name.Z(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0664);
            }
            if (file < 0) { return false; }
            if (written) { Copy(written, writtenSize, name.Buffer, name.Length); }

            t << "FreedomApopicStyle のエラーの記録\n\n日時: ";
            WriteDate(t, date, false);
            t << "\n";
            if (reason) { t << "理由: " << reason << "\n"; }
            if (ExceptionText[0]) { t << "例外: " << ExceptionText << "\n"; }
            if (signal) {
                t << "エラー: " << SignalName(signal) << "\n";
                if (info && (signal == SIGSEGV || signal == SIGBUS)) { t << "番地: "; t.Hex((uint64_t)(uintptr_t)info->si_addr) << "\n"; }
            }
            WriteInfos(t);
            Flush(file, t);
            if (notice) {
                t << Folder << "/notice";
                const int h = open(t.Z(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0664);
                t.Length = 0;
                if (h >= 0) {
                    t << name.Z() + start;
                    Flush(h, t);
                    close(h);
                }
            }
            if (signal) {
                static Frames frames;
                frames.Count = 0;
                _Unwind_Backtrace(OnFrame, &frames);
                t << "\n場所 (新しい順。最初のいくつかはこの記録の処理):\n";
                for (int i = 0; i < frames.Count; ++i) {
                    t << "  ";
                    t.Number((uint64_t)i, 2) << " ";
                    Dl_info module{};
                    if (dladdr((void*)frames.Address[i], &module) && module.dli_fname) {
                        const char* slash = std::strrchr(module.dli_fname, '/');
                        t << (slash ? slash + 1 : module.dli_fname) << "+";
                        t.Hex(frames.Address[i] - (uintptr_t)module.dli_fbase);
                        if (module.dli_sname) { t << " " << module.dli_sname; }
                    }
                    else { t.Hex(frames.Address[i]); }
                    t << "\n";
                    if (t.Length > sizeof(t.Buffer) - 1200) { Flush(file, t); }
                }
                Flush(file, t);
            }
            close(file);
            return true;
        }

        void OnSignal(int signal, siginfo_t* info, void*) {
            // 元の処理 (Android のエラー報告) へ戻しておく。記録の途中で落ちた時も、そちらへ渡る
            for (size_t i = 0; i < std::size(Signals); ++i) { sigaction(Signals[i], &Previous[i], nullptr); }
            if (!Crashing.exchange(true)) { Write(signal, info, nullptr, true, nullptr, 0); }
            // 不正なアクセスなどは、戻ると同じ命令でもう一度起きて元の処理へ渡る。abort などは送り直す
            if (signal == SIGABRT || signal == SIGTRAP || !info || info->si_code <= 0) { raise(signal); }
        }

        void OnTerminate() {
            CopyCurrentException();
            if (PreviousTerminate) { PreviousTerminate(); }
            std::abort();
        }
#endif
    }

    void Set(Info info, const std::string& text) {
        Copy(Infos[(size_t)info], sizeof(Infos[0]), text.c_str(), text.size());
    }

    void Install(const fs::path& dir) {
        static bool installed = false;
        if (installed) { return; }
        installed = true;
        Directory = dir / "crash";
        RemoveOld();
#ifndef __ANDROID__
        wcsncpy_s(Folder, Directory.c_str(), _TRUNCATE);
        MainThread = GetCurrentThreadId();
        // どのビルドか分かるように、実行ファイルの作られた日時と大きさ
        wchar_t exe[1024]{};
        GetModuleFileNameW(nullptr, exe, 1023);
        WIN32_FILE_ATTRIBUTE_DATA data{};
        FILETIME local{};
        SYSTEMTIME time{};
        if (GetFileAttributesExW(exe, GetFileExInfoStandard, &data) && FileTimeToLocalFileTime(&data.ftLastWriteTime, &local) && FileTimeToSystemTime(&local, &time)) {
            std::snprintf(ExeTime, sizeof(ExeTime), "%04d/%02d/%02d %02d:%02d (%lu バイト)", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, data.nFileSizeLow);
        }
        DbgHelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        Wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const HANDLE thread = Wake && Finished ? CreateThread(nullptr, 256 * 1024, Worker, nullptr, 0, &WorkerThread) : nullptr;
        if (!thread) { return; }
        CloseHandle(thread);
        ULONG guarantee = 32 * 1024;        // スタックがあふれた時に、記録を頼むだけの分を残す
        SetThreadStackGuarantee(&guarantee);
        SetUnhandledExceptionFilter(OnUnhandled);
        AddVectoredExceptionHandler(0, OnThrow);
        std::signal(SIGABRT, OnAbort);
        _set_invalid_parameter_handler(OnInvalidParameter);
        _set_purecall_handler(OnPureCall);
#else
        const std::string folder = Directory.string();
        Copy(Folder, sizeof(Folder), folder.c_str(), folder.size());
        const time_t now = time(nullptr);
        tm local{};
        if (localtime_r(&now, &local)) { UtcOffset = local.tm_gmtoff; }
        PreviousTerminate = std::set_terminate(OnTerminate);
        struct sigaction action {};
        action.sa_sigaction = OnSignal;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&action.sa_mask);
        for (size_t i = 0; i < std::size(Signals); ++i) { sigaction(Signals[i], &action, &Previous[i]); }
#endif
    }

    fs::path Report(const std::string& reason, bool notice, [[maybe_unused]] bool thrown) {
        if (Directory.empty() || Crashing.exchange(true)) { return {}; }
#ifndef __ANDROID__
        wchar_t path[1120]{};
        const bool ok = Write({ nullptr, GetCurrentThreadId(), reason.c_str(), false, notice, thrown }, path, std::size(path));
#else
        char path[640]{};
        const bool ok = Write(0, nullptr, reason.c_str(), notice, path, sizeof(path));
#endif
        Crashing = false;
        return ok ? fs::path(path) : fs::path();
    }

    fs::path TakeNotice() {
        std::string name;
        {
            std::ifstream ifs(Directory / "notice");
            if (!ifs.is_open()) { return {}; }
            std::getline(ifs, name);
        }
        std::error_code ec;
        fs::remove(Directory / "notice", ec);
        const fs::path path = Directory / pathtext::FromU8(name).filename();
        return IsLog(path) && fs::is_regular_file(path, ec) ? path : fs::path();
    }
}
