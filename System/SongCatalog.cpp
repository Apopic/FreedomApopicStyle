#include "../Game.hpp"
#ifndef __ANDROID__
#include "cppunzip.hpp"
#endif

// どちらも例外を投げない (Library/PathText.hpp)。UTF-8 として読めない名前 (古い版が Shift_JIS で書いた記録など) は Shift_JIS として読む
std::string Game::PathToU8(const fs::path& path) { return pathtext::ToU8(path); }
fs::path Game::U8ToPath(std::string_view str) { return pathtext::FromU8(str); }

chartfile::Measure Game::ChartMeasure() const {
    const auto& play = Skin.Base->Playing.Font;
    const auto& result = Skin.Base->Result.Font;
    auto width = [](int handle) { return [handle](std::string_view text) { return GetStrlen(text, handle); }; };
    return { width(play.Title.Handle), width(play.SubTitle.Handle), width(result.Title.Handle), width(result.SubTitle.Handle) };
}

bool Game::GenreHasCharts(const GenreData& genre, bool dan) {
    int8_t& cached = genre.HasChartCache[dan ? 1 : 0];
    if (cached < 0) {
        cached = 0;
        for (const auto& data : genre.Datas) {
            if (data->IsGenre() ? GenreHasCharts(*data->GetGenre(), dan) : data->GetChart()->IsDan == dan) {
                cached = 1;
                break;
            }
        }
    }
    return cached != 0;
}

double Game::DemoSongPlayBlankTime() const {
    return 0.25;
}

void Game::ResetDemoSong() {
    // 読み込み中の DeleteSoundMem は待機することがあるので、選曲操作では解放しない。
    if (DemoSong.Handle != -1 && snd::IsReady(DemoSong.Handle)) { DemoSong.Stop(); }
    DemoLoadFailed = false;
    DemoPollNext = {};
}

void Game::UpdateDemoSong(const ChartData& selected) {
    // 試聴の完了・ループ確認は 10ms 周期で十分。入力周期ごとに音声ミキサーのロックを何度も取得しない。
    const auto now = std::chrono::steady_clock::now();
    if (now < DemoPollNext) { return; }
    DemoPollNext = now + std::chrono::milliseconds(10);
    const std::string path = PathToU8(selected.SongPath);
    // 非同期の展開が終わるまで待つ。展開に失敗した音 (データが無い) は失敗として扱う
    if (DemoSong.Handle != -1 && !snd::IsReady(DemoSong.Handle)) { return; }
    if (DemoSong.Handle != -1 && !snd::Data(DemoSong.Handle)) { DemoSong.Delete(); DemoLoadFailed = true; }
    if (DemoSong.FilePath != path || (DemoSong.Handle == -1 && !DemoLoadFailed)) {
        DemoSong.Delete();
        DemoSong.LoadAsync(path);
        DemoLoadFailed = DemoSong.Handle == -1;
        return;
    }
    if (DemoSong.Handle != -1 && !DemoSong.IsPlay()) {
        DemoSong.FinishAsync();
        const double duration = snd::TotalMs(DemoSong.Handle), preview = selected.DemoStart * 1000;
        DemoSong.SetCurrent(std::isfinite(preview) && preview >= 0 && preview < duration ? preview : 0);
        DemoSong.SetVolume(selected.SongVolume * Config.SongVolume / 100);
        DemoSong.Play(false);
    }
}

void Game::ScanChartDirectory(std::vector<std::unique_ptr<BoxData>>& out, const fs::path& dirpath, const GenreData* genre, std::vector<ChartScanItem>& items) {
    std::vector<fs::directory_entry> entries;
    std::error_code ec;
    for (fs::directory_iterator it(dirpath, ec), end; !ec && it != end; it.increment(ec)) {
        entries.push_back(*it);
    }

    auto genreit = std::ranges::find_if(entries, [](const fs::directory_entry& e) { return e.path().filename() == "genre.ini"; });
    if (genreit != entries.end()) {
        auto ownedGenre = std::make_unique<GenreData>(genreit->path());
        auto box = std::make_unique<BoxData>(ownedGenre.get());
        ownedGenre.release();
        box->SetBoxColor();
        GenreData* newgenre = box->GetGenre();
        out.push_back(std::move(box));
        ScanChartEntries(newgenre->Datas, entries, newgenre, items);
        return;
    }
    ScanChartEntries(out, entries, genre, items);
}

void Game::ScanChartEntries(std::vector<std::unique_ptr<BoxData>>& out, const std::vector<fs::directory_entry>& entries, const GenreData* genre, std::vector<ChartScanItem>& items) {
    for (const auto& entry : entries) {
        std::error_code ec;
        const auto extension = ToLower(PathToU8(entry.path().extension()));
        if ((extension == ".tja" || extension == ".osu") && !entry.is_directory(ec)) {     // 名前が .tja で終わるフォルダは譜面ではない
            ChartScanItem item;
            auto ownedChart = std::make_unique<ChartData>();
            item.Chart = ownedChart.get();
            item.Chart->ChartPath = entry.path();
            item.FolderGenre = genre != nullptr ? genre->Name : std::string();
            // directory_entry は列挙時の属性をキャッシュしているので追加のファイルアクセスは発生しない
            item.Size = entry.file_size(ec);
            item.WriteTime = entry.last_write_time(ec).time_since_epoch().count();
            auto box = std::make_unique<BoxData>(item.Chart);
            ownedChart.release();
            if (genre != nullptr) {
                box->SetBoxColor(*genre);
            }
            out.push_back(std::move(box));
            items.push_back(item);
        }
        if (entry.is_directory(ec)) {
            ScanChartDirectory(out, entry.path(), genre, items);
        }
    }
}

fs::path Game::ResolveSongDirectory(const std::string& dir) {
    const fs::path path = U8ToPath(dir);
    fs::path resolved = (path.is_absolute() ? path : GetExecutablePath() / path).lexically_normal();
    if (!resolved.has_filename() && resolved.has_relative_path()) {
        resolved = resolved.parent_path();      // 末尾の区切り文字を取る ("Songs\" と "Songs" を同じにする)
    }
    return resolved;
}

std::string Game::ToRelativeSongDirectory(const fs::path& absolute) {
    std::error_code ec;
    const fs::path rel = fs::relative(absolute, GetExecutablePath(), ec);
    if (ec || rel.empty() || rel.is_absolute()) { return {}; }
    const std::string str = PathToU8(rel);
    return str == "." ? std::string(".") : str;
}

std::string Game::CatalogBoxKey(const BoxData* box) {
    if (!box) { return {}; }
    return box->IsGenre() ? "g:" + box->GetGenre()->FilePath : "c:" + catalog::Key(box->GetChart()->ChartPath);
}

