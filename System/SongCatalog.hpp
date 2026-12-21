// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    // 譜面のヘッダ (Library/ChartFile.hpp)
    using CourseType = chartfile::CourseType;
    using ExamTypes = chartfile::ExamTypes;
    using ExamRange = chartfile::ExamRange;
    using ExamData = chartfile::ExamData;
    using CourseData = chartfile::CourseData;
    using ChartData = chartfile::ChartData;
    // 演奏・リザルト画面のフォントで文字幅を測る (ChartData::Load に渡す。メインスレッド専用)
    chartfile::Measure ChartMeasure() const;

    // キャッシュ保存用: パスは UTF-8 文字列として扱う
    static std::string PathToU8(const fs::path& path);
    static fs::path U8ToPath(std::string_view str);

    struct BoxData;
    struct GenreData {
        GenreData() {}
        GenreData(const fs::path& path) { this->Load(path); }

        bool IsOpen = false;
        std::string FilePath = "";
        std::string Name = "";
        std::string Caption = "";
        Color3<int> GenreColor{};
        Color3<int> FontColor{};
        Color3<int> FontEdgeColor{};

        std::vector<std::unique_ptr<BoxData>> Datas;
        // 通常譜面 [0] / 段位譜面 [1] を含むか (-1: 未計算)。中身は一覧を作り直す時 (BuildCatalog) に作り直すので、一度計算すれば変わらない
        mutable int8_t HasChartCache[2] = { -1, -1 };

        void Load(const fs::path& path) {

            FilePath = PathToU8(path);
            TextLines text;
            text.Load(path);

            auto ColorCodeParse = [&](std::string_view data) -> Color3<int> {
                if (data.size() < 2) { return {}; }
                int color = 0;
                std::from_chars(data.data() + 1, data.data() + data.size(), color, 16);
                const int r = gfx::R((gfx::Color)color), g = gfx::G((gfx::Color)color), b = gfx::B((gfx::Color)color);
                return { (r - 128) * 2, (g - 128) * 2, (b - 128) * 2 };
                };

            for (std::string_view line : text.lines) {
                Exsubstr(line, "GenreName=", [&](std::string_view data) {
                    Name = data;
                    });
                Exsubstr(line, "GenreCaption=", [&](std::string_view data) {
                    Caption = data;
                    });
                Exsubstr(line, "GenreColor=", [&](std::string_view data) {
                    GenreColor = ColorCodeParse(data);
                    });
                Exsubstr(line, "FontColor=", [&](std::string_view data) {
                    FontColor = ColorCodeParse(data);
                    });
                Exsubstr(line, "FontEdgeColor=", [&](std::string_view data) {
                    FontEdgeColor = ColorCodeParse(data);
                    });
            }
        }

    };

    struct BoxData {

        BoxData() = default;
        explicit BoxData(ChartData* ptr) : m_Chart(ptr) {}
        explicit BoxData(GenreData* ptr) : m_Genre(ptr) {}
        ~BoxData() {
            delete m_Chart;
            delete m_Genre;
        }
        // 生ポインタを所有しているため、コピーすると二重解放になる
        BoxData(const BoxData&) = delete;
        BoxData& operator=(const BoxData&) = delete;

        bool IsGenre() const {
            return m_Genre != nullptr;
        };

        Color3<int> GenreColor{};
        Color3<int> FontColor{};
        Color3<int> FontEdgeColor{};

        ChartData* GetChart() const {
            return m_Chart;
        };
        GenreData* GetGenre() const {
            return m_Genre;
        };

        void SetBoxColor() {
            if (m_Genre == nullptr) {
                return;
            }
            GenreColor = m_Genre->GenreColor;
            FontColor = m_Genre->FontColor;
            FontEdgeColor = m_Genre->FontEdgeColor;
        };
        void SetBoxColor(const GenreData& data) {
            GenreColor = data.GenreColor;
            FontColor = data.FontColor;
            FontEdgeColor = data.FontEdgeColor;
        };

    private:

        ChartData* m_Chart = nullptr;
        GenreData* m_Genre = nullptr;
    };

    std::vector<std::unique_ptr<BoxData>> TempBoxDatas;
    std::vector<BoxData*> BoxDatas;

    // ジャンル (サブフォルダを含む) に通常譜面 / 段位譜面があるか
    static bool GenreHasCharts(const GenreData& genre, bool dan);

    int BoxDataIndex = 0;
    libarrier::Timer DemoSongPlayBlank;
    double DemoSongPlayBlankTime() const;

    struct ScoreData {
        uint64_t Score = 0;
        int Crown = 0;
        uint64_t Good = 0, Ok = 0, Bad = 0, Roll = 0, MaxCombo = 0;
        double Accuracy = 0;
        bool HasResult = false;
    };

    SoundData DemoSong = SoundData();
    bool DemoLoadFailed = false;
    std::chrono::steady_clock::time_point DemoPollNext{};
    void ResetDemoSong();
    void UpdateDemoSong(const ChartData& selected);

    size_t CourseIndex = (size_t)CourseType::Easy;
    bool IsCourseSelect = false;

    // ---- 譜面キャッシュ ----
    // 譜面ファイルのサイズと更新日時が一致すればパースを省略する。形式を変えたら ChartCacheVersion を上げること。
    static constexpr int ChartCacheVersion = 7;

    struct ChartScanItem {
        ChartData* Chart = nullptr;
        std::string FolderGenre;
        uintmax_t Size = 0;
        int64_t WriteTime = 0;
    };

    // ディレクトリを 1 回だけ列挙し、genre.ini があればジャンルとしてまとめる
    static void ScanChartDirectory(std::vector<std::unique_ptr<BoxData>>& out, const fs::path& dirpath, const GenreData* genre, std::vector<ChartScanItem>& items);
    static void ScanChartEntries(std::vector<std::unique_ptr<BoxData>>& out, const std::vector<fs::directory_entry>& entries, const GenreData* genre, std::vector<ChartScanItem>& items);

    // 譜面フォルダの設定値 (UTF-8) を実際のパスにする。相対パスは実行ファイルのフォルダから
    static fs::path ResolveSongDirectory(const std::string& dir);
    // 実行ファイルのフォルダからの相対パス (別ドライブなど相対にできなければ空)
    static std::string ToRelativeSongDirectory(const fs::path& absolute);

    static std::string CatalogBoxKey(const BoxData* box);
    catalog::Snapshot ChartWatchBaseline;
    std::optional<catalog::Snapshot> ChartWatchCandidate;
    std::future<catalog::Snapshot> ChartWatchTask;
    uint64_t ChartWatchGeneration = 0, ChartWatchTaskGeneration = 0;
    bool ChartReloadPending = false;
    std::chrono::steady_clock::time_point ChartWatchLast{};
    // 曲の一覧: 作る所 (BuildCatalog) はワーカースレッドでも動き、入れ替え (ApplyCatalog) はメインスレッドでする
    struct CatalogBuild {
        std::vector<std::unique_ptr<BoxData>> Boxes;
        catalog::Snapshot Baseline;
        std::vector<std::pair<std::string, uint64_t>> Charts, Vanished;     // 場所の変わった譜面を見分ける
        std::vector<std::pair<std::string, std::string>> Failed;            // 読めなかった譜面と理由
    };
    static CatalogBuild BuildCatalog(const std::vector<std::string>& dir, std::atomic<size_t>* done, std::atomic<size_t>* total);
    void ApplyCatalog(CatalogBuild&& build);
    std::future<CatalogBuild> CatalogTask;
    std::atomic<size_t> CatalogDone = 0, CatalogTotal = 0;
    std::string CatalogApplied;             // 反映した時に選曲画面へ出す言葉
    bool CatalogAgain = false;              // 読んでいる途中に読み直しを頼まれた (終わったらもう一度読む)
    std::string CatalogAgainApplied;
    void ReloadCharts(std::string applied = {});
    void CatalogFinishAll();
    bool CatalogHasCharts(bool dan) const;
    void CatalogNeed(bool dan);
    void EnumChartAsync(const std::vector<std::string>& dir, std::string applied = {});
    bool CatalogLoading() const { return CatalogTask.valid(); }
    bool CatalogReady() const;
    void CatalogFinish();
    void CatalogPoll();
    bool CatalogReadyFor(Scene scene);
    // 譜面の中身の番号 → 今の場所 (FavoriteKey)。場所の変わった譜面のリプレイを探すのにも使う
    std::unordered_map<uint64_t, std::string> ChartKeyByHash;
    void RelinkMovedCharts(const std::vector<std::pair<std::string, uint64_t>>& charts, const std::vector<std::pair<std::string, uint64_t>>& vanished);
    void ChartWatchUpdate();
    skincatalog::Watch SkinWatch;
    std::future<catalog::Snapshot> SkinWatchTask;
    fs::path SkinWatchRoot;
    std::chrono::steady_clock::time_point SkinWatchLast{};
    bool SkinReloadSafe() const;
    void ReloadSkinAtSafePoint();
    void FinishSkinReload();
    void SkinWatchUpdate();
    // ===================================================================== 譜面検索・お気に入り
    // 検索は空白区切りの条件をすべて満たす譜面を表示する (AND)。
    //   単語          : タイトル・サブタイトル・ジャンルのどれかに含む
    //   t: s: g:      : タイトル / サブタイトル / ジャンルに含む
    //   c:            : コース (easy normal hard oni edit(ura) tower dan / かんたん ふつう むずかしい おに 裏 / 0～6)
    //   lv:           : レベル (lv:8 でレベル 8 の譜面)
    //   数値は "8"、"8-10"、">=8"、"<=8"、">8"、"<8"、"8+" で指定する。fav で お気に入りのみ
    // c: を指定すると lv: と combo: はそのコースで判定し、指定しなければどれかのコースが満たせばよい。

    struct SearchRange {
        bool Active = false;
        double Min = -std::numeric_limits<double>::infinity();
        double Max = std::numeric_limits<double>::infinity();
        bool Contains(double v) const { return v >= Min && v <= Max; }
    };

    struct SearchQuery {
        std::vector<std::string> Words, Title, Subtitle, Genre;
        int Course = -1;
        SearchRange Level;              // lv:8 (レベルがちょうど 8)
        bool FavoriteOnly = false;
        std::string ExactText;          // タイトルかサブタイトルが完全に一致 (正規化済み)
        std::vector<std::string> GenreFolders;  // このジャンルフォルダ (と中のジャンル) の譜面だけ (小文字)

        bool Empty() const {
            return Words.empty() && Title.empty() && Subtitle.empty() && Genre.empty() && Course < 0
                && !Level.Active && !FavoriteOnly
                && ExactText.empty() && GenreFolders.empty();
        }
    };

    std::unordered_set<std::string> Favorites;
    bool FavoritesLoaded = false;
    std::string SelectMessage;              // 選曲画面に一時的に出すメッセージ
    std::chrono::steady_clock::time_point SelectMessageUntil{};

    void ShowSelectMessage(std::string message);

    // 全角英数字・記号と全角空白を半角にし、英字を小文字にそろえる (IME で入力しても検索できるように)
    static std::string NormalizeSearchText(std::string_view in);

    static std::optional<double> ParseSearchNumber(std::string_view v);
    static int ParseSearchCourse(std::string_view v);

    static SearchQuery ParseSearch(std::string_view text);

    bool MatchChart(const ChartData& chart, const SearchQuery& q) const;

    // ---- お気に入り (favorites.json に保存。ゲームのフォルダ内の譜面は相対パスで記録し、フォルダを移動しても残るようにする) ----
    static std::string FavoriteKey(const fs::path& chartpath);
    void LoadFavorites();
    void SaveFavorites();
    bool IsFavorite(const ChartData& chart) const;
    // ジャンル内の譜面を (サブジャンルも含めて) 集める
    void CollectGenreCharts(const GenreData& genre, std::vector<const ChartData*>& out) const;
    // 譜面ならその譜面を、ジャンルなら中の譜面をまとめて登録・解除する (全部登録済みなら解除、それ以外は全部登録)
    void ToggleFavorite(BoxData* box);
    void ToggleFavoriteSelected();
    void ToggleFavoriteOnly();
    // 一覧を作り直す。条件 (検索・お気に入りのみ) があれば、ジャンルの開閉に関係なく該当する譜面を一覧にする
    void BoxDatasUpdate();

    // 選曲画面の上部: 検索条件・件数・お知らせ / 検索欄を開いている間は書き方の例
    void DrawSearchStatus(const FontData& font);
    void DrawFavoriteMark(const GraphData& box, const FontData& font, float y);

    std::vector<uint8_t> FileToMem(const fs::path& path);
    void MemToFile(const fs::path& path, const std::vector<uint8_t>& datas);
