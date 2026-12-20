#pragma once
// 譜面制作の自動保存: 保存していない譜面を、譜面のファイルとは別の場所 (autosave フォルダ) に 1 譜面 1 ファイルで残す。
// ファイルの中身は「名前=値」の行、空行、TJA (UTF-8) の順。TJA の長さも書いておき、途中で切れたファイルは復元に使わない。
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace autosave {
    namespace fs = std::filesystem;

    struct Entry {
        fs::path Path;              // 譜面の保存先 (絶対パス)
        int64_t SavedAt = 0;        // 自動保存した時刻 (UNIX 秒)
        bool Sjis = false;          // 保存する時の文字コード
        int Course = 0;
        int Measure = 0;
        std::string Text;           // TJA
    };

    inline std::string Utf8(const fs::path& path) {
        const auto text = path.u8string();
        return { text.begin(), text.end() };
    }
    inline fs::path Normalize(const fs::path& path) {
        std::error_code ec;
        const fs::path absolute = fs::absolute(path, ec);
        return (ec ? path : absolute).lexically_normal();
    }
    // 譜面ごとのファイル名 (パスの FNV-1a。Windows では英字の大文字・小文字を区別しない)
    inline fs::path FileFor(const fs::path& folder, const fs::path& chart) {
        uint64_t hash = 14695981039346656037ull;
        for (char c : Utf8(Normalize(chart))) {
#ifdef _WIN32
            if (c >= 'A' && c <= 'Z') { c = (char)(c - 'A' + 'a'); }
#endif
            hash = (hash ^ (unsigned char)c) * 1099511628211ull;
        }
        return folder / (std::format("{:016x}", hash) + ".autosave");
    }
    // 書いた内容がディスクに届くまで待つ (直後に PC が落ちても、中身の無いファイルが残らないように)
    inline bool WriteDurable(const fs::path& path, std::string_view bytes) {
#ifdef _WIN32
        std::FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"wb") != 0) { file = nullptr; }
#else
        std::FILE* file = std::fopen(path.c_str(), "wb");
#endif
        if (!file) { return false; }
        bool ok = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size() && std::fflush(file) == 0;
#ifdef _WIN32
        ok = ok && _commit(_fileno(file)) == 0;
#else
        ok = ok && fsync(fileno(file)) == 0;
#endif
        return std::fclose(file) == 0 && ok;
    }
    inline bool Write(const fs::path& folder, const Entry& entry) {
        std::error_code ec;
        fs::create_directories(folder, ec);
        const fs::path target = FileFor(folder, entry.Path);
        fs::path temp = target;
        temp += ".tmp";
        const std::string head = std::format("path={}\nsaved={}\nsjis={}\ncourse={}\nmeasure={}\nlength={}\n\n",
            Utf8(Normalize(entry.Path)), entry.SavedAt, entry.Sjis ? 1 : 0, entry.Course, entry.Measure, entry.Text.size());
        if (!WriteDurable(temp, head + entry.Text)) { fs::remove(temp, ec); return false; }
        fs::rename(temp, target, ec);
        if (ec) { std::error_code ignored; fs::remove(temp, ignored); return false; }
        return true;
    }
    inline std::optional<Entry> Read(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        if (!in) { return std::nullopt; }
        const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const size_t split = data.find("\n\n");
        if (split == std::string::npos) { return std::nullopt; }
        Entry entry;
        int64_t length = -1;
        for (size_t at = 0; at < split;) {
            const size_t end = data.find('\n', at);
            const std::string_view line(data.data() + at, end - at);
            at = end + 1;
            const size_t eq = line.find('=');
            if (eq == std::string_view::npos) { continue; }
            const std::string_view key = line.substr(0, eq), value = line.substr(eq + 1);
            if (key == "path") { entry.Path = fs::path(std::u8string(value.begin(), value.end())); continue; }
            int64_t number = 0;
            std::from_chars(value.data(), value.data() + value.size(), number);
            if (key == "saved") { entry.SavedAt = number; }
            else if (key == "sjis") { entry.Sjis = number != 0; }
            else if (key == "course") { entry.Course = (int)number; }
            else if (key == "measure") { entry.Measure = (int)number; }
            else if (key == "length") { length = number; }
        }
        entry.Text = data.substr(split + 2);
        if (entry.Path.empty() || entry.Text.empty() || (int64_t)entry.Text.size() != length) { return std::nullopt; }
        return entry;
    }
    inline std::optional<Entry> Find(const fs::path& folder, const fs::path& chart) { return Read(FileFor(folder, chart)); }
    inline void Remove(const fs::path& folder, const fs::path& chart) {
        std::error_code ec;
        fs::remove(FileFor(folder, chart), ec);
    }
    // 残っている自動保存 (新しい順)
    inline std::vector<Entry> List(const fs::path& folder) {
        std::vector<Entry> out;
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != ".autosave") { continue; }
            if (auto entry = Read(it->path())) { out.push_back(std::move(*entry)); }
        }
        std::ranges::stable_sort(out, [](const Entry& a, const Entry& b) { return a.SavedAt > b.SavedAt; });
        return out;
    }
}