// 譜面フォルダを調べて一覧を作る。ワーカースレッドからも呼ぶので、Game の状態には触らない
// (done / total: 読み直しの必要な譜面のうち、読み終えた数と全体の数)
Game::CatalogBuild Game::BuildCatalog(const std::vector<std::string>& dir, std::atomic<size_t>* done, std::atomic<size_t>* total) {
    CatalogBuild out;
    std::vector<ChartScanItem> items;
    for (const auto& d : dir) {
        const fs::path dirpath = ResolveSongDirectory(d);
        std::error_code ec;
        if (!fs::is_directory(dirpath, ec)) { continue; }
        ScanChartDirectory(out.Boxes, dirpath, nullptr, items);
    }
    for (const auto& item : items) { out.Baseline.Entries[catalog::Key(item.Chart->ChartPath)] = { item.Size, item.WriteTime }; }

    // キャッシュ読み込み
    const fs::path cachepath = GetExecutablePath() / "chartcache.bin";
    json cache;
    {
        std::ifstream ifs(cachepath, std::ios::binary);
        if (ifs.is_open()) {
            std::vector<uint8_t> buf((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            cache = json::from_msgpack(buf, true, false);
        }
        if (!cache.is_object() || cache.value("version", 0) != ChartCacheVersion || !cache.contains("charts") || !cache["charts"].is_object()) {
            cache = { { "version", ChartCacheVersion }, { "charts", json::object() } };
        }
    }
    const json& cached = cache["charts"];

    // State: 0 = キャッシュ利用, 1 = パース成功, 2 = パース失敗
    std::vector<std::string> keys(items.size());
    std::vector<char> state(items.size(), 0);
    std::vector<uint64_t> hashes(items.size(), 0);      // 譜面の中身 (移した譜面を見分ける)
    std::vector<std::string> reasons(items.size());     // 読めなかった理由
    std::vector<size_t> needparse;
    for (size_t i = 0; i < items.size(); ++i) {
        keys[i] = PathToU8(items[i].Chart->ChartPath);
        auto it = cached.find(keys[i]);
        if (it != cached.end() && it->is_object()
            && it->value("size", (uintmax_t)0) == items[i].Size
            && it->value("time", (int64_t)0) == items[i].WriteTime
            && it->contains("data") && items[i].Chart->FromCache((*it)["data"])) {
            hashes[i] = it->value("hash", (uint64_t)0);
            continue;
        }
        needparse.push_back(i);
    }

    if (total) { *total = needparse.size(); }

    // 並列アルゴリズムの中から例外を投げると terminate するので、ワーカーの中で受け止める。
    // 1 つの譜面の読み込みで例外が出ても一覧全体を止めず、その譜面だけ読み込み失敗として扱う (次回も読み直す)
#ifndef __ANDROID__
    std::for_each(std::execution::par, needparse.begin(), needparse.end(), [&](size_t i) {
#else
    std::for_each(needparse.begin(), needparse.end(), [&](size_t i) {      // NDK の libc++ には並列アルゴリズムが無い
#endif
        ChartData* chart = items[i].Chart;
        const fs::path path = chart->ChartPath;
        try {
            *chart = ChartData();
            if (chart->Load(path)) {
                if (TextLines text; text.Load(path)) { hashes[i] = replay::Hash(text.data); }
                state[i] = 1;
                if (done) { ++*done; }
                return;
            }
            reasons[i] = chart->LoadError.empty() ? std::string("読めない形式です") : chart->LoadError;
        }
        catch (const std::exception& e) { reasons[i] = DescribeException(e); }
        catch (...) { reasons[i] = "不明なエラー"; }
        *chart = ChartData();
        chart->ChartPath = path;
        state[i] = 2;
        if (done) { ++*done; }
        });
    for (auto& item : items) {
        item.Chart->FolderGenre = item.FolderGenre;
    }

    // 場所や名前の変わった譜面に、記録・お気に入り・最近遊んだ日時を付け替える
    {
        auto& charts = out.Charts;
        auto& vanished = out.Vanished;
        charts.reserve(items.size());
        for (size_t i = 0; i < items.size(); ++i) { charts.push_back({ FavoriteKey(items[i].Chart->ChartPath), hashes[i] }); }
        const std::unordered_set<std::string> now(keys.begin(), keys.end());
        for (const auto& [key, entry] : cached.items()) {
            if (!now.contains(key) && entry.is_object()) { vanished.push_back({ FavoriteKey(U8ToPath(key)), entry.value("hash", (uint64_t)0) }); }
        }
    }

    // 今回見つかった譜面だけでキャッシュを作り直す (削除された譜面のエントリは消える)
    if (!needparse.empty() || cached.size() != items.size()) {
        json newcharts = json::object();
        for (size_t i = 0; i < items.size(); ++i) {
            if (state[i] == 0) {
                newcharts[keys[i]] = cached.at(keys[i]);
            }
            else if (state[i] == 1) {
                newcharts[keys[i]] = { { "size", items[i].Size }, { "time", items[i].WriteTime }, { "hash", hashes[i] }, { "data", items[i].Chart->ToCache() } };
            }
            // 読み込みに失敗した譜面はキャッシュせず、次回も読み直す
        }
        cache["charts"] = std::move(newcharts);
        // 書いている途中で落ちても壊れたファイルを残さないよう、別の名前で書いてから置き換える (キャッシュなので .bak は作らない)
        const std::vector<uint8_t> buf = json::to_msgpack(cache);
        safefile::Write(cachepath, std::string_view(reinterpret_cast<const char*>(buf.data()), buf.size()), false);
    }

    // 読めなかった譜面は一覧に出さない (選んでも演奏できないため)。理由は ApplyCatalog で知らせる
    std::unordered_set<const ChartData*> broken;
    for (size_t i = 0; i < items.size(); ++i) {
        if (state[i] != 2) { continue; }
        out.Failed.push_back({ FavoriteKey(items[i].Chart->ChartPath), reasons[i] });
        broken.insert(items[i].Chart);
    }
    if (!broken.empty()) {
        auto drop = [&](auto& boxes, auto&& self) -> void {
            std::erase_if(boxes, [&](const auto& box) { return !box->IsGenre() && broken.contains(box->GetChart()); });
            for (auto& box : boxes) { if (box->IsGenre()) { self(box->GetGenre()->Datas, self); } }
        };
        drop(out.Boxes, drop);
    }
    return out;
}

// 作った一覧に入れ替える (メインスレッド)。開いていたジャンルと選んでいた譜面は保つ
void Game::ApplyCatalog(CatalogBuild&& build) {
    const auto selected = BoxDataIndex < BoxDatas.size() ? CatalogBoxKey(BoxDatas[BoxDataIndex]) : std::string();
    std::unordered_set<std::string> open;
    auto remember = [&](const auto& boxes, auto&& self) -> void {
        for (const auto& box : boxes) { if (box->IsGenre()) { const auto* g = box->GetGenre(); if (g->IsOpen) { open.insert(g->FilePath); } self(g->Datas, self); } }
    };
    remember(TempBoxDatas, remember);
    ResetDemoSong();
    DemoSongPlayBlank.Reset();
    BoxDatas.clear();
    TempBoxDatas = std::move(build.Boxes);
    ++ChartWatchGeneration;
    ChartWatchBaseline = std::move(build.Baseline);
    ChartWatchCandidate.reset();
    ChartReloadPending = false;

    // 場所や名前の変わった譜面に、記録・お気に入り・最近遊んだ日時を付け替える
    RelinkMovedCharts(build.Charts, build.Vanished);

    // 読めなかった譜面は、理由を付けて知らせる (操作は止めない。詳しい内容は problems.txt に残す)
    if (!build.Failed.empty()) {
        std::vector<std::string> details;
        for (const auto& [chart, reason] : build.Failed) { details.push_back(chart + ": " + reason); }
        const std::string first = PathToU8(U8ToPath(build.Failed.front().first).filename());
        ReportProblem(build.Failed.size() == 1 ? "読み込めない譜面があります: " + first
            : "読み込めない譜面が " + std::to_string(build.Failed.size()) + " 個あります: " + first + " ほか", details);
    }

    auto restore = [&](auto& boxes, auto&& self) -> void {
        for (auto& box : boxes) { if (box->IsGenre()) { auto* g = box->GetGenre(); g->IsOpen = open.contains(g->FilePath); self(g->Datas, self); } }
    };
    restore(TempBoxDatas, restore);
    BoxDatasUpdate();
    BoxDataIndex = BoxDatas.empty() ? 0 : std::clamp<int>(BoxDataIndex, 0, (int)BoxDatas.size() - 1);
    const auto found = std::ranges::find_if(BoxDatas, [&](const auto* box) { return CatalogBoxKey(box) == selected; });
    if (found != BoxDatas.end()) { BoxDataIndex = (int)(found - BoxDatas.begin()); }
    else { IsCourseSelect = false; }
    if (IsCourseSelect && !BoxDatas.empty() && !BoxDatas[BoxDataIndex]->IsGenre() &&
        (CourseIndex >= (size_t)CourseType::Count || !BoxDatas[BoxDataIndex]->GetChart()->Courses[CourseIndex].IsPlayable)) { IsCourseSelect = false; }
}

// 画面を止めずに読み直す (今の一覧を使い続け、読み終わったら入れ替わる)。
// 読んでいる途中に頼まれた時は、途中の変更を見落とさないよう、それが終わってからもう一度読む
void Game::ReloadCharts(std::string applied) {
    if (CatalogTask.valid()) {
        CatalogAgain = true;
        CatalogAgainApplied = std::move(applied);
        return;
    }
    EnumChartAsync(Config.SongDirectories, std::move(applied));
}

// 裏で読み直す。終わったら CatalogPoll が、選曲などの安全な画面で入れ替える
void Game::EnumChartAsync(const std::vector<std::string>& dir, std::string applied) {
    if (CatalogTask.valid()) { return; }
    CatalogDone = 0;
    CatalogTotal = 0;
    CatalogApplied = std::move(applied);
    try { CatalogTask = std::async(std::launch::async, [dir, this] { return BuildCatalog(dir, &CatalogDone, &CatalogTotal); }); }
    catch (const std::exception&) { ApplyCatalog(BuildCatalog(dir, nullptr, nullptr)); }       // スレッドを作れない時はその場で読む
}

bool Game::CatalogReady() const {
    return CatalogTask.valid() && CatalogTask.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

// 裏で読んでいる一覧を、終わるのを待って反映する
void Game::CatalogFinish() {
    if (!CatalogTask.valid()) { return; }
    CatalogBuild build;
    bool ok = true;
    try { build = CatalogTask.get(); }
    catch (const std::exception& e) { ok = false; ReportProblem(std::string("曲の一覧を読み込めませんでした: ") + DescribeException(e), {}); }
    if (ok) { ApplyCatalog(std::move(build)); }
    if (CatalogAgain) {
        CatalogAgain = false;
        EnumChartAsync(Config.SongDirectories, std::move(CatalogAgainApplied));
        return;
    }
    if (ok && !CatalogApplied.empty()) { ShowSelectMessage(CatalogApplied); }
}

// 裏の読み込みを、頼まれた分も含めて全部待つ (キャッシュを消す前など)
void Game::CatalogFinishAll() {
    while (CatalogTask.valid()) { CatalogFinish(); }
}

// 今の一覧に、その画面 (選曲 / 段位道場) で遊べる譜面があるか
bool Game::CatalogHasCharts(bool dan) const {
    return std::ranges::any_of(TempBoxDatas, [&](const auto& box) { return box->IsGenre() ? GenreHasCharts(*box->GetGenre(), dan) : box->GetChart()->IsDan == dan; });
}

// 選曲・段位道場へ入る時に呼ぶ: 出せる譜面がまだ無い (起動直後など) 時だけ、読み終わるのを待つ。
// あれば今の一覧のまま進み、読み終わった時に CatalogPoll が入れ替える
void Game::CatalogNeed(bool dan) {
    while (CatalogTask.valid() && !CatalogHasCharts(dan)) { CatalogFinish(); }
}

// 読み終わっていれば、一覧を入れ替えても困らない画面で反映する
void Game::CatalogPoll() {
    if (!CatalogReady() || NowScene != MemScene || Fade.PendingScene) { return; }
    const bool select = NowScene == Scene::SongSelect || NowScene == Scene::DanSelect;
    if (!(select || NowScene == Scene::Title || NowScene == Scene::ModeSelect) || (select && (FilterUI.Open || Replay.Open))) { return; }
    CatalogFinish();
}

// 選曲・段位道場へ入る前に呼ぶ: 一覧がまだなら false (画面は暗いまま待つ)
bool Game::CatalogReadyFor(Scene scene) {
    if (!CatalogTask.valid() || (scene != Scene::SongSelect && scene != Scene::DanSelect)) { return true; }
    if (CatalogHasCharts(scene == Scene::DanSelect)) { return true; }      // 読み直しの間は、今の一覧で選曲へ入る
    if (!CatalogReady()) { return false; }
    CatalogFinish();
    return true;
}

void Game::ChartWatchUpdate() {
    const bool safe = NowScene == Scene::SongSelect || NowScene == Scene::DanSelect || NowScene == Scene::Title || NowScene == Scene::ModeSelect;
    if (!safe) { return; }
    if (ChartWatchTask.valid() && ChartWatchTask.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto snapshot = ChartWatchTask.get();
            if (ChartWatchTaskGeneration == ChartWatchGeneration && snapshot.Complete) {
                if (snapshot.Entries == ChartWatchBaseline.Entries) { ChartWatchCandidate.reset(); }
                else if (ChartWatchCandidate && ChartWatchCandidate->Entries == snapshot.Entries) { ChartReloadPending = true; }
                else { ChartWatchCandidate = std::move(snapshot); }
            }
        } catch (const std::exception&) { /* 一時的な読み込み失敗は次回の走査で再試行する */ }
    }
    if (CatalogTask.valid()) { return; }        // 読み直している間は、次の変更を探さない
    if (ChartReloadPending && !FilterUI.Open) {
        ChartReloadPending = false;
        ChartWatchCandidate.reset();
        EnumChartAsync(Config.SongDirectories, "譜面の変更を反映しました");
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (ChartWatchTask.valid() || now - ChartWatchLast < std::chrono::milliseconds(750)) { return; }
    ChartWatchLast = now;
    try {
        std::vector<fs::path> roots;
        for (const auto& directory : Config.SongDirectories) { roots.push_back(ResolveSongDirectory(directory)); }
        ChartWatchTaskGeneration = ChartWatchGeneration;
        ChartWatchTask = std::async(std::launch::async, [roots = std::move(roots)] { return catalog::Scan(roots); });
    }
    catch (const std::exception&) { /* スレッドを作れない時も選曲を続け、次の周期に再試行する */ }
}

bool Game::SkinReloadSafe() const {
    return !Skin.IsLoading && NowScene == MemScene && !FilterUI.Open &&
        (NowScene == Scene::Title || NowScene == Scene::ModeSelect || NowScene == Scene::SongSelect || NowScene == Scene::DanSelect ||
            (NowScene == Scene::ConfigMenu && !ConfigUI.Editing && !ConfigUI.Capturing && !ConfigUI.RecommendOpen
#ifndef __ANDROID__
                && !ConfigUI.Picker
#endif
            ));
}

void Game::ReloadSkinAtSafePoint() {
    if (!SkinReloadSafe()) { return; }
    const std::string selected=Config.SkinName;
    Skin.Init(Skin.Root);
    if (std::ranges::find(Skin.Infos,selected,&_Skin::SkinInfo::Name)==Skin.Infos.end()) {
        Config.SkinName="Default";
        Config.Write(); // 削除された名前を次回起動に持ち越さない
    }
    if (!Skin.TryLoad(Config.SkinName,nullptr,Config.SkinName==selected)) { return; } // 新たな欠落・破損では現行を保持。Defaultへの退避は起動時と同じ読み方。
    FinishSkinReload();
    if (NowScene==Scene::ConfigMenu && ConfigUI.SkinOnEnter==selected) { ConfigUI.SkinOnEnter=Config.SkinName; }
    if (Config.SkinName!=selected) { ShowConfigMessage("指定スキンがなくなったためDefaultへ戻しました"); ShowSelectMessage("指定スキンがなくなったためDefaultへ戻しました"); }
}

void Game::FinishSkinReload() {
    ConfigSmall.Delete(); ConfigSmallSource=-2; ConfigSmallSourceSize=0;
    EditorFontData.Delete(); EditorFontSize=0; EditorPanelFontData.Delete(); EditorPanelFontSize=0;
    EditorNoteWidthFractions.clear();
    EditorNoteBoundsHandle = nullptr; EditorNoteBoundsPath.clear();
    ClearStrlenCache();
    SkinVoice={};
    PlayerCharAnim={};
    Skin.Base->Title.SE.Don.SetVolume(Config.SEVolume); Skin.Base->Title.SE.Ka.SetVolume(Config.SEVolume);
    Skin.Base->ModeSelect.SE.Don.SetVolume(Config.SEVolume); Skin.Base->ModeSelect.SE.Ka.SetVolume(Config.SEVolume);
    Skin.Base->SongSelect.SE.Don.SetVolume(Config.SEVolume); Skin.Base->SongSelect.SE.Ka.SetVolume(Config.SEVolume);
    Skin.Base->DanSelect.SE.Don.SetVolume(Config.SEVolume); Skin.Base->DanSelect.SE.Ka.SetVolume(Config.SEVolume);
}

void Game::SkinWatchUpdate() {
    if (!SkinReloadSafe()) { return; }
    if (SkinWatchTask.valid() && SkinWatchTask.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto snapshot=SkinWatchTask.get();
            if (SkinWatchRoot==Skin.Root) {
                const bool changed = SkinWatch.Accept(std::move(snapshot));
                // 初回の走査より前に指定スキンが消えていた場合も退避する。
                const auto selected = std::ranges::find(Skin.Infos, Config.SkinName, &_Skin::SkinInfo::Name);
                std::error_code ec;
                const bool exists = selected != Skin.Infos.end() && fs::is_regular_file(GetExecutablePath()/U8ToPath(selected->Path), ec);
                const bool removed = selected==Skin.Infos.end() ? Config.SkinName!="Default" :
                    !exists && (!ec || ec==std::errc::no_such_file_or_directory || ec==std::errc::not_a_directory);
                if (changed || removed) { ReloadSkinAtSafePoint(); }
            }
        } catch (const std::exception&) { SkinWatch.Candidate.reset(); }
    }
    const auto now=std::chrono::steady_clock::now();
    if (SkinWatchTask.valid() || now-SkinWatchLast<std::chrono::milliseconds(750)) { return; }
    if (SkinWatchRoot!=Skin.Root) { SkinWatch={}; SkinWatchRoot=Skin.Root; }
    SkinWatchLast=now;
    try { SkinWatchTask=std::async(std::launch::async,[root=Skin.Root]{return skincatalog::Scan(root);}); }
    catch (const std::exception&) { /* ワーカーを作れない時は次の間隔で再試行する */ }
}

void Game::ShowSelectMessage(std::string message) {
    SelectMessage = std::move(message);
    SelectMessageUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
}

std::string Game::NormalizeSearchText(std::string_view in) {
    std::string out;
    for (size_t i = 0; i < in.size(); ) {
        const unsigned char c = in[i];
        if (c == 0xE3 && i + 2 < in.size() && (unsigned char)in[i + 1] == 0x80 && (unsigned char)in[i + 2] == 0x80) {
            out += ' ';
            i += 3;
            continue;
        }
        if (c == 0xEF && i + 2 < in.size()) {
            const uint32_t cp = ((c & 0x0Fu) << 12) | (((unsigned char)in[i + 1] & 0x3Fu) << 6) | ((unsigned char)in[i + 2] & 0x3Fu);
            if (cp >= 0xFF01 && cp <= 0xFF5E) {
                out += (char)(cp - 0xFEE0);
                i += 3;
                continue;
            }
        }
        out += (char)c;
        ++i;
    }
    return ToLower(out);
}

std::optional<double> Game::ParseSearchNumber(std::string_view v) {
    double value = 0;
    auto result = fast_float::from_chars(v.data(), v.data() + v.size(), value);
    if (v.empty() || result.ec != std::errc() || result.ptr != v.data() + v.size()) {
        return std::nullopt;
    }
    return value;
}

int Game::ParseSearchCourse(std::string_view v) {
    static const std::pair<std::string_view, CourseType> names[] = {
        { "easy", CourseType::Easy }, { "e", CourseType::Easy }, { "かんたん", CourseType::Easy },
        { "normal", CourseType::Normal }, { "n", CourseType::Normal }, { "ふつう", CourseType::Normal },
        { "hard", CourseType::Hard }, { "h", CourseType::Hard }, { "むずかしい", CourseType::Hard },
        { "oni", CourseType::Oni }, { "o", CourseType::Oni }, { "おに", CourseType::Oni }, { "鬼", CourseType::Oni },
        { "edit", CourseType::Edit }, { "ura", CourseType::Edit }, { "u", CourseType::Edit }, { "裏", CourseType::Edit },
        { "tower", CourseType::Tower }, { "dan", CourseType::Dan }, { "段位", CourseType::Dan },
    };
    for (const auto& [name, course] : names) {
        if (v == name) { return (int)course; }
    }
    if (v.size() == 1 && v[0] >= '0' && v[0] < '0' + (int)CourseType::Count) {
        return v[0] - '0';
    }
    return -1;
}

auto Game::ParseSearch(std::string_view text) -> SearchQuery {
    SearchQuery q;
    const std::string normalized = NormalizeSearchText(text);

    // 空白区切り ("..." で空白を含む語)
    std::vector<std::string> tokens;
    std::string current;
    bool quoted = false;
    for (char ch : normalized) {
        if (ch == '"') { quoted = !quoted; continue; }
        if (ch == ' ' && !quoted) {
            if (!current.empty()) { tokens.push_back(std::move(current)); current.clear(); }
            continue;
        }
        current += ch;
    }
    if (!current.empty()) { tokens.push_back(std::move(current)); }

    for (const std::string& token : tokens) {
        if (token == "fav" || token == "favorite" || token == "★" || token == "お気に入り") {
            q.FavoriteOnly = true;
            continue;
        }
        // キー + 演算子 + 値
        size_t k = 0;
        while (k < token.size() && token[k] >= 'a' && token[k] <= 'z') { ++k; }
        std::string_view key(token.data(), k);
        std::string_view rest = std::string_view(token).substr(k);
        std::string_view op;
        if (rest.starts_with(">=") || rest.starts_with("<=")) { op = rest.substr(0, 2); }
        else if (!rest.empty() && (rest[0] == ':' || rest[0] == '=' || rest[0] == '>' || rest[0] == '<')) { op = rest.substr(0, 1); }
        const std::string_view value = rest.substr(op.size());
        const bool text_op = op == ":" || op == "=";

        bool handled = false;
        if (k > 0 && !op.empty() && !value.empty()) {
            if (text_op && (key == "t" || key == "title")) { q.Title.emplace_back(value); handled = true; }
            else if (text_op && (key == "s" || key == "sub" || key == "subtitle")) { q.Subtitle.emplace_back(value); handled = true; }
            else if (text_op && (key == "g" || key == "genre")) { q.Genre.emplace_back(value); handled = true; }
            else if (text_op && (key == "c" || key == "course" || key == "d" || key == "diff")) {
                q.Course = ParseSearchCourse(value);
                handled = q.Course >= 0;
            }
            else if (text_op && (key == "l" || key == "lv" || key == "level")) {
                if (const auto n = ParseSearchNumber(value)) {
                    q.Level.Active = true;
                    q.Level.Min = q.Level.Max = *n;
                    handled = true;
                }
            }
        }
        if (!handled) {
            q.Words.push_back(token);   // 条件として読めなければ単語として扱う
        }
    }
    return q;
}

bool Game::MatchChart(const ChartData& chart, const SearchQuery& q) const {
    if (q.FavoriteOnly && !IsFavorite(chart)) {
        return false;
    }
    const std::string title = ToLower(chart.Title);
    const std::string subtitle = ToLower(chart.Subtitle);
    const std::string genre = ToLower(chart.Genre) + "\n" + ToLower(chart.FolderGenre);
    auto has = [](const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; };

    if (!q.ExactText.empty() && NormalizeSearchText(chart.Title) != q.ExactText && NormalizeSearchText(chart.Subtitle) != q.ExactText) {
        return false;
    }
    if (!q.GenreFolders.empty() && std::ranges::find(q.GenreFolders, ToLower(chart.FolderGenre)) == q.GenreFolders.end()) {
        return false;
    }
    for (const auto& w : q.Title) { if (!has(title, w)) { return false; } }
    for (const auto& w : q.Subtitle) { if (!has(subtitle, w)) { return false; } }
    for (const auto& w : q.Genre) { if (!has(genre, w)) { return false; } }
    for (const auto& w : q.Words) {
        if (!has(title, w) && !has(subtitle, w) && !has(genre, w)) { return false; }
    }

    if (q.Course >= 0 || q.Level.Active) {
        bool found = false;
        for (int i = 0; i < (int)CourseType::Count && !found; ++i) {
            const CourseData& course = chart.Courses[i];
            if (!course.IsPlayable || (q.Course >= 0 && i != q.Course)) { continue; }
            if (q.Level.Active && !q.Level.Contains((double)course.Level)) { continue; }
            found = true;
        }
        if (!found) { return false; }
    }
    return true;
}

std::string Game::FavoriteKey(const fs::path& chartpath) {
    const fs::path rel = chartpath.lexically_relative(GetExecutablePath());
    const fs::path& key = (!rel.empty() && *rel.begin() != "..") ? rel : chartpath;
    return pathtext::ToU8Generic(key);
}

void Game::LoadFavorites() {
    FavoritesLoaded = true;
    Favorites.clear();
    const json data = safefile::Read(GetExecutablePath() / "favorites.json", [](const std::string& bytes) -> std::optional<json> {
        json value = json::parse(bytes, nullptr, false);
        return value.is_object() ? std::optional<json>(std::move(value)) : std::nullopt;
    }).value_or(json());
    if (data.is_object() && data.contains("charts") && data["charts"].is_array()) {
        for (const auto& item : data["charts"]) {
            if (item.is_string()) { Favorites.insert(item.get<std::string>()); }
        }
    }
}

void Game::SaveFavorites() {
    std::vector<std::string> list(Favorites.begin(), Favorites.end());
    std::ranges::sort(list);
    const json data = { { "version", 1 }, { "charts", list } };
    safefile::Write(GetExecutablePath() / "favorites.json", data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n");
}

bool Game::IsFavorite(const ChartData& chart) const {
    return Favorites.contains(FavoriteKey(chart.ChartPath));
}

void Game::CollectGenreCharts(const GenreData& genre, std::vector<const ChartData*>& out) const {
    for (const auto& data : genre.Datas) {
        if (data->IsGenre()) {
            CollectGenreCharts(*data->GetGenre(), out);
        }
        else if (data->GetChart()->IsDan == IsDanSelect()) {
            out.push_back(data->GetChart());
        }
    }
}

void Game::ToggleFavorite(BoxData* box) {
    if (box == nullptr) {
        return;
    }
    if (!FavoritesLoaded) { LoadFavorites(); }
    std::vector<const ChartData*> charts;
    std::string name;
    if (box->IsGenre()) {
        CollectGenreCharts(*box->GetGenre(), charts);
        name = "ジャンル「" + box->GetGenre()->Name + "」の " + std::to_string(charts.size()) + " 譜面";
    }
    else {
        charts.push_back(box->GetChart());
        name = box->GetChart()->Title;
    }
    if (charts.empty()) {
        ShowSelectMessage("登録できる譜面がありません");
        return;
    }
    const bool all = std::ranges::all_of(charts, [&](const ChartData* c) { return IsFavorite(*c); });
    for (const ChartData* chart : charts) {
        const std::string key = FavoriteKey(chart->ChartPath);
        if (all) { Favorites.erase(key); }
        else { Favorites.insert(key); }
    }
    SaveFavorites();
    ShowSelectMessage(all ? "お気に入りから外しました: " + name : "★ お気に入りに追加しました: " + name);
    // お気に入りのみ表示中に外した場合は一覧から消える
    if (all && Filter.FavoriteOnly) {
        BoxDatasUpdate();
        if (BoxDatas.empty()) {
            Filter.FavoriteOnly = false;
            BoxDatasUpdate();
        }
        BoxDataIndex = BoxDatas.empty() ? 0 : std::clamp<int>(BoxDataIndex, 0, (int)BoxDatas.size() - 1);
    }
}

void Game::ToggleFavoriteSelected() {
    if (!BoxDatas.empty()) {
        ToggleFavorite(BoxDatas[BoxDataIndex]);
    }
}

void Game::ToggleFavoriteOnly() {
    if (!FavoritesLoaded) { LoadFavorites(); }
    Filter.FavoriteOnly = !Filter.FavoriteOnly;
    BoxDatasUpdate();
    if (BoxDatas.empty()) {
        Filter.FavoriteOnly = false;
        BoxDatasUpdate();
        ShowSelectMessage("お気に入りの譜面がありません");
    }
    else {
        ShowSelectMessage(Filter.FavoriteOnly ? "★ お気に入りのみ表示" : "お気に入り以外も表示");
    }
    BoxDataIndex = 0;
}

void Game::BoxDatasUpdate() {
    // TempBoxDatas が空の時に古いポインタが残ると解放済みメモリを参照するため、先にクリアする
    BoxDatas.clear();
    if (TempBoxDatas.empty()) {
        return;
    }
    if (!FavoritesLoaded) { LoadFavorites(); }

    const SearchQuery query = BuildFilterQuery(Filter);
    const bool filtering = !query.Empty();
    const bool flat = filtering || Config.SongSortAll;      // ジャンルの箱を出さない

    auto recursive = [&](const std::vector<std::unique_ptr<BoxData>>& datas, auto& self) -> void {
        if (!flat) {
            // 通常の一覧: ジャンル (開いていれば中身) → このフォルダの譜面
            for (const auto& data : datas) {
                if (!data->IsGenre() || !GenreHasCharts(*data->GetGenre(), IsDanSelect())) { continue; }
                BoxDatas.push_back(data.get());
                if (data->GetGenre()->IsOpen) {
                    self(data->GetGenre()->Datas, self);
                }
            }
        }
        std::vector<BoxData*> charts;
        for (const auto& data : datas) {
            if (data->IsGenre()) {
                if (flat) { self(data->GetGenre()->Datas, self); }
                continue;
            }
            const ChartData& chart = *data->GetChart();
            if (chart.IsDan != IsDanSelect()) { continue; }
            if (filtering && !MatchChart(chart, query)) { continue; }
            (flat ? BoxDatas : charts).push_back(data.get());
        }
        if (!flat) {
            SortCharts(charts);
            BoxDatas.insert(BoxDatas.end(), charts.begin(), charts.end());
        }
        };
    recursive(TempBoxDatas, recursive);
    if (flat) { SortCharts(BoxDatas); }
}

void Game::DrawSearchStatus(const FontData& font) {
    const float resx = (float)Skin.Info.Resolution.X, resy = (float)Skin.Info.Resolution.Y;
    const FontData& sfont = ConfigSmallFont();
    std::string status;
    if (!Filter.Empty()) {
        status = "絞り込み中: " + Filter.Summary() + "  (" + std::to_string(BoxDatas.size()) + "件)";
    }
    if (Config.SongSort != 0 || Config.SongSortAll) {
        status += (status.empty() ? "" : "   ") + std::string("並び: ") + songsort::Name(songsort::FromInt(Config.SongSort)) + (Config.SongSortAll ? " / 全部まとめて" : "");
    }
    if (std::chrono::steady_clock::now() < SelectMessageUntil) {
        status += (status.empty() ? "" : "   ") + SelectMessage;
    }
#ifndef __ANDROID__
    if (ImportTask.valid()) {
        status += (status.empty() ? "" : "   ") + std::string("取り込んでいます… ") + std::to_string(std::min<size_t>(ImportDone, ImportTotal)) + " / " + std::to_string(ImportTotal)
            + (ImportEntries > 0 ? " (" + std::to_string(ImportEntries) + " ファイル)" : std::string());
    }
#endif
    if (CatalogLoading()) {
        // 裏で読み直している間は、今の一覧をそのまま使える
        const size_t done = CatalogDone, total = CatalogTotal;
        status += (status.empty() ? "" : "   ") + std::string("譜面を読み直しています…");
        if (total > 0) { status += " " + std::to_string(std::min(done, total)) + " / " + std::to_string(total); }
    }
    if (!status.empty()) {
        const FontData& f = font.Handle != -1 ? font : sfont;
        UIText(f, 16, 24, FitText(status, f.Handle, resx - 32, false), gfx::Rgb(255, 230, 120));
    }
#ifndef __ANDROID__
    if (!FilterUI.Open) {
        // 画面下の操作方法 (画面幅で折り返し、背景を付けて読みやすくする)
#ifndef __ANDROID__
        const auto lines = WrapText("Space: 絞り込み・並べ替え  F8: 並べ替え  F5: お気に入り  F6: お気に入りのみ表示  F7: 譜面制作で開く  F9: リプレイ", sfont.Handle, resx - 32);
#else
        const auto lines = WrapText("タップ: 選ぶ  選んでいる曲をタップ: 決定  上下にドラッグ: 移動  検索ボタン: 絞り込み", sfont.Handle, resx - 32);
#endif
        const float lh = ConfigLineHeight();
        const float top = resy - 8 - lh * (float)lines.size();
        UIBox({ 0, top - 4, resx, resy }, gfx::Rgb(0, 0, 0), 210);     // 後ろの箱の文字が透けて読みにくくならないよう濃くする
        float y = top + lh * 0.5f;
        for (const auto& line : lines) {
            UIText(sfont, 16, y, line, gfx::Rgb(225, 225, 225));
            y += lh;
        }
    }
#endif
}

void Game::DrawFavoriteMark(const GraphData& box, const FontData& font, float y) {
    const float x = box.Pos.X - box.Size.Width * 0.5f + font.Size;
    UIText(font, x, y, "★", gfx::Rgb(255, 215, 0), 1);
}

std::vector<uint8_t> Game::FileToMem(const fs::path& path) {
    std::vector<std::uint8_t> buffer;
    std::error_code ec;
    if (fs::exists(path, ec)) {
        const auto size = fs::file_size(path, ec);
        if (ec) { return buffer; }
        buffer.resize((size_t)size);
        std::ifstream ifs(path, std::ios::binary);
        ifs.read(reinterpret_cast<char*>(buffer.data()), size);
    }
    return buffer;
}

void Game::MemToFile(const fs::path& path, const std::vector<uint8_t>& datas) {
    std::ofstream ofs(path, std::ios::binary);
    ofs.write(reinterpret_cast<const char*>(datas.data()), datas.size());
}

#ifndef __ANDROID__
void Game::FileImport() {

    std::vector<std::string> DropFiles;

    if (sys::DroppedFileCount() == 0) {
        return;
    }
    DropFiles = sys::TakeDroppedFiles();
    if (ImportTask.valid()) {
        ShowSelectMessage("取り込みの途中です。終わってから、もう一度入れてください");
        return;
    }

    fs::path ImportFolderPath;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    // DxLib 側で別モードで初期化済みの場合 RPC_E_CHANGED_MODE になるが、COM 自体は使える
    const bool NeedUninitialize = SUCCEEDED(hr);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) { return; }
    struct ComScope {
        bool Enabled;
        ~ComScope() { if (Enabled) { CoUninitialize(); } }
    } comScope{ NeedUninitialize };
    const auto releaseCom = [](IUnknown* p) { if (p) { p->Release(); } };

    IFileOpenDialog* pFileOpen = nullptr;
    hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL, IID_PPV_ARGS(&pFileOpen));

    if (SUCCEEDED(hr)) {
        const std::unique_ptr<IFileOpenDialog, decltype(releaseCom)> dialogGuard(pFileOpen, releaseCom);
        DWORD dwOptions;
        if (SUCCEEDED(pFileOpen->GetOptions(&dwOptions))) {
            pFileOpen->SetOptions(dwOptions | FOS_PICKFOLDERS);
        }

        IShellItem* pItem = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(GetExecutablePath().parent_path().wstring().c_str(), NULL, IID_PPV_ARGS(&pItem)))) {
            pFileOpen->SetFolder(pItem);
            pItem->Release();
        }

        if (SUCCEEDED(pFileOpen->Show(NULL))) {
            IShellItem* pItem = nullptr;
            if (SUCCEEDED(pFileOpen->GetResult(&pItem))) {
                const std::unique_ptr<IShellItem, decltype(releaseCom)> itemGuard(pItem, releaseCom);
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszPath))) {
                    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> pathGuard(pszPath, &CoTaskMemFree);
                    ImportFolderPath = pszPath;
                }
            }
        }
    }

    // ダイアログをキャンセルした場合は何もしない (空パスだとカレントディレクトリへ書き込んでしまう)
    if (ImportFolderPath.empty()) {
        return;
    }

    // 正規化できないパス (アクセスできないドライブなど) でも例外で止まらないよう、失敗した時は書いたままの形で使う
    auto canonical = [](const fs::path& path) {
        std::error_code ec;
        fs::path result = fs::weakly_canonical(path, ec);
        return ec ? path.lexically_normal() : result;
    };
    const fs::path ImportRoot = canonical(ImportFolderPath);

    const bool watched = std::ranges::any_of(Config.SongDirectories, [&](const auto& directory) {
        const auto root = canonical(ResolveSongDirectory(directory));
        const auto relative = ImportRoot.lexically_relative(root);
        return !relative.empty() && *relative.begin() != "..";
    });
    ImportStart(std::move(DropFiles), ImportFolderPath, watched ? std::string() : PathToU8(ImportRoot));
}

