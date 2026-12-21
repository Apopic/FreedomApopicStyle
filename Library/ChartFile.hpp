// 譜面 (TJA) のヘッダを読む: 選曲画面の一覧・検索・段位の課題曲に使う情報と、その一覧のキャッシュ。
// 画面・音・Game の状態を使わないので、ワーカースレッドと UnitTests からも使える。
// <windows.h> (Windows) と ExString.hpp の依存を先に読み込んでおくこと (ゲームでは GameDependencies.hpp が読む)
#pragma once
#include "ExString.hpp"
#include "PathText.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace chartfile {
    namespace fs = std::filesystem;
    using json = nlohmann::json;

    // 文字幅を測る (演奏・リザルト画面のフォント)
    struct Measure {
        std::function<size_t(std::string_view)> PlayingTitle, PlayingSubtitle, ResultTitle, ResultSubtitle;
    };

    // キャッシュ保存用: パスは UTF-8 文字列として扱う (例外を投げない)
    inline std::string PathToU8(const fs::path& path) { return pathtext::ToU8(path); }
    inline fs::path U8ToPath(std::string_view str) { return pathtext::FromU8(str); }

    enum class CourseType {
        Null = -1,
        Easy,
        Normal,
        Hard,
        Oni,
        Edit,
        Tower,
        Dan,
        Count
    };

    enum class ExamTypes {
        Null = -1,
        Accuracy,
        Good,
        Ok,
        Bad,
        Score,
        Roll,
        HitNote,
        MaxCombo,
    };

    enum class ExamRange {
        Null = -1,
        More,
        Less,
    };

    struct ExamData {
        ExamTypes ExamType = ExamTypes::Null;
        ExamRange Range = ExamRange::Null;
        double PassVal[2]{ 0.0,0.0 };
    };

    struct CourseData {
        std::vector<uint64_t> Balloons = {};
        size_t Index = 0;
        uint64_t AddScore = 0;
        uint64_t Level = 0;
        bool IsPlayable = false;
        uint32_t NoteCount = 0;     // コンボ数 (音符 1～4 の数。分岐譜面は普通譜面)
    };

    class ChartData {
    public:

        ChartData() = default;
        explicit ChartData(const fs::path& path) { this->Load(path); }

        struct StrlenData {
            size_t Playing = 0;
            size_t Result = 0;
        };

        std::string Title = "";
        std::string Subtitle = "";
        std::string Genre = "";             // GENRE: ヘッダ
        std::string FolderGenre = "";       // 所属するジャンルフォルダ (genre.ini) の名前 (走査時に設定)
        double MinBPM = 120.0;              // BPM の範囲 (BPM: と #BPMCHANGE から求める)
        double MaxBPM = 120.0;
        bool TitleDisplay = true;
        bool SubtitleDisplay = true;
        StrlenData TitleStrlen;
        StrlenData SubtitleStrlen;
        double BPM = 120.0;
        double SongOffset = 0.0;
        double MovieOffset = 0.0;
        double DemoStart = 0.0;
        float SongVolume = 100.0;
        float SeVolume = 100.0;
        fs::path SongPath = "";
        fs::path MoviePath = "";
        fs::path ChartPath = "";
        std::string SongURL = "";
        std::string MovieURL = "";
        CourseData Courses[(size_t)CourseType::Count];

        std::vector<ExamData> ExamDatas;     // 段位の全体条件 (#START より前、または最初の #NEXTSONG より前の EXAMn)
        bool IsDan = false;

        // 段位の課題曲 (#NEXTSONG タイトル,サブタイトル,ジャンル,音源,SCOREINIT,SCOREDIFF,レベル,コース)
        struct DanSong {
            std::string Title;
            std::string Subtitle;
            std::string Genre;
            fs::path WavePath;
            uint64_t ScoreInit = 0;
            uint64_t ScoreDiff = 0;
            uint64_t Level = 0;
            std::string Course;
            size_t StartLine = 0;           // #NEXTSONG の行番号
            size_t TitleStrlen = 0;         // 演奏画面用 (measure 時のみ)
            size_t SubtitleStrlen = 0;
            std::vector<ExamData> Exams;    // この曲だけの条件 (#NEXTSONG の後に書かれた EXAMn)
        };
        std::vector<DanSong> DanSongs;

        // "種類,赤合格,金合格,範囲(m/l)" を読む
        static bool ParseExam(std::string_view data, ExamData& exam) {
            auto sp = split(data, ',');
            if (sp.size() < 3) { return false; }
            for (auto& v : sp) { v = strtrim(v); }
            static constexpr std::pair<std::string_view, ExamTypes> types[] = {
                { "g", ExamTypes::Accuracy }, { "jp", ExamTypes::Good }, { "jg", ExamTypes::Ok }, { "jb", ExamTypes::Bad },
                { "s", ExamTypes::Score }, { "r", ExamTypes::Roll }, { "h", ExamTypes::HitNote }, { "c", ExamTypes::MaxCombo },
            };
            auto type = std::ranges::find(types, sp[0], &std::pair<std::string_view, ExamTypes>::first);
            if (type == std::end(types)) { return false; }
            exam.ExamType = type->second;
            exam.PassVal[0] = svtov<double>(sp[1]);
            exam.PassVal[1] = svtov<double>(sp[2]);
            exam.Range = (sp.size() >= 4 && sp[3] == "l") ? ExamRange::Less : ExamRange::More;
            return true;
        }

        // preloaded: 読み込み済みのテキスト (LoadingProc で 2 回読まないため)
        // measure : 演奏・リザルト用の文字幅を測る (フォントを使うのでメインスレッド専用。nullptr なら測らない)
        std::string LoadError;      // Load が false を返した理由
        bool Load(const fs::path& path, const TextLines* preloaded = nullptr, const Measure* measure = nullptr) {
            TextLines owned;
            const TextLines* text = preloaded;
            LoadError.clear();
            if (text == nullptr) {
                if (!owned.Load(path, !measure)) {
                    LoadError = "ファイルを開けません (見つからない・使用中・アクセスできない)";
                    return false;
                }
                text = &owned;
            }
            const std::vector<std::string_view>& lines = text->lines;
            ChartPath = path;
            const fs::path dir = path.parent_path();

            size_t index = 0;
            uint64_t level = 0;
            uint64_t addscore = 0;
            std::vector<uint64_t> balloon;
            CourseType course = CourseType::Null;

            // 検索用: コンボ数と BPM の範囲
            bool incourse = false;
            size_t countcourse = 0;
            int branch = 0;                 // 0: 分岐外, 1: 普通, 2: 玄人, 3: 達人
            double minbpm = 0.0, maxbpm = 0.0;
            bool bpmchanged = false;

            bool hasSongURL = false, hasMovieURL = false;
            try {
                for (size_t i = 0; i < lines.size(); ++i) {
                    const std::string_view line = lines[i];
                    if (line.empty()) { continue; }

                    // 譜面データ行は検索用にコンボ数 (音符 1～4) だけ数える。分岐譜面は演奏時の総ノーツ数と同じく普通譜面を数える
                    if (incourse && branch <= 1) {
                        std::string_view data = strtrim(line);
                        if (!data.empty() && ((data.front() >= '0' && data.front() <= '9') || data.front() == ',')) {
                            if (auto comment = data.find("//"); comment != std::string_view::npos) {
                                data = data.substr(0, comment);
                            }
                            for (char ch : data) {
                                if (ch >= '1' && ch <= '4') { ++Courses[countcourse].NoteCount; }
                            }
                            continue;
                        }
                    }

                    // ヘッダはすべて行頭一致なので、譜面データ行 (数字・カンマ) やコメント・空白始まりは即スキップ
                    const char c = line.front();
                    if ((c >= '0' && c <= '9') || c == ',' || c == ' ' || c == '\t' || c == '/') { continue; }

                    if (c == '#') {
                        const std::string_view command = line.substr(0, line.find_first_of(" \t"));
                        if (command == "#BPMCHANGE") {
                            const double bpm = std::abs(svtov<double>(strtrim(line.substr(command.size()))));
                            if (bpm > 0) {
                                minbpm = bpmchanged ? std::min(minbpm, bpm) : bpm;
                                maxbpm = bpmchanged ? std::max(maxbpm, bpm) : bpm;
                                bpmchanged = true;
                            }
                        }
                        else if (command == "#BRANCHSTART" || command == "#BRANCHEND") { branch = 0; }
                        else if (command == "#N") { branch = 1; }
                        else if (command == "#E") { branch = 2; }
                        else if (command == "#M") { branch = 3; }
                        else if (command == "#END") { incourse = false; }
                        Exsubstr(line, "#START", [&](std::string_view data) {
                            if (course == CourseType::Null) {
                                course = CourseType::Oni;
                            }
                            IsDan = (course == CourseType::Dan);
                            Courses[(size_t)course].Index = index;
                            Courses[(size_t)course].Level = level;
                            Courses[(size_t)course].AddScore = addscore;
                            Courses[(size_t)course].Balloons = std::move(balloon);
                            Courses[(size_t)course].IsPlayable = true;
                            Courses[(size_t)course].NoteCount = 0;
                            balloon = std::vector<uint64_t>();
                            incourse = true;
                            countcourse = (size_t)course;
                            branch = 0;
                            });
                        if (IsDan) {
                            Exsubstr(line, "#NEXTSONG", [&](std::string_view data) {
                                auto sp = split(data, ',');
                                if (sp.size() < 4) { return; }
                                for (auto& v : sp) { v = strtrim(v); }
                                DanSong song;
                                song.Title = sp[0];
                                song.Subtitle = sp[1];
                                song.Genre = sp[2];
                                song.WavePath = dir / U8ToPath(sp[3]);
                                if (sp.size() > 4) { song.ScoreInit = svtov<uint64_t>(sp[4]); }
                                if (sp.size() > 5) { song.ScoreDiff = svtov<uint64_t>(sp[5]); }
                                if (sp.size() > 6) { song.Level = svtov<uint64_t>(sp[6]); }
                                if (sp.size() > 7) { song.Course = sp[7]; }
                                song.StartLine = i;
                                if (measure) {
                                    song.TitleStrlen = measure->PlayingTitle(song.Title);
                                    song.SubtitleStrlen = measure->PlayingSubtitle(song.Subtitle);
                                }
                                DanSongs.push_back(std::move(song));
                                });
                        }
                        continue;
                    }

                    Exsubstr(line, "TITLE:", [&](std::string_view data) {
                        if (data.starts_with("--")) {
                            data.remove_prefix(2);
                            TitleDisplay = false;
                        }
                        Title = data;
                        if (measure) {
                            TitleStrlen.Playing = measure->PlayingTitle(data);
                            TitleStrlen.Result = measure->ResultTitle(data);
                        }
                        });
                    Exsubstr(line, "GENRE:", [&](std::string_view data) {
                        Genre = data;
                        });
                    Exsubstr(line, "SUBTITLE:", [&](std::string_view data) {
                        if (data.starts_with("--")) {
                            data.remove_prefix(2);
                            SubtitleDisplay = false;
                        }
                        Subtitle = data;
                        if (measure) {
                            SubtitleStrlen.Playing = measure->PlayingSubtitle(data);
                            SubtitleStrlen.Result = measure->ResultSubtitle(data);
                        }
                        });
                    Exsubstr(line, "BPM:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        const double value = svtov<double>(data);
                        // 0・非数は時刻が無限大になるため無視する (既定の 120 のまま)
                        if (value != 0.0 && std::isfinite(value)) { BPM = value; }
                        });
                    Exsubstr(line, "OFFSET:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        SongOffset = svtov<double>(data);
                        });
                    Exsubstr(line, "MOVIEOFFSET:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        MovieOffset = svtov<double>(data);
                        });
                    Exsubstr(line, "DEMOSTART:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        DemoStart = svtov<double>(data);
                        });
                    Exsubstr(line, "SONGVOL:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        SongVolume = svtov<float>(data);
                        });
                    Exsubstr(line, "SEVOL:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        SeVolume = svtov<float>(data);
                        });
                    Exsubstr(line, "WAVE:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        SongPath = dir / U8ToPath(data);
                        });
                    Exsubstr(line, "BGMOVIE:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        MoviePath = dir / U8ToPath(data);
                        });
                    Exsubstr(line, "SONGURL:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        SongURL = data; hasSongURL = true;
                        });
                    Exsubstr(line, "MOVIEURL:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        MovieURL = data; hasMovieURL = true;
                        });
                    Exsubstr(line, "SONGLINK:", [&](std::string_view data) {
                        if (!hasSongURL && !data.empty()) { SongURL = data; }
                        });
                    Exsubstr(line, "MOVIELINK:", [&](std::string_view data) {
                        if (!hasMovieURL && !data.empty()) { MovieURL = data; }
                        });
                    Exsubstr(line, "COURSE:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        index = i;
                        course = CourseType::Null;
                        std::string str = ToLower(data);
                        if (str == "easy") {
                            course = CourseType::Easy;
                        }
                        else if (str == "normal") {
                            course = CourseType::Normal;
                        }
                        else if (str == "hard") {
                            course = CourseType::Hard;
                        }
                        else if (str == "oni") {
                            course = CourseType::Oni;
                        }
                        else if (str == "edit") {
                            course = CourseType::Edit;
                        }
                        else if (str == "tower") {
                            course = CourseType::Tower;
                        }
                        else if (str == "dan") {
                            course = CourseType::Dan;
                        }
                        if (course != CourseType::Null) {
                            return;
                        }
                        // 数値指定は範囲外だと Courses[] の範囲外アクセスになるため検証する
                        int num = svtov<int>(data);
                        if (num >= 0 && num < (int)CourseType::Count) {
                            course = (CourseType)num;
                        }
                        });
                    Exsubstr(line, "LEVEL:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        level = svtov<uint64_t>(data);
                        });
                    Exsubstr(line, "SCOREINIT:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        addscore = svtov<uint64_t>(data);
                        });
                    Exsubstr(line, "BALLOON:", [&](std::string_view data) {
                        if (data.empty()) { return; }
                        for (auto&& s : split(data, ',')) {
                            balloon.push_back(svtov<uint64_t>(s));
                        }
                        });
                    // EXAMn: (番号は問わない)。#NEXTSONG の後に書かれたものはその曲だけの条件として扱う
                    if (line.starts_with("EXAM")) {
                        const size_t colon = line.find(':');
                        if (colon != std::string_view::npos && colon > 4
                            && std::ranges::all_of(line.substr(4, colon - 4), [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
                            ExamData exam;
                            if (ParseExam(strtrim(line.substr(colon + 1)), exam)) {
                                (IsDan && !DanSongs.empty() ? DanSongs.back().Exams : ExamDatas).push_back(exam);
                            }
                        }
                    }
                }
            }
            catch (const std::exception& e) {
                LoadError = std::string("ヘッダーを読めません: ") + e.what();
                return false;
            }
            catch (...) {
                LoadError = "ヘッダーを読めません (不明なエラー)";
                return false;
            }
            const double basebpm = std::abs(BPM);
            MinBPM = bpmchanged ? std::min(basebpm, minbpm) : basebpm;
            MaxBPM = bpmchanged ? std::max(basebpm, maxbpm) : basebpm;
            return true;
        }

        // ---- 譜面キャッシュ用の入出力 (選曲画面で必要な情報のみ。文字幅は演奏開始時に測る) ----
        json ToCache() const {
            json courses = json::array();
            for (const auto& course : Courses) {
                courses.push_back({ course.Balloons, course.Index, course.AddScore, course.Level, course.IsPlayable, course.NoteCount });
            }
            auto ExamsToJson = [](const std::vector<ExamData>& list) {
                json arr = json::array();
                for (const auto& exam : list) {
                    arr.push_back({ (int)exam.ExamType, (int)exam.Range, exam.PassVal[0], exam.PassVal[1] });
                }
                return arr;
            };
            json exams = ExamsToJson(ExamDatas);
            json dansongs = json::array();
            for (const auto& song : DanSongs) {
                dansongs.push_back({
                    { "t", song.Title }, { "st", song.Subtitle }, { "g", song.Genre }, { "w", PathToU8(song.WavePath) },
                    { "si", song.ScoreInit }, { "sd", song.ScoreDiff }, { "l", song.Level }, { "c", song.Course },
                    { "line", song.StartLine }, { "ex", ExamsToJson(song.Exams) },
                });
            }
            return {
                { "t", Title }, { "st", Subtitle }, { "td", TitleDisplay }, { "sd", SubtitleDisplay },
                { "bpm", BPM }, { "of", SongOffset }, { "mo", MovieOffset }, { "ds", DemoStart },
                { "sv", SongVolume }, { "ev", SeVolume },
                { "wave", PathToU8(SongPath) }, { "movie", PathToU8(MoviePath) },
                { "sl", SongURL }, { "ml", MovieURL }, { "dan", IsDan },
                { "genre", Genre }, { "minb", MinBPM }, { "maxb", MaxBPM },
                { "c", std::move(courses) }, { "ex", std::move(exams) },
                { "dans", std::move(dansongs) },
            };
        }
        bool FromCache(const json& j) {
            try {
                Title = j.at("t").get<std::string>();
                Subtitle = j.at("st").get<std::string>();
                TitleDisplay = j.at("td").get<bool>();
                SubtitleDisplay = j.at("sd").get<bool>();
                BPM = j.at("bpm").get<double>();
                SongOffset = j.at("of").get<double>();
                MovieOffset = j.at("mo").get<double>();
                DemoStart = j.at("ds").get<double>();
                SongVolume = j.at("sv").get<float>();
                SeVolume = j.at("ev").get<float>();
                SongPath = U8ToPath(j.at("wave").get<std::string>());
                MoviePath = U8ToPath(j.at("movie").get<std::string>());
                SongURL = j.at("sl").get<std::string>();
                MovieURL = j.at("ml").get<std::string>();
                IsDan = j.at("dan").get<bool>();
                Genre = j.at("genre").get<std::string>();
                MinBPM = j.at("minb").get<double>();
                MaxBPM = j.at("maxb").get<double>();
                const json& courses = j.at("c");
                for (size_t i = 0; i < (size_t)CourseType::Count && i < courses.size(); ++i) {
                    const json& c = courses[i];
                    Courses[i].Balloons = c.at(0).get<std::vector<uint64_t>>();
                    Courses[i].Index = c.at(1).get<size_t>();
                    Courses[i].AddScore = c.at(2).get<uint64_t>();
                    Courses[i].Level = c.at(3).get<uint64_t>();
                    Courses[i].IsPlayable = c.at(4).get<bool>();
                    Courses[i].NoteCount = c.at(5).get<uint32_t>();
                }
                auto ExamsFromJson = [](const json& arr) {
                    std::vector<ExamData> list;
                    for (const json& e : arr) {
                        ExamData exam;
                        exam.ExamType = (ExamTypes)e.at(0).get<int>();
                        exam.Range = (ExamRange)e.at(1).get<int>();
                        exam.PassVal[0] = e.at(2).get<double>();
                        exam.PassVal[1] = e.at(3).get<double>();
                        list.push_back(exam);
                    }
                    return list;
                };
                ExamDatas = ExamsFromJson(j.at("ex"));
                DanSongs.clear();
                for (const json& d : j.at("dans")) {
                    DanSong song;
                    song.Title = d.at("t").get<std::string>();
                    song.Subtitle = d.at("st").get<std::string>();
                    song.Genre = d.at("g").get<std::string>();
                    song.WavePath = U8ToPath(d.at("w").get<std::string>());
                    song.ScoreInit = d.at("si").get<uint64_t>();
                    song.ScoreDiff = d.at("sd").get<uint64_t>();
                    song.Level = d.at("l").get<uint64_t>();
                    song.Course = d.at("c").get<std::string>();
                    song.StartLine = d.at("line").get<size_t>();
                    song.Exams = ExamsFromJson(d.at("ex"));
                    DanSongs.push_back(std::move(song));
                }
                return true;
            }
            catch (const json::exception&) {
                return false;
            }
        }
    };
}