#ifndef __ANDROID__
    void FileImport();
    // 取り込み (コピー・展開) は裏で進める
    struct ImportResult {
        size_t Imported = 0;                                        // 取り込めたファイル・フォルダ・zip の数
        std::vector<std::pair<std::string, std::string>> Failed;    // 取り込めなかったものと理由
        size_t Conflicts = 0;                                       // もうある同じ名前のファイルの数 (Check の時)
        std::string FirstConflict;
    };
    // もうある同じ名前のファイルの扱い。Check: 1 つでもあれば何も書かずに数だけ返す (利用者に聞いてから、もう一度呼ぶ)
    enum class ImportMode { Check, Overwrite, KeepExisting };
    static ImportResult ImportFiles(const std::vector<std::string>& files, const fs::path& folder, ImportMode mode,
        std::atomic<size_t>& done, std::atomic<size_t>& entries, const std::atomic<bool>& cancel);
    void ImportStart(std::vector<std::string> files, const fs::path& folder, std::string addRoot, ImportMode mode = ImportMode::Check);
    void ImportPoll();
    std::future<ImportResult> ImportTask;
    std::atomic<size_t> ImportDone = 0, ImportTotal = 0, ImportEntries = 0;
    std::atomic<bool> ImportCancel = false;
    std::vector<std::string> ImportSources; // 取り込み中のファイルと取り込み先 (聞いた後にもう一度始める)
    fs::path ImportFolder;
    std::string ImportAddRoot;              // 取り込み先が譜面フォルダの外なら、終わった時に譜面フォルダへ足す