// コピーと展開は裏で進める (大きい曲パックでも画面を止めない)。終わったら ImportPoll が一覧を読み直す
void Game::ImportStart(std::vector<std::string> files, const fs::path& folder, std::string addRoot, ImportMode mode) {
    ImportAddRoot = std::move(addRoot);
    ImportSources = files;
    ImportFolder = folder;
    ImportCancel = false;
    ImportDone = 0;
    ImportEntries = 0;
    ImportTotal = files.size();
    try {
        ImportTask = std::async(std::launch::async, [files, folder, mode, this] {
            return ImportFiles(files, folder, mode, ImportDone, ImportEntries, ImportCancel);
        });
    }
    catch (const std::exception&) {     // スレッドを作れない時はその場で取り込む
        std::promise<ImportResult> done;
        done.set_value(ImportFiles(files, folder, mode, ImportDone, ImportEntries, ImportCancel));
        ImportTask = done.get_future();
    }
}

// 取り込むファイルを 1 つずつ place(置く場所, 書き込む関数) に渡す。makeDir が空なら、フォルダを作らずに見るだけ
template<class Place>
static void ImportEach(const std::string& file, const fs::path& folder, const std::atomic<bool>& cancel, const Place& place, void (*makeDir)(const fs::path&)) {
    const fs::path path = chartfile::U8ToPath(file);
    if (!catalog::IsArchive(path)) {
        // 取り込み先が元のフォルダの中でも終わるよう、先に全部を並べてからコピーする
        std::vector<std::pair<fs::path, fs::path>> copies;
        std::vector<fs::path> dirs;
        if (fs::is_directory(path)) {
            const fs::path root = folder / path.filename();
            dirs.push_back(root);
            for (const auto& item : fs::recursive_directory_iterator(path)) {
                const fs::path dest = root / item.path().lexically_relative(path);
                if (item.is_directory()) { dirs.push_back(dest); }
                else if (item.is_regular_file()) { copies.push_back({ item.path(), dest }); }
            }
        }
        else { copies.push_back({ path, folder / path.filename() }); }
        if (makeDir) { for (const auto& dir : dirs) { makeDir(dir); } }
        for (const auto& [from, dest] : copies) {
            if (cancel) { return; }
            std::error_code ec;
            if (fs::equivalent(from, dest, ec)) { continue; }     // 同じ場所へ入れた
            place(dest, [&from](const fs::path& to) { fs::copy_file(from, to, fs::copy_options::overwrite_existing); });
        }
        return;
    }

    const fs::path archiveFolder = catalog::Extension(path) == ".osz" ? folder / path.stem() : folder;
    if (makeDir) { makeDir(archiveFolder); }
    const fs::path archiveRoot = fs::weakly_canonical(archiveFolder);
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) { throw std::runtime_error("ファイルを開けません"); }
    cppunzip::IStreamFile istream(ifs);
    cppunzip::UnZipper unzip(istream);

    for (auto&& entry : unzip.listFiles()) {
        if (cancel) { return; }
        std::string name = entry.fileName();
        if (name.empty()) { continue; }
        if (name.back() == '/') { name.pop_back(); }

        // zip の中の名前は UTF-8 とは限らない (日本語の Windows で作った zip は Shift_JIS が多い)。
        // UTF-8 として読めればそのまま、読めなければ Shift_JIS として読む (U8ToPath)
        // "../" などでインポート先の外へ書き込むエントリ (Zip Slip) を拒否する
        const fs::path dest = fs::weakly_canonical(archiveFolder / chartfile::U8ToPath(name));
        auto [rootEnd, destIt] = std::mismatch(archiveRoot.begin(), archiveRoot.end(), dest.begin(), dest.end());
        if (rootEnd != archiveRoot.end()) { continue; }

        if (entry.isDir()) {
            if (makeDir) { makeDir(dest); }
            continue;
        }
        if (makeDir) { makeDir(dest.parent_path()); }
        place(dest, [&entry](const fs::path& to) {
            const std::vector<uint8_t> bytes = entry.readContent();
            std::ofstream ofs(to, std::ios::binary);
            ofs.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
            ofs.close();
            if (!ofs) { throw std::runtime_error("書き込めません: " + chartfile::PathToU8(to.stem())); }
        });
    }
}

