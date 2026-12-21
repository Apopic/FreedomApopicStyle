#pragma once
// リプレイのファイル形式。打撃の時刻と、判定の結果が変わる設定を残す (音源・譜面そのものは入れない)。
//   "FASREPL1" + 見出しの長さ (u32) + 見出し (JSON) + 曲ごとに { 打撃の数 (u32) + 打撃 }
//   打撃 = 前に判定した時刻・判定した時刻・叩いた時刻 (double 譜面のミリ秒) + レーン (u8)
// 見逃しや連打・分岐は、判定の処理をした時刻でも結果が変わる。打撃のあった処理と、その 1 つ前の処理の時刻を残しておき、
// 再生する時はその間に余計な処理をしないことで、元の演奏と同じ順に判定する。
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "nlohmann/json.hpp"

namespace replay {
    namespace fs = std::filesystem;
    using Json = nlohmann::json;

    inline constexpr std::string_view Magic = "FASREPL1";
    inline constexpr const char* Extension = ".fasreplay";
    inline constexpr size_t HitBytes = 8 * 3 + 1;
    inline constexpr uint64_t MaxFileSize = 64ull * 1024 * 1024;
    inline constexpr uint8_t LateFlag = 4;      // その処理の見逃しの判定より後に判定した打撃 (タッチ・ウィンドウのキー入力)
    static_assert(std::endian::native == std::endian::little);

    struct Hit {
        double Prev = 0;    // 1 つ前に判定の処理をした時刻
        double Proc = 0;    // この打撃を処理した時刻
        double At = 0;      // 叩いた時刻
        uint8_t Lane = 0;   // 0 左ドン 1 左カッ 2 右ドン 3 右カッ。LateFlag を足すことがある
        bool operator==(const Hit&) const = default;
    };

    // 演奏の結果が変わる設定 (再生する間だけ、これに置き換える)
    struct Options {
        double JudgeGood = 25, JudgeOk = 75, JudgeBad = 100;
        double JudgeOffset = 0, SongOffset = 0, ChartOffset = 0;
        double SongSpeed = 1, ChartSpeed = 1;
        double HiddenLevel = 0, SuddenLevel = 0;
        int RandomRate = 0;
        bool JiroChartMode = false, AutoPlay = false, TrainingMode = false;
        std::string PlayerName, TitleName;
    };

    struct Header {
        std::string Chart;          // 譜面のファイル (ゲームのフォルダからの相対パス)
        uint64_t ChartHash = 0;     // 譜面の中身 (変わっていたら知らせる)
        int Course = 0;
        uint32_t Seed = 0;          // 音符の色の入れ替え (RandomRate)
        std::string Title, Subtitle, CourseName;
        std::string Date;           // 2026-12-20 14:10:05
        uint64_t Score = 0, Good = 0, Ok = 0, Bad = 0, Roll = 0, MaxCombo = 0;
        double Accuracy = 0;
        int Crown = 0;
        bool Keep = false;          // 古いものから消す時に残す
        Options Play;
    };

    struct Data {
        Header Info;
        std::vector<std::vector<Hit>> Songs;    // 段位は課題曲ごと、それ以外は 1 つ
    };

    inline uint64_t Hash(std::string_view text) {       // FNV-1a
        uint64_t h = 14695981039346656037ull;
        for (unsigned char c : text) {
            if (c == '\r') { continue; }     // 改行の書き方だけの違いは同じ譜面とみなす
            h = (h ^ c) * 1099511628211ull;
        }
        return h;
    }

#define FAS_REPLAY_HEADER(X) X(Chart) X(ChartHash) X(Course) X(Seed) X(Title) X(Subtitle) X(CourseName) X(Date) X(Score) X(Good) X(Ok) X(Bad) X(Roll) X(MaxCombo) X(Accuracy) X(Crown) X(Keep)
#define FAS_REPLAY_OPTIONS(X) X(JudgeGood) X(JudgeOk) X(JudgeBad) X(JudgeOffset) X(SongOffset) X(ChartOffset) X(SongSpeed) X(ChartSpeed) X(HiddenLevel) X(SuddenLevel) X(RandomRate) X(JiroChartMode) X(PlayerName) X(TitleName)

