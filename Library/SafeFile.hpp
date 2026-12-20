#pragma once
// 記録や設定のファイルを、書いている途中で PC が落ちても失わないように読み書きする。
//   書く時: 別の名前で書いてディスクに届いてから置き換える。1 つ前の内容は .bak に残す
//   読む時: 壊れていたら .broken に退避し、.bak から戻す
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace safefile {
    namespace fs = std::filesystem;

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
    inline fs::path With(fs::path path, const char* suffix) { path += suffix; return path; }

    inline bool Write(const fs::path& path, std::string_view bytes, bool backup = true) {
        const fs::path temp = With(path, ".tmp");
        std::error_code ec, ignored;
        if (!WriteDurable(temp, bytes)) { fs::remove(temp, ignored); return false; }
        if (backup && fs::exists(path, ec)) { fs::copy_file(path, With(path, ".bak"), fs::copy_options::overwrite_existing, ignored); }
        fs::rename(temp, path, ec);
        if (ec) { fs::remove(temp, ignored); return false; }
        return true;
    }

    // parse: 中身を読んで std::optional を返す (壊れていたら空)。ファイルが無い時は .bak を使わない (利用者が消した時に戻さない)
    template<class Parse>
    auto Read(const fs::path& path, Parse parse) -> decltype(parse(std::string())) {
        auto load = [](const fs::path& file) -> std::optional<std::string> {
            std::ifstream in(file, std::ios::binary);
            if (!in) { return std::nullopt; }
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        std::error_code ec;
        if (!fs::exists(path, ec)) { return std::nullopt; }
        const auto bytes = load(path);
        if (bytes) {
            if (auto value = parse(*bytes)) { return value; }
            fs::rename(path, With(path, ".broken"), ec);
        }
        const fs::path bak = With(path, ".bak");
        const auto old = load(bak);
        if (!old) { return std::nullopt; }
        auto value = parse(*old);
        if (value && bytes) { fs::copy_file(bak, path, fs::copy_options::overwrite_existing, ec); }
        return value;
    }
}