// 落とされたファイル・フォルダ・zip / osz を、選んだフォルダへコピー・展開する (ワーカースレッド。Game の状態には触らない)
Game::ImportResult Game::ImportFiles(const std::vector<std::string>& files, const fs::path& folder, ImportMode mode,
    std::atomic<size_t>& done, std::atomic<size_t>& entries, const std::atomic<bool>& cancel) {
    ImportResult result;
    if (mode == ImportMode::Check) {
        // 先に、同じ名前のファイルがあるかだけを見る。無ければそのまま取り込む
        for (const auto& file : files) {
            if (cancel) { break; }
            try {
                ImportEach(file, folder, cancel, [&](const fs::path& dest, const auto&) {
                    std::error_code ec;
                    if (!fs::exists(dest, ec)) { return; }
                    if (result.Conflicts++ == 0) { result.FirstConflict = PathToU8(dest.filename()); }
                }, nullptr);
            }
            catch (...) {}      // 読めないものは、下で取り込む時に理由を残す
        }
        if (result.Conflicts > 0 || cancel) { return result; }
    }
    for (const auto& file : files) {
        if (cancel) { break; }
        try {
            // 別の名前で書いてから置き換える。途中で終わっても、書きかけの譜面や音源は残らない
            ImportEach(file, folder, cancel, [&](const fs::path& dest, const auto& write) {
                std::error_code ec;
                if (mode == ImportMode::KeepExisting && fs::exists(dest, ec)) { return; }
                fs::path temp = dest;
                temp += ".fasimport";
                try {
                    write(temp);
                    fs::rename(temp, dest);
                }
                catch (...) {
                    fs::remove(temp, ec);
                    throw;
                }
                ++entries;
            }, [](const fs::path& dir) { fs::create_directories(dir); });
            if (!cancel) { ++result.Imported; }
        }
        catch (const std::exception& e) {
            result.Failed.push_back({ file, DescribeException(e) });
        }
        catch (...) {
            result.Failed.push_back({ file, "不明なエラー" });
        }
        ++done;
    }
    return result;
}