    inline std::string HeaderText(const Header& h) {
        Json j = Json::object(), o = Json::object();
#define X(name) j[#name] = h.name;
        FAS_REPLAY_HEADER(X)
#undef X
#define X(name) o[#name] = h.Play.name;
        FAS_REPLAY_OPTIONS(X)
#undef X
        // オート (打鍵は残さず、再生する時にオートで演奏し直す) と、段位のトレーニング
        o["AutoPlay"] = h.Play.AutoPlay;
        o["TrainingMode"] = h.Play.TrainingMode;
        j["Options"] = std::move(o);
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    }
    inline std::optional<Header> ParseHeader(std::string_view text) {
        const Json j = Json::parse(text, nullptr, false);
        if (!j.is_object()) { return std::nullopt; }
        Header h;
        try {
#define X(name) h.name = j.value(#name, h.name);
            FAS_REPLAY_HEADER(X)
#undef X
            if (const auto it = j.find("Options"); it != j.end() && it->is_object()) {
                const Json& o = *it;
#define X(name) h.Play.name = o.value(#name, h.Play.name);
                FAS_REPLAY_OPTIONS(X)
#undef X
                h.Play.AutoPlay = o.value("AutoPlay", false);
                h.Play.TrainingMode = o.value("TrainingMode", false);
            }
        }
        catch (const Json::exception&) { return std::nullopt; }
        const auto& p = h.Play;
        for (double v : { p.JudgeGood, p.JudgeOk, p.JudgeBad, p.JudgeOffset, p.SongOffset, p.ChartOffset, p.SongSpeed, p.ChartSpeed, p.HiddenLevel, p.SuddenLevel, h.Accuracy }) {
            if (!std::isfinite(v)) { return std::nullopt; }
        }
        if (h.Chart.empty() || h.Course < 0 || p.SongSpeed <= 0 || p.SongSpeed > 100 || p.JudgeBad < 0) { return std::nullopt; }
        return h;
    }

    inline std::string Encode(const Data& d) {
        std::string out(Magic);
        auto raw = [&](const auto& v) { char b[sizeof(v)]; std::memcpy(b, &v, sizeof(v)); out.append(b, sizeof(v)); };
        const std::string head = HeaderText(d.Info);
        raw((uint32_t)head.size());
        out += head;
        raw((uint32_t)d.Songs.size());
        for (const auto& song : d.Songs) {
            raw((uint32_t)song.size());
            for (const Hit& h : song) { raw(h.Prev); raw(h.Proc); raw(h.At); raw(h.Lane); }
        }
        return out;
    }

    // 壊れたファイルなら nullopt (どんな中身でも範囲外を読まない)
    inline std::optional<Data> Decode(std::string_view in) {
        if (!in.starts_with(Magic)) { return std::nullopt; }
        in.remove_prefix(Magic.size());
        auto raw = [&](auto& v) {
            if (in.size() < sizeof(v)) { return false; }
            std::memcpy(&v, in.data(), sizeof(v));
            in.remove_prefix(sizeof(v));
            return true;
        };
        uint32_t len = 0, songs = 0;
        if (!raw(len) || in.size() < len) { return std::nullopt; }
        auto head = ParseHeader(in.substr(0, len));
        in.remove_prefix(len);
        if (!head || !raw(songs) || songs == 0 || songs > 1000) { return std::nullopt; }
        Data d{ std::move(*head), {} };
        for (uint32_t i = 0; i < songs; ++i) {
            uint32_t count = 0;
            if (!raw(count) || in.size() / HitBytes < count) { return std::nullopt; }
            auto& song = d.Songs.emplace_back(count);
            double last = -1e300;
            for (Hit& h : song) {
                raw(h.Prev); raw(h.Proc); raw(h.At); raw(h.Lane);
                if (!std::isfinite(h.Prev) || !std::isfinite(h.Proc) || !std::isfinite(h.At) || h.Lane > 7 || h.Prev > h.Proc || h.Proc < last) { return std::nullopt; }
                last = h.Proc;
            }
        }
        return d;
    }

