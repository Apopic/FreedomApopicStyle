#pragma once
// パスと UTF-8 の文字列の変換。どれも変換の失敗で例外を投げない (壊れた文字は置き換える)。
// std::filesystem::path の string() / u8string() / path(std::string) は、表せない文字や壊れたバイト列で例外を投げ、
// Windows ではこの PC の文字コードにも左右されるので、保存データ・譜面・表示に使う文字列は必ずここを通す。
#include <filesystem>
#include <string>
#include <string_view>

#ifdef _WIN32
// <windows.h> を読み込まずに使う (Winsock より先に読み込めないため)。宣言は Windows SDK と同じ
extern "C" __declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int, unsigned long, const char*, int, wchar_t*, int);
#endif

namespace pathtext {
    namespace fs = std::filesystem;

    // 先頭の 1 文字を読む。UTF-8 として正しければ文字とバイト数、壊れていれば 0 バイト
    // (短くできる形・サロゲート・U+10FFFF より大きい値は壊れているものとして扱う)
    inline size_t Decode(std::string_view s, char32_t& out) {
        if (s.empty()) { return 0; }
        const auto at = [&](size_t i) { return (unsigned char)s[i]; };
        const auto tail = [&](size_t i) { return i < s.size() && (at(i) & 0xC0) == 0x80; };
        const unsigned char b = at(0);
        if (b < 0x80) { out = b; return 1; }
        if (b >= 0xC2 && b <= 0xDF) {
            if (!tail(1)) { return 0; }
            out = (char32_t)((b & 0x1F) << 6 | (at(1) & 0x3F));
            return 2;
        }
        if (b >= 0xE0 && b <= 0xEF) {
            if (!tail(1) || !tail(2) || (b == 0xE0 && at(1) < 0xA0) || (b == 0xED && at(1) > 0x9F)) { return 0; }
            out = (char32_t)((b & 0x0F) << 12 | (at(1) & 0x3F) << 6 | (at(2) & 0x3F));
            return 3;
        }
        if (b >= 0xF0 && b <= 0xF4) {
            if (!tail(1) || !tail(2) || !tail(3) || (b == 0xF0 && at(1) < 0x90) || (b == 0xF4 && at(1) > 0x8F)) { return 0; }
            out = (char32_t)((b & 0x07) << 18 | (at(1) & 0x3F) << 12 | (at(2) & 0x3F) << 6 | (at(3) & 0x3F));
            return 4;
        }
        return 0;
    }

    inline bool ValidUtf8(std::string_view s) {
        for (char32_t c = 0; !s.empty();) {
            const size_t n = Decode(s, c);
            if (n == 0) { return false; }
            s.remove_prefix(n);
        }
        return true;
    }

    inline void Append(std::string& out, char32_t c) {
        if (c < 0x80) { out.push_back((char)c); }
        else if (c < 0x800) { out.push_back((char)(0xC0 | c >> 6)); out.push_back((char)(0x80 | (c & 0x3F))); }
        else if (c < 0x10000) { out.push_back((char)(0xE0 | c >> 12)); out.push_back((char)(0x80 | (c >> 6 & 0x3F))); out.push_back((char)(0x80 | (c & 0x3F))); }
        else { out.push_back((char)(0xF0 | c >> 18)); out.push_back((char)(0x80 | (c >> 12 & 0x3F))); out.push_back((char)(0x80 | (c >> 6 & 0x3F))); out.push_back((char)(0x80 | (c & 0x3F))); }
    }

    // UTF-16 → UTF-8。組になっていないサロゲートは U+FFFD にする
    template <class Char>
    inline std::string FromUtf16(std::basic_string_view<Char> s) {
        std::string out;
        out.reserve(s.size() * 3);
        for (size_t i = 0; i < s.size(); ++i) {
            char32_t c = (char16_t)s[i];
            if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.size() && (char16_t)s[i + 1] >= 0xDC00 && (char16_t)s[i + 1] <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + ((char16_t)s[i + 1] - 0xDC00);
                ++i;
            }
            else if (c >= 0xD800 && c <= 0xDFFF) { c = 0xFFFD; }
            Append(out, c);
        }
        return out;
    }

    // UTF-8 → UTF-16。壊れたバイトは 1 バイトごとに U+FFFD にする
    template <class String = std::u16string>
    inline String ToUtf16(std::string_view s) {
        String out;
        out.reserve(s.size());
        using Char = typename String::value_type;
        while (!s.empty()) {
            char32_t c = 0;
            size_t n = Decode(s, c);
            if (n == 0) { c = 0xFFFD; n = 1; }
            s.remove_prefix(n);
            if (c >= 0x10000) {
                c -= 0x10000;
                out.push_back((Char)(0xD800 + (c >> 10)));
                out.push_back((Char)(0xDC00 + (c & 0x3FF)));
            }
            else { out.push_back((Char)c); }
        }
        return out;
    }

#ifdef _WIN32
    // Windows の API (W の付く方) に渡す文字列
    inline std::wstring Wide(std::string_view s) { return ToUtf16<std::wstring>(s); }
#endif

    // パス → UTF-8
    inline std::string ToU8(const fs::path& path) {
#ifdef _WIN32
        return FromUtf16(std::wstring_view(path.native()));
#else
        return path.native();
#endif
    }

    // パス → UTF-8 (区切りを / にそろえる。保存データのキー用)
    inline std::string ToU8Generic(const fs::path& path) {
        std::string out = ToU8(path);
#ifdef _WIN32
        for (char& c : out) { if (c == '\\') { c = '/'; } }
#endif
        return out;
    }

    // UTF-8 → パス。UTF-8 として読めない時 (古い版が Shift_JIS で書いた記録の名前など) は Shift_JIS として読み、
    // それもできなければ ASCII 以外を _ にする
    inline fs::path FromU8(std::string_view s) {
#ifdef _WIN32
        if (ValidUtf8(s)) { return fs::path(Wide(s)); }
        if (s.size() < 0x10000) {
            constexpr unsigned long strict = 8;     // MB_ERR_INVALID_CHARS
            const int n = MultiByteToWideChar(932, strict, s.data(), (int)s.size(), nullptr, 0);
            if (n > 0) {
                std::wstring w((size_t)n, L'\0');
                if (MultiByteToWideChar(932, strict, s.data(), (int)s.size(), w.data(), n) == n) { return fs::path(std::move(w)); }
            }
        }
        std::wstring safe;
        for (const unsigned char c : s) { safe.push_back(c < 0x80 ? (wchar_t)c : L'_'); }
        return fs::path(std::move(safe));
#else
        return fs::path(std::string(s));
#endif
    }
}