#endif
#ifndef __ANDROID__
    // ---- SONGURL / MOVIEURL のダウンロード ----
    // cmd / PowerShell を経由せず yt-dlp を CreateProcessW で直接起動する。
    // シェルが介在しないため、URL に記号が含まれていてもコマンドとして解釈されることはない。

    // CommandLineToArgvW の規則に従って引数をクォートする
    static std::wstring QuoteArg(const std::wstring& arg);

    // プロセスの終了を待つ間もメッセージ処理と画面更新を続け、ウィンドウが「応答なし」にならないようにする
    bool RunProcess(const std::vector<std::wstring>& args, const fs::path& workdir, const char* status);

    // ---- 外部ツール (ffmpeg / yt-dlp) ----
    // ゲームには同梱せず、必要になった時にプレイヤーの同意を得て配布元から導入する (Library/ToolInstaller.hpp)
    enum class ToolKind { Ffmpeg, YtDlp };
    static const char* ToolName(ToolKind kind);
    // ゲームのフォルダ → PATH の順に探す (見つからなければ空)
    static fs::path FindTool(ToolKind kind);
    // 導入の説明 (配布元とライセンス) を見せて同意を得る
    static bool ConfirmToolInstall(ToolKind kind, const char* reason);
    // 導入を実行する (終わるまで進み具合を表示する。Esc で中止)
    bool InstallTool(ToolKind kind);
    // ツールが無ければ導入を提案する (導入済み・導入できたら true)
    bool EnsureTool(ToolKind kind, const char* reason);

    void MediaDownload(const std::string& link, const fs::path& path, const char* confirm, const char* failed, const wchar_t* ext, const std::vector<std::wstring>& options);
#endif
#ifdef __ANDROID__
    // Android: MainActivity.DownloadMedia (youtubedl-android) を別スレッドで呼び、終わるまで進み具合を表示する
    bool AndroidDownloadMedia(const std::string& link, const fs::path& path, bool audio);
#endif
    void SongDownload(const std::string& link, const fs::path& path);
    void MovieDownload(const std::string& link, const fs::path& path);
#endif // FAS_GAME_MEMBER_DECLARATIONS