    // 書きかけのファイルを残さないよう、別の名前で書いてから置き換える
    inline bool Save(const fs::path& path, const Data& d) {
        const std::string bytes = Encode(d);
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        fs::path temp = path;
        temp += ".tmp";
        {
            std::ofstream f(temp, std::ios::binary | std::ios::trunc);
            if (!f.write(bytes.data(), (std::streamsize)bytes.size()) || !f.flush()) { f.close(); fs::remove(temp, ec); return false; }
        }
        fs::rename(temp, path, ec);
        if (ec) { std::error_code ignore; fs::remove(temp, ignore); return false; }
        return true;
    }
    inline std::optional<Data> Load(const fs::path& path) {
        std::error_code ec;
        const auto size = fs::file_size(path, ec);
        if (ec || size > MaxFileSize) { return std::nullopt; }
        std::ifstream f(path, std::ios::binary);
        std::string bytes((size_t)size, '\0');
        if (!f.read(bytes.data(), (std::streamsize)size)) { return std::nullopt; }
        return Decode(bytes);
    }
    // 見出しだけ読む (一覧用)
    inline std::optional<Header> LoadHeader(const fs::path& path) {
        std::ifstream f(path, std::ios::binary);
        char magic[8]{};
        uint32_t len = 0;
        if (!f.read(magic, sizeof(magic)) || std::string_view(magic, sizeof(magic)) != Magic || !f.read((char*)&len, sizeof(len)) || len > 1024 * 1024) { return std::nullopt; }
        std::string text(len, '\0');
        if (!f.read(text.data(), len)) { return std::nullopt; }
        return ParseHeader(text);
    }

    struct Entry { fs::path Path; Header Info; };

    // フォルダのリプレイのファイル (名前の頭が日時なので、新しい順に並ぶ)
    inline std::vector<fs::path> Files(const fs::path& dir) {
        std::vector<fs::path> out;
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() == Extension) { out.push_back(it->path()); }
        }
        std::ranges::sort(out, [](const fs::path& a, const fs::path& b) { return b.filename() < a.filename(); });
        return out;
    }
    inline std::vector<Entry> List(const fs::path& dir) {
        std::vector<Entry> out;
        for (const auto& path : Files(dir)) {
            if (auto h = LoadHeader(path)) { out.push_back({ path, std::move(*h) }); }
        }
        return out;
    }
    // オートは何度でも同じように演奏できるので、少しだけ残す
    inline constexpr int MaxAuto = 20;
    // 新しい方から max 個を残して消す (「残す」を付けたもの・読めないものは消さず、数にも入れない)。0 なら消さない。
    // オートは別に数えて maxAuto 個まで残す (オートを何度流しても、自分で叩いたリプレイは押し出されない)
    inline int Prune(const fs::path& dir, int max, int maxAuto = MaxAuto) {
        if (max <= 0) { return 0; }
        maxAuto = std::min(maxAuto, max);
        const auto files = Files(dir);
        if ((int)files.size() <= maxAuto) { return 0; }
        int count = 0, autos = 0, removed = 0;
        for (const auto& path : files) {
            const auto h = LoadHeader(path);
            if (!h || h->Keep || (h->Play.AutoPlay ? ++autos <= maxAuto : ++count <= max)) { continue; }
            std::error_code ec;
            removed += fs::remove(path, ec) ? 1 : 0;
        }
        return removed;
    }
}
