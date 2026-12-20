// 演奏: 描画
#include "../Game.hpp"
#include "../Library/KeyMapLayout.hpp"

void Game::SetDrawBranchArea(Pos2D<float> DelayPos) const {
    if (Chart.IsBranchChart()) {
        gfx::SetClip(numeric::Cast<int>(Skin.Base->Playing.Image.Lane.Pos.X - Skin.Base->Playing.Image.Lane.Size.Width / 2), numeric::Cast<int>(Skin.Base->Playing.Image.Lane.Pos.Y - Skin.Base->Playing.Image.Lane.Size.Height / 2 + DelayPos.Y), numeric::Cast<int>(Skin.Base->Playing.Image.Lane.Pos.X + Skin.Base->Playing.Image.Lane.Size.Width / 2), numeric::Cast<int>(Skin.Base->Playing.Image.Lane.Pos.Y + Skin.Base->Playing.Image.Lane.Size.Height / 2 + DelayPos.Y));
    }
}

bool Game::HasImage(const GraphData& g) { return !g.Handles.empty() && (bool)g.Handles[0] && g.Size.Width > 0 && g.Size.Height > 0; }

void Game::DrawFrame(const GraphData& g, Pos2D<float> pos, int index) {
    const_cast<GraphData&>(g).Draw(pos, index);
}

float Game::DrawKeyMap() {
    float top=float(Skin.Info.Resolution.Y);
#ifndef __ANDROID__
    auto& box=Skin.Base->Playing.Image.KeyMapBox;
    if(IsMulti||!Config.KeyMapView||!HasImage(box))return top;
    const auto keys=keymapview::Layout({Config.KaInputLeft,Config.DonInputLeft,Config.DonInputRight,Config.KaInputRight},
        float(Skin.Info.Resolution.X),box.Size.Width,box.Size.Height,Skin.Base->Playing.Config.KeyMapDistance,box.Pos.X,box.Pos.Y);
    const auto& font=ConfigSmallFont();
    const bool acceptsInput=!Replay.Playing&&!Config.AutoPlay&&GetForegroundWindow()==((HWND)sys::NativeWindow());
    for(const auto& key:keys){
        top=std::min(top,key.Y-box.Size.Height*.5f);
        bool pressed=acceptsInput&&(gamepad::IsCode(key.Code)?__gotkeyboardinput[key.Code]!=0:(GetAsyncKeyState(key.Code)&0x8000)!=0);
        if(Replay.Playing) {     // どのキーだったかは残していないので、そのレーンの最初のキーを光らせる
            const std::vector<int>* lanes[]={&Config.DonInputLeft,&Config.KaInputLeft,&Config.DonInputRight,&Config.KaInputRight};
            for(int lane=0;lane<4;++lane)if(!lanes[lane]->empty()&&lanes[lane]->front()==key.Code&&MiniTaikoFlash[lane].IsRunning()&&MiniTaikoFlash[lane].GetElapsed().Second()<0.08)pressed=true;
        }
        box.Draw({key.X-box.Pos.X,key.Y-box.Pos.Y},pressed&&box.Handles.size()>1?1:0);
        const auto color=pressed?gfx::Rgb(255, 240, 120):gfx::Rgb(255,255,255);
        const auto names=Config.GetKeyName({key.Code});
        const auto text=names.empty()?std::to_string(key.Code):names.front();
        const float measured=numeric::Cast<float>(GetStrlenCached(text,font.Handle));
        const float scale=measured>0?std::clamp((box.Size.Width-10)/measured,.01f,1.0f):1;
        if(font.Handle!=-1)txt::Draw(font.Handle, key.X-measured*scale*.5f, key.Y-font.Size*.5f, text.c_str(), color, 0, (float)(scale), (float)(1));
    }
#endif
    return top;
}
void Game::DrawPlayerChar(double now, size_t lane, Pos2D<float> offset) {
    if(!Skin.Base||lane>=4||(IsMulti&&LaneCount()>=4))return;
    auto& pl=Skin.Base->Playing;auto& image=pl.Image.PlayerChar;
    if(!HasImage(image))return;
    const auto& cf=pl.Config;
    auto& animation = lane == 0 ? PlayerCharAnim : RemotePlayerCharAnim[lane-1];
    const auto* judge = lane < Chart.Judge.size() ? &Chart.Judge[lane] : nullptr;
    animation.Update(now,Chart.NowBPM,judge?judge->Combo:0,cf.PlayerCharJumpBeats,!Chart.NowGoGo);
    const auto* sequence=&cf.PlayerCharFrames;
    const double accuracy=!judge||Chart.AllNoteCount==0?0:judge->Accuracy*judge->HitNote/Chart.AllNoteCount;
    if(judge&&judge->Combo==0&&judge->Bad>0&&!cf.PlayerCharMissFrames.empty())sequence=&cf.PlayerCharMissFrames;
    else if(Chart.NowGoGo&&!cf.PlayerCharGoGoFrames.empty())sequence=&cf.PlayerCharGoGoFrames;
    else if(accuracy>=75&&!cf.PlayerCharClearFrames.empty())sequence=&cf.PlayerCharClearFrames;
    const auto count=sequence->empty()?image.Handles.size():sequence->size();
    if(!count||!std::isfinite(now))return;
    const double interval=std::isfinite(cf.PlayerCharFrameTime)?std::max(1.0,cf.PlayerCharFrameTime):100;
    struct Tint {
        int R=255,G=255,B=255;
        explicit Tint(uint32_t color){gfx::GetBright(R,G,B);gfx::SetBright(R*int((color>>16)&255)/255, G*int((color>>8)&255)/255, B*int(color&255)/255);}
        ~Tint(){gfx::SetBright(R, G, B);}
    } tint(cf.PlayerCharColor);
    const double jump=animation.Beats-animation.JumpAt;
    if(!cf.PlayerCharJumpFrames.empty()&&std::isfinite(jump)&&cf.PlayerCharJumpBeats>0&&jump>=0&&jump<cf.PlayerCharJumpBeats){
        const auto i=std::min(cf.PlayerCharJumpFrames.size()-1,static_cast<size_t>(jump/cf.PlayerCharJumpBeats*cf.PlayerCharJumpFrames.size()));
        const float lift=std::isfinite(cf.PlayerCharJumpHeight)?cf.PlayerCharJumpHeight*float(std::sin(jump/cf.PlayerCharJumpBeats*3.141592653589793)):0;
        const int frame=cf.PlayerCharJumpFrames[i];
        if(frame>=0&&size_t(frame)<image.Handles.size()){
            image.Draw({offset.X,offset.Y-lift},frame);
        }
        return;
    }
    const bool missed=sequence==&cf.PlayerCharMissFrames;
    const double loop=!missed&&Chart.NowGoGo&&cf.PlayerCharGoGoLoopBeats>0?cf.PlayerCharGoGoLoopBeats:cf.PlayerCharLoopBeats;
    // 不可時も通常のコマ数を基準に進め、1 コマあたりの表示時間を揃える。
    const auto cadence=missed?(cf.PlayerCharFrames.empty()?image.Handles.size():cf.PlayerCharFrames.size()):count;
    const double phase=std::isfinite(loop)&&loop>0?animation.Beats/loop*cadence:std::max(0.0,now)/interval;
    if(!std::isfinite(phase))return;
    const auto index=static_cast<size_t>(std::fmod(phase,double(count)));
    image.Draw(offset,sequence->empty()?numeric::Cast<int>(index):(*sequence)[index]);
}