// 裏の取り込みが終わっていれば、結果を知らせて一覧を読み直す (メインスレッド)
void Game::ImportPoll() {
    if (NowScene == Scene::Playing) { return; }     // 演奏が終わってから聞く・読み直す
    if (!ImportTask.valid() || ImportTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { return; }
    ImportResult result;
    try { result = ImportTask.get(); }
    catch (const std::exception& e) { result.Failed.push_back({ "", DescribeException(e) }); }
    if (result.Conflicts > 0) {
        const int answer = Script.Active ? Script.ImportAnswer : MessageBoxU8(sys::NativeWindow(),
            "同じ名前のファイルが、もう " + std::to_string(result.Conflicts) + " 個あります。\n(" + result.FirstConflict + (result.Conflicts > 1 ? " ほか)" : ")")
            + "\n\n上書きしますか？\n\nはい: 上書きする\nいいえ: 今あるものを残して、無いものだけ取り込む\nキャンセル: 取り込まない",
            "取り込み", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (answer != IDYES && answer != IDNO) { ImportAddRoot.clear(); return; }
        ImportStart(std::move(ImportSources), fs::path(ImportFolder), std::move(ImportAddRoot), answer == IDYES ? ImportMode::Overwrite : ImportMode::KeepExisting);
        return;
    }
    if (!result.Failed.empty()) {
        std::vector<std::string> details;
        for (const auto& [file, reason] : result.Failed) { details.push_back(file + ": " + reason); }
        const std::string first = PathToU8(U8ToPath(result.Failed.front().first).filename());
        ReportProblem(result.Failed.size() == 1 ? "取り込めないファイルがあります: " + first
            : "取り込めないファイルが " + std::to_string(result.Failed.size()) + " 個あります: " + first + " ほか", details);
    }
    if (result.Imported == 0) { return; }
    if (!ImportAddRoot.empty() && std::ranges::find(Config.SongDirectories, ImportAddRoot) == Config.SongDirectories.end()) {
        Config.SongDirectories.push_back(ImportAddRoot);
        Config.Write();
    }
    ImportAddRoot.clear();
    ReloadCharts("取り込んだ譜面を一覧に入れました");
}

std::wstring Game::QuoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring out = L"\"";
    for (auto it = arg.begin(); ; ++it) {
        size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
        }
        else {
            out.append(backslashes, L'\\');
        }
        out.push_back(*it);
    }
    out.push_back(L'"');
    return out;
}