void Game::DrawSliced(const GraphData& g, Pos2D<float> pos, float slice, Size2D<float> base, int index) {
    if (slice <= 0 || index < 0 || index >= (int)g.Handles.size()) { DrawFrame(g, pos, index); return; }
    const int sw = (int)g.Handles[(size_t)index].Width(), sh = (int)g.Handles[(size_t)index].Height();
    const float l = g.Pos.X + pos.X - g.Size.Width * 0.5f, t = g.Pos.Y + pos.Y - g.Size.Height * 0.5f;
    const float w = g.Size.Width, h = g.Size.Height;
    const float c = std::min({ slice, w * 0.5f, h * 0.5f });
    // 画像が表示より大きい時は、画像の側の角も同じ割合で大きく切り出す (伸ばす真ん中は必ず残す)
    const int cx = (int)std::min(c * sw / std::max(base.Width, 1.0f), (sw - 1) * 0.5f), cy = (int)std::min(c * sh / std::max(base.Height, 1.0f), (sh - 1) * 0.5f);
    const float dx[4] = { l, l + c, l + w - c, l + w }, dy[4] = { t, t + c, t + h - c, t + h };
    const int sx[4] = { 0, cx, sw - cx, sw }, sy[4] = { 0, cy, sh - cy, sh };
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            if (sx[x + 1] <= sx[x] || sy[y + 1] <= sy[y]) { continue; }
            gfx::DrawTexturePart(g.Handles[index], dx[x], dy[y], dx[x + 1], dy[y + 1], (float)(sx[x]), (float)(sy[y]), (float)(sx[x + 1] - sx[x]), (float)(sy[y + 1] - sy[y]));
        }
    }
}