bool Game::RunProcess(const std::vector<std::wstring>& args, const fs::path& workdir, const char* status) {
    std::wstring cmdline;
    for (const auto& arg : args) {
        if (!cmdline.empty()) { cmdline += L' '; }
        cmdline += QuoteArg(arg);
    }

    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    // 進捗が見えるよう yt-dlp 用のコンソールを開く
    if (!CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, workdir.c_str(), &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);

    while (WaitForSingleObject(pi.hProcess, 16) == WAIT_TIMEOUT) {
        if (!sys::PumpEvents()) {
            TerminateProcess(pi.hProcess, 1);
            EndFlag = true;
            break;
        }
        gfx::Clear();
        txt::Draw(txt::DefaultFont(), (float)(16), (float)(16), status, gfx::Rgb(255, 255, 255));
        gfx::Present();
    }

    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return code == 0;
}

const char* Game::ToolName(ToolKind kind) { return kind == ToolKind::Ffmpeg ? "ffmpeg" : "yt-dlp"; }

fs::path Game::FindTool(ToolKind kind) {
    if (kind == ToolKind::Ffmpeg) { return rec::FindFfmpeg(GetExecutablePath()); }
    std::error_code ec;
    const fs::path local = GetExecutablePath() / "yt-dlp.exe";
    if (fs::is_regular_file(local, ec)) { return local; }
    wchar_t buf[MAX_PATH]{};
    if (SearchPathW(nullptr, L"yt-dlp.exe", nullptr, MAX_PATH, buf, nullptr) > 0) { return fs::path(buf); }
    return {};
}

bool Game::ConfirmToolInstall(ToolKind kind, const char* reason) {
    std::string text = std::string(reason) + "\n\n";
    if (kind == ToolKind::Ffmpeg) {
        text += "ffmpeg を配布元からダウンロードして、ゲームのフォルダに置きます (約 200MB)。\n"
            "・配布元: BtbN/FFmpeg-Builds (FFmpeg 公式サイトが案内している Windows 版)\n"
            "・ライセンス: GPL v3 (ライセンス文は licenses フォルダに保存します)\n"
            "・ゲームには同梱していません。ゲームは別のプログラムとして起動するだけです。\n";
    }
    else {
        text += "yt-dlp を配布元からダウンロードして、ゲームのフォルダに置きます (約 20MB)。\n"
            "・配布元: github.com/yt-dlp/yt-dlp (公式のリリース)\n"
            "・ライセンス: Unlicense\n"
            "・ダウンロードする動画・音源の利用は、各サイトの規約と著作権に従ってください。\n";
    }
    text += "\nダウンロードしたファイルは配布元が公開している SHA-256 と照合します。導入しますか?";
    return MessageBoxU8(sys::NativeWindow(), text, "外部ツールの導入", MB_YESNO | MB_ICONQUESTION) == IDYES;
}

bool Game::InstallTool(ToolKind kind) {
    tools::Installer job;
    const fs::path exedir = GetExecutablePath();
    job.Start([kind, exedir](tools::Progress& p, std::string& e) {
        return kind == ToolKind::Ffmpeg ? tools::InstallFfmpeg(exedir, p, e) : tools::InstallYtDlp(exedir, p, e);
        }, std::string(ToolName(kind)) + " を導入しました");
    while (job.Busy()) {
        if (!sys::PumpEvents()) { job.Cancel(); EndFlag = true; break; }
        if (sys::KeyDown(sys::Key::Escape)) { job.Cancel(); }
        gfx::Clear();
        txt::Draw(txt::DefaultFont(), (float)(16), (float)(16), (std::string(ToolName(kind)) + ": " + job.State().Describe()).c_str(), gfx::Rgb(255, 255, 255));
        txt::Draw(txt::DefaultFont(), (float)(16), (float)(48), "Esc: 中止", gfx::Rgb(200, 200, 200));
        gfx::Present();
    }
    job.Join();
    const bool ok = job.State().State == tools::Progress::Phase::Done;
    if (!EndFlag) {
        MessageBoxU8(sys::NativeWindow(), job.State().Text(), ToolName(kind), ok ? MB_ICONINFORMATION : MB_ICONERROR);
    }
    Input::GetInstance().ResyncKeys();
    return ok;
}