void Game::PlayingDraw() {

    const double NowTime = ChartNowTime(1000, Config.FrameCountTimer, Config.FastDrawRate, Config.FrameExtendRate) + Training.Offset;
    const double ScrollNow = Chart.ScrollType == ScrollType::Normal ? NowTime : Chart.FrozenTime(NowTime);
    Chart.NowBPM = Chart.BpmAt(NowTime);

    Skin.Base->Playing.Image.BackGround.Draw({});
#ifndef __ANDROID__
    if (Chart.Movie.IsLoaded()) {
        // 譜面の進行に再生位置を合わせる (一時停止・巻き戻し・ずれは Sync がシークで補正する)
        // MOVIEOFFSET は従来通り譜面の時刻 (0 = 演奏開始) を基準に、正なら遅らせて負なら先に進める
        Chart.Movie.Sync(NowTime - Chart.OriginalData.MovieOffset * 1000.0, Chart.NowTime.IsRunning(), Exporting());

        if (Config.BGBrightness > 0) {
            Chart.Movie.Draw(0.0f, 0.0f, (float)Skin.Info.Resolution.X, (float)Skin.Info.Resolution.Y);
            gfx::SetBlend(gfx::Blend::Alpha, (int)(255 * (1 - (Config.BGBrightness / 100))));
            gfx::Box((float)(0), (float)(0), (float)(Skin.Info.Resolution.X), (float)(Skin.Info.Resolution.Y), gfx::Rgb(0, 0, 0), true);
            gfx::SetBlend(gfx::Blend::None);
        }
    }
#endif
    // ローカルプレイヤーのコンボボイスを更新する。
    if (!IsMulti && !PlayingPause.Active) {
        SkinVoiceUpdate();

    }

    const auto& playing = Skin.Base->Playing;
    float laneDistance = playing.Config.MultiPlayLaneDistance;
    float laneOffset = 0.0f;
    if (IsMulti && LaneCount() == 4) {
        // 1P のゲージ等を画面上端からわずかに離し、4レーン全体をできるだけ上へ寄せる。
        const auto& image = playing.Image;
        const float margin = std::max(1.0f, std::round(Skin.Info.Resolution.Y / 240.0f));
        const float bottomMargin = std::max(1.0f, std::round(Skin.Info.Resolution.Y / 360.0f));
        float top = std::numeric_limits<float>::infinity();
        float bottom = -std::numeric_limits<float>::infinity();
        for (const GraphData* g : { &image.ProgressBar, &image.Lane, &image.LaneFrame,
                &image.Base, &image.NamePlate, &image.MiniTaiko, &image.Note }) {
            if (!HasImage(*g)) { continue; }
            top = std::min(top, g->Pos.Y - g->Size.Height * 0.5f);
            bottom = std::max(bottom, g->Pos.Y + g->Size.Height * 0.5f);
        }
        const float minOffset = std::isfinite(top) ? std::ceil(margin - top) : -laneDistance;
        const float bottomLimit = Skin.Info.Resolution.Y - bottomMargin - bottom;
        if (laneDistance > 0.0f && std::isfinite(bottom)) {
            // 下端がはみ出す場合だけ、レーン本体が重ならない範囲で等間隔に詰める。
            float minDistance = 1.0f;
            for (const GraphData* g : { &image.Lane, &image.LaneFrame }) {
                if (HasImage(*g)) { minDistance = std::max(minDistance, g->Size.Height); }
            }
            minDistance = std::min(minDistance, laneDistance);
            const float fitDistance = std::floor((bottomLimit - minOffset) / 3.0f);
            laneDistance = std::clamp(fitDistance, minDistance, laneDistance);
        }
        // 下方向への余分な補正を行わず、1P上端を安全余白に合わせる。
        laneOffset = minOffset;
    }

    int idx = 0;

    do {

        Pos2D<float> DelayPos = { 0.0f, idx * laneDistance + laneOffset };

#ifndef __ANDROID__
        if (Chart.Movie.IsLoaded()) {
            gfx::SetBlend(gfx::Blend::Alpha, 225);
        }
        Skin.Base->Playing.Image.LaneFrame.Draw(DelayPos);
        Skin.Base->Playing.Image.Lane.Draw(DelayPos);
        gfx::SetBlend(gfx::Blend::None);
#else
        gfx::SetBlend(gfx::Blend::None);
        Skin.Base->Playing.Image.LaneFrame.Draw(DelayPos);
        Skin.Base->Playing.Image.Lane.Draw(DelayPos);
#endif

        SetDrawBranchArea(DelayPos);

        switch (Config.JiroChartMode && Chart.NowBranchFlag != BranchType::Null ? Chart.JiroBranchOf(Chart.JiroShown - 1) : Chart.NowBranchFlag) {
        case BranchType::Normal:
            Skin.Base->Playing.Image.NormalLane.Draw(DelayPos);
            break;
        case BranchType::Expert:
            Skin.Base->Playing.Image.ExpertLane.Draw(DelayPos);
            break;
        case BranchType::Master:
            Skin.Base->Playing.Image.MasterLane.Draw(DelayPos);
            break;
        }

        double NoteBranchMotion = 0.0;

        if (Chart.NowBranchAnimation != ABranchType::Null) {
            double _one = Chart.BranchAnimationTimer.GetElapsed().Second() / Chart.BranchAnimationTime;
            float _motiony = numeric::Cast<float>(Skin.Base->Playing.Image.Lane.Size.Height * GetEasingRate(_one, ease::Base::Out, ease::Line::Sine));
            NoteBranchMotion = _motiony;
            if (_one > 1.0) {
                Chart.NowBranchAnimation = ABranchType::Null;
                Chart.BranchAnimationTimer.Reset();
            }
            // 音符と同じ向きに動かす: 前の分岐の背景が motion だけずれて出ていき、次の分岐の背景が反対側から入ってくる
            auto laneOf = [&](BranchType type) -> GraphData* {
                switch (type) {
                case BranchType::Normal: return &Skin.Base->Playing.Image.NormalLane;
                case BranchType::Expert: return &Skin.Base->Playing.Image.ExpertLane;
                case BranchType::Master: return &Skin.Base->Playing.Image.MasterLane;
                default: return nullptr;
                }
            };
            BranchType from = BranchType::Null, to = BranchType::Null;
            float dir = 1;      // 1: 下へ動く (上の分岐へ) / -1: 上へ動く (下の分岐へ)
            switch (Chart.NowBranchAnimation) {
            case ABranchType::Normal_Expert: from = BranchType::Normal; to = BranchType::Expert; dir = 1; break;
            case ABranchType::Normal_Master: from = BranchType::Normal; to = BranchType::Master; dir = 1; break;
            case ABranchType::Expert_Master: from = BranchType::Expert; to = BranchType::Master; dir = 1; break;
            case ABranchType::Expert_Normal: from = BranchType::Expert; to = BranchType::Normal; dir = -1; break;
            case ABranchType::Master_Normal: from = BranchType::Master; to = BranchType::Normal; dir = -1; break;
            case ABranchType::Master_Expert: from = BranchType::Master; to = BranchType::Expert; dir = -1; break;
            default: break;
            }
            const float laneHeight = Skin.Base->Playing.Image.Lane.Size.Height;
            if (GraphData* lane = laneOf(from)) { lane->Draw({ DelayPos.X, DelayPos.Y + dir * _motiony }); }
            if (GraphData* lane = laneOf(to)) { lane->Draw({ DelayPos.X, DelayPos.Y + dir * (_motiony - laneHeight) }); }
        }
        gfx::ResetClip();
        gfx::SetBlend(gfx::Blend::None);

        Skin.Base->Playing.Image.ProgressBar.Draw(DelayPos, 0);
        if (Chart.Judge[idx].HitNote > 0) {

            double Ratio = ((double)Chart.Judge[idx].Good + (double)Chart.Judge[idx].Ok * 0.5) / Chart.AllNoteCount;
            float Width = numeric::Cast<float>(Skin.Base->Playing.Image.ProgressBar.Size.Width * Ratio);
            float MaxWidth = Skin.Base->Playing.Image.ProgressBar.Size.Width;

            Skin.Base->Playing.Image.ProgressBar.RectDraw(
                DelayPos,
                { 0, 0 },
                { Width < MaxWidth ? Width : MaxWidth,
                  Skin.Base->Playing.Image.ProgressBar.Size.Height },
                1
            );
        }

        Skin.Base->Playing.Image.Note.Draw(DelayPos); // 判定枠
        if(Chart.NowGoGo) Skin.Base->Playing.Image.GoGoFire.Draw(DelayPos,(size_t)(NowTime/std::max(1.0,Skin.Base->Playing.Config.GoGoFireFrameTime))%std::max(1,Skin.Base->Playing.Image.GoGoFire.Div.X*Skin.Base->Playing.Image.GoGoFire.Div.Y));
        // 上の爆発 (スキンにある時。コマの並びは下の爆発と同じ: 段 = 良・可 × 小・大)
        auto DrawUpperExplosion = [&](const HitNoteData& data) {
            const auto& up = Skin.Base->Playing.Image.JudgeUpperExplosion;
            if (!HasImage(up) || up.Div.Y < 2) { return; }
            size_t ui = numeric::Cast<size_t>(data.MoveElapsedTime / std::max(1.0,Skin.Base->Playing.Config.JudgeUpperExplosionFrameTime));
            if (ui >= (size_t)up.Div.X) { return; }
            ui += (size_t)(up.Div.Y >= 4 ? 2 * up.Div.X * data.JudgeUnderExplosion.Big : 0);
            if (data.JudgeUnderExplosion.Type == JudgeType::Ok) { ui += up.Div.X; }
            const_cast<GraphData&>(up).Draw(DelayPos, (int)ui);
            };
        auto DrawJudgeString = [&](HitNoteData& data) {
            if (!data.JudgeString.IsActive || data.MoveElapsedTime >= data.JudgeString.MoveTime()) { return; }
            const double alpha = 255 * (1 - GetEasingRate(data.MoveElapsedTime / data.JudgeString.MoveTime(), ease::Base::In, ease::Line::Cubic));
            gfx::SetBlend(gfx::Blend::Alpha, (int)alpha);
            Skin.Base->Playing.Image.JudgeString.Draw(DelayPos, (size_t)data.JudgeString.Type);
            gfx::SetBlend(gfx::Blend::None);
            };

        {

            size_t i = HitNote[idx].Index;
            const double JudgeUnderExplosionTime = Skin.Base->Playing.Config.JudgeUpperExplosionFrameTime * Skin.Base->Playing.Image.JudgeUnderExplosion.Div.X;

            for (size_t c = 0; c < HitNote[idx].Size(); ++c) {
                auto&& data = HitNote[idx].Datas[i];
                if (!data.MoveTimer.IsRunning()) {
                    data.MoveTimer.Start();
                }
                data.MoveElapsedTime = data.MoveTimer.GetElapsed().MilliSecond();
                if (data.JudgeUnderExplosion.IsActive && data.MoveElapsedTime < JudgeUnderExplosionTime) {
                    size_t drawindex = numeric::Cast<size_t>(data.MoveElapsedTime / std::max(1.0,Skin.Base->Playing.Config.JudgeUpperExplosionFrameTime));
                    drawindex += (2 * Skin.Base->Playing.Image.JudgeUnderExplosion.Div.X) * data.JudgeUnderExplosion.Big;
                    if (data.JudgeUnderExplosion.Type == JudgeType::Ok) {
                        drawindex += Skin.Base->Playing.Image.JudgeUnderExplosion.Div.X;
                    }
                    Skin.Base->Playing.Image.JudgeUnderExplosion.Draw(DelayPos, numeric::Cast<int>(drawindex));
                    DrawUpperExplosion(data);
                }
                else {
                    data.JudgeUnderExplosion.IsActive = false;
                }

                ++i;
                if (!(i < HitNote[idx].Size())) {
                    i = 0;
                }
            }
        }

        auto NoteAlpha = [&](double _one, AlphaType Type) {
            int alpha = 255;
            _one = std::clamp(_one, 0.0, 1.0);
            switch (Type) {
            case AlphaType::Hidden:
                alpha = numeric::Cast<int>(255 * _one);
                break;
            case AlphaType::Sudden:
                alpha = numeric::Cast<int>(alpha * (1 - _one));
                break;
            }
            gfx::SetBlend(gfx::Blend::Alpha, numeric::Cast<int>(alpha));
            };

        const Pos2D<double>& NoteOrigin = {
                Skin.Base->Playing.Image.Note.Pos.X,
                Skin.Base->Playing.Image.Note.Pos.Y + DelayPos.Y
        };

        // 次郎1 と同じ表示位置:
        //   通常      : (音符の時刻 - 現在時刻) × 音符の BPM × SCROLL
        //   BM/HB     : (音符の拍位置 - 現在の拍位置) × SCROLL。拍は BPM 区間ごとに積分し、#DELAY の間は止まる
        //               BMSCROLL は #SCROLL を無視する (ハイスピードは有効)
        const auto scrollframe = Chart.MakeScrollFrame(ScrollNow);      // 今の位置はフレームに 1 回だけ求める
        auto GetNotePos = [&](NoteData& data)->Pos2D<double> {
            const bool BMScroll = ScrollType::BMSCROLL == Chart.ScrollType;
            double distance = 0;
            double scroll = data.Scroll;
            if (ScrollType::Normal == Chart.ScrollType) {
                if (Config.JiroChartMode) {
                    // 次郎と同じく、音符の時刻で BPM と SCROLL を引く (書いた位置の値ではない。ダミーノーツ・疑似停止の見え方)
                    const BranchType branch = data.IsBranch == BranchType::Null || data.IsBranch == BranchType::NotDisplay ? Chart.NowBranchFlag : data.IsBranch;
                    const auto& cache = Chart.NoteScrollOf(data);
                    // BPM はキャッシュ済みの区間番号から引けるので、音符ごとに同じ値を重ねて持たない。
                    const double bpm = Chart.BpmEvents.empty() ? Chart.NowBPM : Chart.BpmEvents[cache.Section].Value;
                    distance = (data.AbsTime - NowTime) / (240 / bpm);
                    scroll = cache.JiroScroll[PlayData::JiroLaneOf(branch)] * Config.ChartSpeed;
                }
                else {
                    distance = (data.AbsTime - NowTime) / (240 / data.BPM);
                }
            }
            else {
                // 次郎形式の HBSCROLL では横の位置は JiroScrollPx で求めるので、距離は縦 (Scrolli) にしか使わない。縦が無い音符は求めない
                if (!(Config.JiroChartMode && !BMScroll && data.Scrolli == 0)) {
                    distance = Chart.ScrollDistanceFast(data, scrollframe) * 1000.0;     // 通常と同じ単位 (ms × BPM / 240)
                }
                if (Config.JiroChartMode && !BMScroll) {
                    const BranchType branch = data.IsBranch == BranchType::Null || data.IsBranch == BranchType::NotDisplay ? Chart.NowBranchFlag : data.IsBranch;
                    scroll = Chart.NoteScrollOf(data).JiroScroll[PlayData::JiroLaneOf(branch)] * Config.ChartSpeed;
                }
            }

            Pos2D<double> _ret = {
                    distance * Skin.Base->Playing.Config.LaneExtendRate * (BMScroll ? Config.ChartSpeed : scroll),
                    distance * Skin.Base->Playing.Config.LaneExtendRate * (BMScroll ? 0 : data.Scrolli)
            };
            // 次郎形式: 位置は次郎と同じ 32 bit の整数 (区間ごとに切り捨てて足し、あふれたら回り込む)。
            // 次郎の画面 (512 幅) の 1 小節の px (Notedist=2 の 420px。Ver.2.92 で測った値) で計算し、FAS のレーンの長さに伸ばす
            // (あふれた後の位置は 1 小節の px で変わるので、次郎と同じ px で計算しないと同じ見え方にならない)
            if (Config.JiroChartMode && !BMScroll) {
                const double jirounit = PlayData::JiroMeasurePx;
                const double pxscale = 1000.0 * Skin.Base->Playing.Config.LaneExtendRate / jirounit;
                _ret.X = Chart.JiroScrollPx(data, scrollframe, jirounit, scroll, ScrollType::Normal != Chart.ScrollType) * pxscale;
            }
            else if (Config.JiroChartMode) {
                const double unit = 1000.0 * Skin.Base->Playing.Config.LaneExtendRate * Config.ChartSpeed;
                _ret.X = Chart.ScrollPxFast(data, scrollframe, unit);
            }

            _ret = {
                    _ret.X + NoteOrigin.X,
                    _ret.Y + NoteOrigin.Y
            };

            return _ret;

            };

#define InRange(x, y) (x > Skin.SimulationRect.Left && x < Skin.SimulationRect.Right && y > Skin.SimulationRect.Top && y < Skin.SimulationRect.Bottom)

        std::complex<double> n1{};
        std::complex<double> n2{};
        std::complex<double> n3{};
        std::complex<double> n4{};
        std::complex<double> facing{};
        Pos2D<double> NotePos{};

        const std::complex<double> n0 = { Skin.Base->Playing.Image.Note.Size.Width / 2, Skin.Base->Playing.Image.Note.Size.Height / 2 };
        const double n0r = std::abs(n0);
        const double narr[4] = {
                std::arg(std::complex<double>{ n0.real() * -1, n0.imag() * -1 }),
                std::arg(std::complex<double>{ n0.real() * 1, n0.imag() * -1 }),
                std::arg(std::complex<double>{ n0.real() * 1, n0.imag() * 1 }),
                std::arg(std::complex<double>{ n0.real() * -1, n0.imag() * 1 })
        };
        double cornerTheta = std::numeric_limits<double>::quiet_NaN();
        auto setCorners = [&](double theta) {
            if (theta == cornerTheta) { return; }
            n1 = std::polar(n0r, narr[0] + theta);
            n2 = std::polar(n0r, narr[1] + theta);
            n3 = std::polar(n0r, narr[2] + theta);
            n4 = std::polar(n0r, narr[3] + theta);
            cornerTheta = theta;
        };

        SetDrawBranchArea(DelayPos);

        // 描画する音符: 通常のスクロールでは、終わった先頭部分 (ScanStart より前) は画面の左へ抜けているので飛ばす
        // (次郎形式・BM/HBSCROLL は逆走などで戻ってくることがあるので全部見る)
        const bool simplescroll = !Config.JiroChartMode && Chart.ScrollType == ScrollType::Normal;
        // 画面の外の判定に使う余白 (大音符の大きさ + 分岐のレーンの高さ)
        const float cullmargin = Skin.Base->Playing.Image.Note.Size.Width + Skin.Base->Playing.Image.Lane.Size.Height * 2.0f;
        // 通常のスクロールでは、画面の右端より確実に右にある後ろの音符は位置を計算しない (逆走・縦スクロールの無い譜面だけ)
        const std::span<NoteData> drawnotes = simplescroll
            ? Chart.DrawableNotes(NowTime, NoteOrigin.X, Skin.Base->Playing.Config.LaneExtendRate, Skin.SimulationRect.Right + cullmargin)
            : std::span<NoteData>(Chart.RawNoteDatas);
        // osu! 譜面では先に全小節線を描く。通常 TJA の重ね順は維持する。
        for (int pass = 0; pass < (Chart.IsOsuChart ? 2 : 1); ++pass)
        for (auto&& data : drawnotes | std::ranges::views::reverse) {
            const bool barlinesOnly = Chart.IsOsuChart && pass == 0;
            if (Chart.IsOsuChart && (barlinesOnly ? !data.BarlineDisplay : data.NoteType == '0')) { continue; }

            // 音符でも小節線でもない (空白・命令だけの位置) は描かない
            if (data.NoteType == '0' && !data.BarlineDisplay) { continue; }

            bool NoteBranch = data.IsBranch == Chart.NowBranchFlag || data.IsBranch == BranchType::Null;
            // 次郎形式: 次の分岐の区間の音符は、決まった分岐 (JiroNext) のものを先に表示する
            if (Config.JiroChartMode && data.IsBranch != BranchType::Null && data.IsBranch != BranchType::NotDisplay) {
                NoteBranch = data.AbsTime >= Chart.JiroUpcomingStart ? data.IsBranch == Chart.JiroNext : data.IsBranch == Chart.NowBranchFlag;
            }

            // アニメーション中以外は、表示しない分岐の位置を求める必要がない。
            if (!NoteBranch && Chart.NowBranchAnimation == ABranchType::Null) { continue; }

            double BranchDelayPos = 0.0;

            NotePos = GetNotePos(data);
            // 連打以外で画面から大きく外れている音符は、分岐の判定・アニメーションの計算をせずに飛ばす
            if (!(data.NoteType >= '5' && data.NoteType <= '9')
                && (NotePos.X < Skin.SimulationRect.Left - cullmargin || NotePos.X > Skin.SimulationRect.Right + cullmargin
                    || NotePos.Y < Skin.SimulationRect.Top - cullmargin || NotePos.Y > Skin.SimulationRect.Bottom + cullmargin)) {
                continue;
            }
            switch (Chart.NowBranchAnimation) {
            case ABranchType::Normal_Expert:
                if (data.IsBranch == BranchType::Normal) { NoteBranch = true; BranchDelayPos += NoteBranchMotion; }
                if (data.IsBranch == BranchType::Expert) { NoteBranch = true; BranchDelayPos -= Skin.Base->Playing.Image.Lane.Size.Height - NoteBranchMotion; }
                break;
            case ABranchType::Normal_Master:
                if (data.IsBranch == BranchType::Normal) { NoteBranch = true; BranchDelayPos += NoteBranchMotion; }
                if (data.IsBranch == BranchType::Master) { NoteBranch = true; BranchDelayPos -= Skin.Base->Playing.Image.Lane.Size.Height - NoteBranchMotion; }
                break;
            case ABranchType::Expert_Normal:
                if (data.IsBranch == BranchType::Expert) { NoteBranch = true; BranchDelayPos -= NoteBranchMotion; }
                if (data.IsBranch == BranchType::Normal) { NoteBranch = true; BranchDelayPos += Skin.Base->Playing.Image.Lane.Size.Height - NoteBranchMotion; }
                break;
            case ABranchType::Expert_Master:
                if (data.IsBranch == BranchType::Expert) { NoteBranch = true; BranchDelayPos += NoteBranchMotion; }
                if (data.IsBranch == BranchType::Master) { NoteBranch = true; BranchDelayPos -= Skin.Base->Playing.Image.Lane.Size.Height - NoteBranchMotion; }
                break;
            case ABranchType::Master_Normal:
                if (data.IsBranch == BranchType::Master) { NoteBranch = true; BranchDelayPos -= NoteBranchMotion; }
                if (data.IsBranch == BranchType::Normal) { NoteBranch = true; BranchDelayPos += Skin.Base->Playing.Image.Lane.Size.Height - NoteBranchMotion; }
                break;
            case ABranchType::Master_Expert:
                if (data.IsBranch == BranchType::Master) { NoteBranch = true; BranchDelayPos -= NoteBranchMotion; }
                if (data.IsBranch == BranchType::Expert) { NoteBranch = true; BranchDelayPos += Skin.Base->Playing.Image.Lane.Size.Height - NoteBranchMotion; }
                break;
            }

            NotePos.Y += BranchDelayPos;

            if (!NoteBranch) { continue; }
            if (data.BarlineDisplay && (!Chart.IsOsuChart || barlinesOnly)) {
                gfx::SetBlend(gfx::Blend::None);
                if (InRange(NotePos.X, NotePos.Y)) {
                    gfx::Line(numeric::Cast<float>(NotePos.X), numeric::Cast<float>(NotePos.Y - 65), numeric::Cast<float>(NotePos.X), numeric::Cast<float>(NotePos.Y + 65), gfx::Rgb(255, 255, 255 * !data.Section));
                }
            }

            if (barlinesOnly || data.NoteType == '0') {
                continue;
            }

            if (data.NoteType >= '1' &&
                data.NoteType <= '4') {
                if (InRange(NotePos.X, NotePos.Y)) {
                    double hidden = Config.HiddenLevel;
                    double sudden = Config.SuddenLevel;
                    bool hiddenflag = hidden > 0.0;
                    bool suddenflag = sudden > 0.0;
                    bool multiflag = (IsMulti && idx >= 1);
                    if (hiddenflag || suddenflag || multiflag) {
                        double _abs = std::abs(std::complex<double>{ NotePos.X - NoteOrigin.X, NotePos.Y - NoteOrigin.Y })* (data.AbsTime < NowTime ? -1 : 1);
                        double leveling = (Skin.Base->Playing.Image.Lane.Size.Width / 3.14159265358979323846);
                        double feedrange = (Skin.Base->Playing.Image.Lane.Size.Width / 6.28318530717958647692);
                        if (multiflag) {
                            NoteAlpha((_abs - (leveling * 0.025)) / feedrange, AlphaType::Hidden);
                        }
                        if (hiddenflag) {
                            NoteAlpha((_abs - (leveling * hidden)) / feedrange, AlphaType::Hidden);
                        }
                        if (suddenflag) {
                            NoteAlpha(((_abs - (Skin.Base->Playing.Image.Lane.Size.Width)) + (leveling * sudden)) / feedrange, AlphaType::Sudden);
                        }
                    }
                    Skin.Base->Playing.Image.Note.Draw(
                        {
                                (float)(NotePos.X - NoteOrigin.X),
                                (float)(NotePos.Y - NoteOrigin.Y) + DelayPos.Y
                        },
                        data.NoteType - 48
                    );
                    // Note alpha must not leak into the next note or lane UI.
                    gfx::SetBlend(gfx::Blend::None);
                }
                continue;
            }
            gfx::SetBlend(gfx::Blend::None);

            if (data.NoteType >= '5' &&
                data.NoteType <= '6') {
                const Pos2D<double>& cnote = NotePos;
                Pos2D<double> dnote = GetNotePos(Chart.RawNoteDatas[data.RollEndIndex]);
                dnote.Y += BranchDelayPos;

                bool DispFlag =
                    InRange(cnote.X, cnote.Y) ||
                    (data.AbsTime < NowTime && data.RollEndTime > NowTime) ||
                    InRange(dnote.X, dnote.Y);

                if (DispFlag) {

                    bool BigRollFlag = data.NoteType == '6';

                    const std::complex<double>& cdnote = { dnote.X - cnote.X, dnote.Y - cnote.Y };

                    double RollTheta = std::arg(cdnote);
                    facing = std::polar(n0.real() - 3, RollTheta);

                    setCorners(RollTheta);

                    gfx::DrawTextureQuad(Skin.Base->Playing.Image.Note.Handles[BigRollFlag ? 9 : 6], numeric::Cast<float>(cnote.X + facing.real() + n1.real()), numeric::Cast<float>(cnote.Y + facing.imag() + n1.imag()), numeric::Cast<float>(dnote.X - facing.real() + n2.real()), numeric::Cast<float>(dnote.Y - facing.imag() + n2.imag()), numeric::Cast<float>(dnote.X - facing.real() + n3.real()), numeric::Cast<float>(dnote.Y - facing.imag() + n3.imag()), numeric::Cast<float>(cnote.X + facing.real() + n4.real()), numeric::Cast<float>(cnote.Y + facing.imag() + n4.imag()));
                    gfx::DrawTextureQuad(Skin.Base->Playing.Image.Note.Handles[BigRollFlag ? 10 : 7], numeric::Cast<float>(dnote.X + n1.real()), numeric::Cast<float>(dnote.Y + n1.imag()), numeric::Cast<float>(dnote.X + n2.real()), numeric::Cast<float>(dnote.Y + n2.imag()), numeric::Cast<float>(dnote.X + n3.real()), numeric::Cast<float>(dnote.Y + n3.imag()), numeric::Cast<float>(dnote.X + n4.real()), numeric::Cast<float>(dnote.Y + n4.imag()));
                    gfx::DrawTextureQuad(Skin.Base->Playing.Image.Note.Handles[BigRollFlag ? 8 : 5], numeric::Cast<float>(cnote.X + n1.real()), numeric::Cast<float>(cnote.Y + n1.imag()), numeric::Cast<float>(cnote.X + n2.real()), numeric::Cast<float>(cnote.Y + n2.imag()), numeric::Cast<float>(cnote.X + n3.real()), numeric::Cast<float>(cnote.Y + n3.imag()), numeric::Cast<float>(cnote.X + n4.real()), numeric::Cast<float>(cnote.Y + n4.imag()));

                }
            }

            if (data.NoteType == '7' ||
                data.NoteType == '9') {

                if (data.BalloonFlag == 1) {
                    NotePos = NoteOrigin;
                }
                if (data.BalloonFlag == 2) {
                    NotePos = GetNotePos(Chart.RawNoteDatas[data.RollEndIndex]);
                }
                // 次郎形式: 風船・くす玉の頭は判定枠より左に来たら、終わり (8) が判定枠より右にある間は判定枠に止めて描く
                // (次郎の clampRollHead。時刻ではなく位置で決まるので、位置があふれた先のくす玉が判定枠に残って見えることもある)
                else if (data.BalloonFlag == 0 && Config.JiroChartMode && data.RollEndIndex < Chart.RawNoteDatas.size()) {
                    const Pos2D<double> endpos = GetNotePos(Chart.RawNoteDatas[data.RollEndIndex]);
                    if (NoteOrigin.X < endpos.X) { NotePos.X = std::max(NotePos.X, (double)NoteOrigin.X); }
                    else { NotePos.X = endpos.X; }
                }

                if (InRange(NotePos.X, NotePos.Y)) {

                    bool KusudamaFlag = data.NoteType == '9';
                    const double NoteTheta = atan2(data.Scrolli, data.Scroll);
                    facing = std::polar(n0.real() * 2, NoteTheta);
                    setCorners(NoteTheta);

                    gfx::DrawTextureQuad(Skin.Base->Playing.Image.Note.Handles[KusudamaFlag ? 13 : 11], numeric::Cast<float>(NotePos.X + n1.real()), numeric::Cast<float>(NotePos.Y + n1.imag()), numeric::Cast<float>(NotePos.X + n2.real()), numeric::Cast<float>(NotePos.Y + n2.imag()), numeric::Cast<float>(NotePos.X + n3.real()), numeric::Cast<float>(NotePos.Y + n3.imag()), numeric::Cast<float>(NotePos.X + n4.real()), numeric::Cast<float>(NotePos.Y + n4.imag()));
                    gfx::DrawTextureQuad(Skin.Base->Playing.Image.Note.Handles[KusudamaFlag ? 14 : 12], numeric::Cast<float>(NotePos.X + facing.real() + n1.real()), numeric::Cast<float>(NotePos.Y + facing.imag() + n1.imag()), numeric::Cast<float>(NotePos.X + facing.real() + n2.real()), numeric::Cast<float>(NotePos.Y + facing.imag() + n2.imag()), numeric::Cast<float>(NotePos.X + facing.real() + n3.real()), numeric::Cast<float>(NotePos.Y + facing.imag() + n3.imag()), numeric::Cast<float>(NotePos.X + facing.real() + n4.real()), numeric::Cast<float>(NotePos.Y + facing.imag() + n4.imag()));
                }
            }
        }
#undef InRange
        gfx::ResetClip();
        // Always draw the lane UI independently of note fading.
        gfx::SetBlend(gfx::Blend::None);

        Skin.Base->Playing.Image.Base.Draw(DelayPos);
        Skin.Base->Playing.Image.NamePlate.Draw(DelayPos);
        auto charOffset = DelayPos;
        if (IsMulti && LaneCount() == 2) {
            charOffset.Y = idx == 0 ? 0.0f : Skin.Info.Resolution.Y - 2 * playing.Image.PlayerChar.Pos.Y;
        }
        DrawPlayerChar(NowTime, (size_t)idx, charOffset);
        if (const std::string& title = LaneTitle(idx); !title.empty()) {
            Skin.Base->Playing.Font.TitleName.Draw({
                Skin.Base->Playing.Config.TitleNamePos.X,
                Skin.Base->Playing.Config.TitleNamePos.Y + (IsMulti ? DelayPos.Y : 0.0f) },
                gfx::Rgb(255, 255, 255),
                gfx::Rgb(0, 0, 0),
                title
            );
        }
        if (!IsMulti) {
            Skin.Base->Playing.Font.PlayerName.Draw(
                Skin.Base->Playing.Config.PlayerNamePos,
                gfx::Rgb(255, 255, 255),
                gfx::Rgb(0, 0, 0),
                Config.PlayerName
            );
        }
        else if (IsMulti) {
            Skin.Base->Playing.Font.PlayerName.Draw({
            Skin.Base->Playing.Config.PlayerNamePos.X,
            Skin.Base->Playing.Config.PlayerNamePos.Y + DelayPos.Y },
            gfx::Rgb(255, 255, 255),
            gfx::Rgb(0, 0, 0),
            Names[idx]
            );
        }

        {

            size_t i = HitNote[idx].Index;

            for (size_t c = 0; c < HitNote[idx].Size(); ++c) {
                auto& data = HitNote[idx].Datas[i];
                if (!data.MoveTimer.IsRunning()) {
                    data.MoveTimer.Start();
                }

                if (data.FlyingNote.IsActive && Config.HitNoteDisp && !IsMulti && data.MoveElapsedTime < data.FlyingNote.MoveTime()) {

                    float _one = numeric::Cast<float>(data.MoveElapsedTime / data.FlyingNote.MoveTime());

                    const auto& note=Skin.Base->Playing.Image.Note;
                    const auto& gauge=Skin.Base->Playing.Image.ProgressBar;
                    const Pos2D<float> end=HasImage(gauge)?Pos2D<float>{gauge.Pos.X+gauge.Size.Width*.5f,gauge.Pos.Y}:
                        Pos2D<float>{Skin.Info.Resolution.X*.98f,Skin.Info.Resolution.Y*.15f};
                    const float dx=end.X-note.Pos.X,dy=end.Y-note.Pos.Y;
                    const float lift=Skin.Info.Resolution.Y*.35f;
                    const float rate=std::clamp(_one,0.0f,1.0f);
                    Pos2D<float> Pos={dx*rate,dy*rate-4*lift*rate*(1-rate)};
                    Skin.Base->Playing.Image.Note.Draw(Pos, data.FlyingNote.Type - 48);
                }
                else {
                    data.FlyingNote.IsActive = false;
                }

                if (data.JudgeString.IsActive && data.MoveElapsedTime < data.JudgeString.MoveTime()) {
                    DrawJudgeString(data);
                }
                else {
                    data.JudgeString.IsActive = false;
                }

                if (!data.FlyingNote.IsActive && !data.JudgeUnderExplosion.IsActive && !data.JudgeString.IsActive) {
                    data = HitNoteData();
                }

                ++i;
                if (!(i < HitNote[idx].Size())) {
                    i = 0;
                }
            }
        }

        // DefaultではBaseより前だと小太鼓が隠れる。発光もこの後に重ねる。
        Skin.Base->Playing.Image.MiniTaiko.Draw(DelayPos);
        auto TaikoAlpha = [&](size_t index) {
            double alpha = 255 * (1 - GetEasingRate(MiniTaikoFlash[index].GetElapsed().MilliSecond() / MiniTaikoFlashTime, ease::Base::In, ease::Line::Cubic));
            if (alpha < 0) { MiniTaikoFlash[index].Reset(); }
            gfx::SetBlend(gfx::Blend::Alpha, numeric::Cast<int>(alpha));
            };

        if (MiniTaikoFlash[0 + (4 * idx)].IsRunning()) {
            TaikoAlpha(0 + (4 * idx));
            Skin.Base->Playing.Image.MiniTaiko_Don.Draw({ Skin.Base->Playing.Image.MiniTaiko_Don.Size.Width * -0.5f, DelayPos.Y }, 0);
        }
        if (MiniTaikoFlash[1 + (4 * idx)].IsRunning()) {
            TaikoAlpha(1 + (4 * idx));
            Skin.Base->Playing.Image.MiniTaiko_Ka.Draw({ Skin.Base->Playing.Image.MiniTaiko_Ka.Size.Width * -0.5f, DelayPos.Y }, 0);
        }
        if (MiniTaikoFlash[2 + (4 * idx)].IsRunning()) {
            TaikoAlpha(2 + (4 * idx));
            Skin.Base->Playing.Image.MiniTaiko_Don.Draw({ Skin.Base->Playing.Image.MiniTaiko_Don.Size.Width * 0.5f, DelayPos.Y }, 1);
        }
        if (MiniTaikoFlash[3 + (4 * idx)].IsRunning()) {
            TaikoAlpha(3 + (4 * idx));
            Skin.Base->Playing.Image.MiniTaiko_Ka.Draw({ Skin.Base->Playing.Image.MiniTaiko_Ka.Size.Width * 0.5f, DelayPos.Y }, 1);
        }
        gfx::SetBlend(gfx::Blend::None);

        auto ComboDraw = [&](uint64_t num) {
            auto& img = Skin.Base->Playing.Image.ComboNumber;
            int digit = exmath::digit(num);
            const float stride = img.Size.Width;
            float offset = stride * (digit - 1) / 2;
            int i = 0;
            do {
                img.Draw({ offset, DelayPos.Y }, num % 10);
                num /= 10;
                ++i;
                offset -= stride;
            } while (i < digit);
            };

        auto ScoreDraw = [&](uint64_t num) {
            int digit = exmath::digit(num);
            float offset = Skin.Base->Playing.Image.ScoreNumber.Size.Width - (digit - 1) + digit;
            const float stride = Skin.Base->Playing.Image.ScoreNumber.Size.Width;
            int i = 0;
            do {
                Skin.Base->Playing.Image.ScoreNumber.Draw({ offset, DelayPos.Y }, num % 10);
                num /= 10;
                ++i;
                offset -= stride;
            } while (i < digit);
            };
        auto RollDraw = [&](uint64_t num) {
            int digit = exmath::digit(num);
            float offset = Skin.Base->Playing.Image.RollNumber.Size.Width - (digit - 1) + digit;
            int i = 0;
            do {
                Skin.Base->Playing.Image.RollNumber.Draw({ offset, DelayPos.Y }, num % 10);
                num /= 10;
                ++i;
                offset -= Skin.Base->Playing.Image.RollNumber.Size.Width;
            } while (i < digit);
            };

        // 他のプレイヤーの連打の打数は、叩かれなくなって 0.75 秒で消す
        if (idx > 0 && idx < (int)std::size(RemoteRollAt) && std::chrono::steady_clock::now() - RemoteRollAt[idx] > std::chrono::milliseconds(750)) {
            Chart.Judge[idx].Rolls.NowCount = 0;
        }
        if (Chart.Judge[idx].Rolls.NowCount > 0) {
            RollDraw(Chart.Judge[idx].Rolls.NowCount);
        }
        if (Chart.Judge[idx].Combo >= 3) {
            ComboDraw(Chart.Judge[idx].Combo);
        }
        ScoreDraw(Chart.Judge[idx].Score);

        idx++;

    } while (idx < (int)LaneCount() && IsMulti);

    if (LaneCount() < 4) {
        if (!Chart.IsDanMode()) {
            if (Chart.OriginalData.TitleDisplay) {
                DrawFitScreen(Skin.Base->Playing.Font.Title, Skin.Base->Playing.Config.TitlePos, Chart.OriginalData.Title);
            }
            if (Chart.OriginalData.SubtitleDisplay) {
                DrawFitScreen(Skin.Base->Playing.Font.SubTitle, Skin.Base->Playing.Config.SubTitlePos, Chart.OriginalData.Subtitle);
            }
        }
        else if (Dan.Active && Dan.SongIndex < Dan.Course.DanSongs.size()) {
            const auto& song = Dan.Course.DanSongs[Dan.SongIndex];
            const std::string title = "[" + std::to_string(Dan.SongIndex + 1) + "/" + std::to_string(Dan.Course.DanSongs.size()) + "] " + song.Title;
            DrawFitScreen(Skin.Base->Playing.Font.Title, Skin.Base->Playing.Config.TitlePos, title);
            DrawFitScreen(Skin.Base->Playing.Font.SubTitle, Skin.Base->Playing.Config.SubTitlePos, song.Subtitle);
        }
    }

    if (!IsMulti) {
        if (Config.TrainingMode) {
            if (!Chart.NowTime.IsRunning()) {
                txt::DrawFormat(
                    Skin.Base->Playing.Image.Note.Pos.X,
                    Skin.Base->Playing.Image.Note.Pos.Y - 100,
                    gfx::Rgb(255, 255, 255),
                    "(%d/%d)",
                    Training.BarlineIndex, Chart.AllBarlineCount
                );
            }
        }
        if (Dan.Active) {

            Skin.Base->Playing.Image.DanBackGround.Draw({});

            // 全体条件と、現在の曲の個別条件を表示する
            size_t row = 0;
            for (const auto& e : Dan.Exams) {
                if (e.Song >= 0 && (size_t)e.Song != Dan.SongIndex) {
                    continue;
                }
                const float y = 120.0f * row++;
                auto& bar = Skin.Base->Playing.Image.ExamProgressBar;
                bar.Draw({ 0, y }, 0);

                const bool less = e.Exam.Range == ExamRange::Less;
                const double red = e.Exam.PassVal[0];
                // 以上: 赤合格に対する達成度 / 未満: 残りの許容量
                const double shown = less ? std::max(0.0, red - e.Value) : e.Value;
                const double ratio = red > 0 ? std::clamp(shown / red, 0.0, 1.0) : 1.0;
                if (e.Status != ExamStatus::Fail) {
                    bar.RectDraw({ 0, y }, { 0, 0 }, { (float)(bar.Size.Width * ratio), bar.Size.Height }, 1);
                }

                unsigned int color = gfx::Rgb(255, 255, 255);
                switch (e.Status) {
                case ExamStatus::Red: color = gfx::Rgb(255, 110, 110); break;
                case ExamStatus::Gold: color = gfx::Rgb(255, 215, 0); break;
                case ExamStatus::Fail: color = gfx::Rgb(128, 128, 128); break;
                default: break;
                }
                const std::string name = std::string(e.Song >= 0 ? "[曲] " : "") + ExamLabel(e.Exam.ExamType)
                    + " " + ExamValueText(e.Exam.ExamType, red) + (less ? "未満" : "以上");
                const std::string value = ExamValueText(e.Exam.ExamType, shown);

                Skin.Base->Playing.Font.ExamName.Draw(
                    { Skin.Base->Playing.Config.ExamNamePos.X, Skin.Base->Playing.Config.ExamNamePos.Y + y },
                    gfx::Rgb(255, 255, 255), gfx::Rgb(0, 0, 0),
                    GetStrlenCached(name, Skin.Base->Playing.Font.ExamName.Handle), name);
                Skin.Base->Playing.Font.ExamVal.Draw(
                    { Skin.Base->Playing.Config.ExamValPos.X, Skin.Base->Playing.Config.ExamValPos.Y + y },
                    color, gfx::Rgb(0, 0, 0),
                    GetStrlenCached(value, Skin.Base->Playing.Font.ExamVal.Handle), value);
            }
        }
    }

#ifdef __ANDROID__
    if (!IsMulti) {
        Skin.Base->Playing.Image.Back.Draw({});
        if ((Config.TrainingMode && !Chart.IsDanMode()) || Config.PauseDisplay) {
            Skin.Base->Playing.Image.Pause.Draw({});
        }
    }
#endif

    if (IsMulti && Online.StartPending) {
        const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(Online.StartAt - std::chrono::steady_clock::now()).count();
        const std::string text = "まもなく開始 " + std::to_string(std::max<int64_t>(0, (remain + 999) / 1000));
        Skin.Base->Playing.Font.Title.Draw(
            { Skin.Info.Resolution.X * 0.5f, Skin.Info.Resolution.Y * 0.5f },
            gfx::Rgb(255, 255, 255), gfx::Rgb(0, 0, 0),
            GetStrlenCached(text, Skin.Base->Playing.Font.Title.Handle) / 2, text);
    }

    const float keyMapTop=DrawKeyMap();
    if (Calib.Active) {
        const FontData& sfont = ConfigSmallFont();
        const float helpY=std::min(Skin.Info.Resolution.Y-sfont.Size*2.2f,keyMapTop-sfont.Size*.5f-8);
        UIText(sfont, 16, helpY, "オフセット調整: クリック音に合わせてドンを叩いてください (Esc: やめる)", gfx::Rgb(255, 220, 90));
    }
    else if (Editor.Testing) {
        const FontData& sfont = ConfigSmallFont();
        const float helpY=std::min(Skin.Info.Resolution.Y-sfont.Size*2.2f,keyMapTop-sfont.Size*.5f-8);
        UIText(sfont, 16, helpY, std::string("テストプレイ  オート: ") + (Config.AutoPlay ? "ON" : "OFF") + (Config.JiroChartMode ? "  次郎形式" : "") + (Config.PauseDisplay ? "  (F1: 切り替え / Esc: ポーズ)" : "  (F1: 切り替え / Esc: 編集に戻る)"), gfx::Rgb(255, 220, 90));
    }
    // スコアメーター: 画面の中央・最下部
    if (Config.ScoreMeter && !IsMulti) {
        const float width = std::min(360.0f, Skin.Info.Resolution.X - 32.0f);
        const HitErrorSummary summary = SummarizeHitErrors(HitStats.Play, HitErrorLimit());
        DrawHitErrorMeter(Skin.Info.Resolution.X * 0.5f, Skin.Info.Resolution.Y - 16.0f, width, &summary, true, nullptr);
    }

    PlayingPauseDraw();
}