bool Game::EnsureTool(ToolKind kind, const char* reason) {
    if (!FindTool(kind).empty()) { return true; }
    return ConfirmToolInstall(kind, reason) && InstallTool(kind) && !FindTool(kind).empty();
}

void Game::MediaDownload(const std::string& link, const fs::path& path, const char* confirm, const char* failed, const wchar_t* ext, const std::vector<std::wstring>& options) {
    std::error_code fec;
    if (link.empty() || fs::exists(path, fec)) {
        return;
    }
    if (MessageBoxU8(nullptr, confirm, "", MB_YESNO) != IDYES) {
        return;
    }
    // URL 以外 (オプションとして解釈される "-" 始まりなど) は受け付けない
    if (!link.starts_with("https://") && !link.starts_with("http://")) {
        MessageBoxU8(nullptr, "リンクは http:// または https:// で始まる必要があります", "エラー", MB_ICONERROR);
        return;
    }

    std::error_code ec;
    const fs::path workdir = GetExecutablePath() / "download";
    fs::create_directories(workdir, ec);
    const fs::path output = workdir / (std::wstring(L"media.") + ext);
    fs::remove(output, ec);

    // ゲームのフォルダの yt-dlp.exe を優先し、無ければ PATH から探す。どちらにも無ければ導入を提案する
    // (音源の変換・動画の再エンコードには ffmpeg も使う)
    if (!EnsureTool(ToolKind::YtDlp, "ダウンロードには yt-dlp が必要です。") || !EnsureTool(ToolKind::Ffmpeg, "音源・動画の変換には ffmpeg が必要です。")) {
        return;
    }
    const std::wstring exe = FindTool(ToolKind::YtDlp).wstring();

    // 自己更新は pip / winget 版では失敗するため、失敗してもダウンロードは続行する
    RunProcess({ exe, L"-U" }, workdir, "yt-dlp を更新しています...");
    if (EndFlag) { return; }

    std::vector<std::wstring> args{ exe };
    args.insert(args.end(), { L"--ffmpeg-location", FindTool(ToolKind::Ffmpeg).parent_path().wstring() });
    args.insert(args.end(), options.begin(), options.end());
    args.insert(args.end(), { L"-o", (workdir / L"media.%(ext)s").wstring(), L"--", StrToWStr(link) });

    if (!RunProcess(args, workdir, "ダウンロードしています...") || !fs::exists(output, ec)) {
        if (!EndFlag) {
            MessageBoxU8(nullptr, failed, "エラー", MB_ICONERROR);
        }
        return;
    }

    fs::rename(output, path, ec);
    if (ec) {
        // 別ドライブへの移動は rename できないためコピーで代替する
        fs::copy_file(output, path, fs::copy_options::overwrite_existing, ec);
        fs::remove(output, ec);
    }
}

#endif
#ifdef __ANDROID__
bool Game::AndroidDownloadMedia(const std::string& link, const fs::path& path, bool audio) {
    if (!link.starts_with("https://") && !link.starts_with("http://")) { ShowToast("リンクは http:// または https:// で始まる必要があります"); return false; }
    const fs::path workdir = GetExecutablePath() / "download";
    std::error_code ec;
    fs::create_directories(workdir, ec);
    struct Task { std::atomic_bool Done = false; std::string Result, Error; };
    auto task = std::make_shared<Task>();
    std::thread([task, link, workdir, audio] {
        struct Completion { std::shared_ptr<Task> State; ~Completion(){State->Done=true;} } completion{task};
        try {
        const ANativeActivity* activity = GetNativeActivity();
        JNIEnv* env = nullptr;
        if (!activity || !activity->vm || activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) { task->Error = "JNI"; return; }
        struct Attachment {
            JavaVM* Vm; JNIEnv* Env;
            ~Attachment(){if(Env->ExceptionCheck())Env->ExceptionClear();Vm->DetachCurrentThread();}
        } attachment{activity->vm,env};
        const auto readString=[&](jstring value,std::string& out){
            if(!value||env->ExceptionCheck())return;
            const char* chars=env->GetStringUTFChars(value,nullptr);
            if(!chars)return;
            struct UtfChars { JNIEnv* Env; jstring Value; const char* Chars; ~UtfChars(){Env->ReleaseStringUTFChars(Value,Chars);} } release{env,value,chars};
            out=chars;
        };
        jclass cls = env->GetObjectClass(activity->clazz);
        if(!cls||env->ExceptionCheck())return;
        jmethodID method = env->GetMethodID(cls, "DownloadMedia", "(Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/String;");
        if (method != nullptr && !env->ExceptionCheck()) {
            jstring jurl = env->NewStringUTF(link.c_str());
            if(!jurl||env->ExceptionCheck())return;
            jstring jdir = env->NewStringUTF(workdir.string().c_str());
            if(!jdir||env->ExceptionCheck())return;
            auto jres = (jstring)env->CallObjectMethod(activity->clazz, method, jurl, jdir, (jboolean)audio);
            if(env->ExceptionCheck())return;
            if (jres != nullptr) {
                readString(jres,task->Result);
                env->DeleteLocalRef(jres);
            }
            env->DeleteLocalRef(jurl);
            env->DeleteLocalRef(jdir);
            if (task->Result.empty() && !env->ExceptionCheck()) {
                jfieldID field = env->GetFieldID(cls, "DownloadError", "Ljava/lang/String;");
                if(env->ExceptionCheck())return;
                if (auto jerr = field ? (jstring)env->GetObjectField(activity->clazz, field) : nullptr) {
                    readString(jerr,task->Error);
                    env->DeleteLocalRef(jerr);
                }
            }
        }
        // 残ったローカル参照は専用スレッドの DetachCurrentThread で解放する。
        } catch(...) { task->Result.clear(); }
        }).detach();
    while (!task->Done) {
        if (!sys::PumpEvents()) { EndFlag = true; return false; }
        gfx::Clear();
        txt::Draw(txt::DefaultFont(), (float)(16), (float)(16), "ダウンロードしています... (初回は yt-dlp の準備に時間がかかります)", gfx::Rgb(255, 255, 255));
        gfx::Present();
    }
    if (task->Result.empty()) { ShowToast("ダウンロードに失敗しました: " + task->Error); return false; }
    fs::rename(task->Result, path, ec);
    if (ec) {
        fs::copy_file(task->Result, path, fs::copy_options::overwrite_existing, ec);
        if(ec)return false;
        std::error_code cleanupError;
        fs::remove(task->Result, cleanupError);
    }
    return !ec && fs::exists(path, ec);
}

#endif
void Game::SongDownload(const std::string& link, const fs::path& path) {
#ifndef __ANDROID__
    MediaDownload(link, path, "音源ファイルがありません。ダウンロードしますか？", "音源のダウンロードに失敗しました", L"ogg", { L"-x", L"--audio-format", L"vorbis" });
#else
    std::error_code ec;
    if (link.empty() || fs::exists(path, ec)) { return; }
    AndroidDownloadMedia(link, path, true);
#endif
}

void Game::MovieDownload(const std::string& link, const fs::path& path) {
#ifndef __ANDROID__
    MediaDownload(link, path, "動画ファイルがありません。ダウンロードしますか？", "動画のダウンロードに失敗しました", L"avi", { L"--recode-video", L"avi" });
#endif
}
