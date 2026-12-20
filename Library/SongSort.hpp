#pragma once
// 選曲の並べ替え。Game に依存しない (単体で試せる)。
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <optional>
#include <vector>

namespace songsort {

    enum class Order { Standard, LevelAsc, LevelDesc, BpmAsc, BpmDesc, ClearAsc, ClearDesc, RecentDesc, RecentAsc, Count };

    // 設定ファイルの値 (範囲外なら標準)
    inline Order FromInt(int value) {
        return value >= 0 && value < (int)Order::Count ? (Order)value : Order::Standard;
    }

    inline const char* Name(Order order) {
        static const char* names[] = {
            "標準", "レベル (低い順)", "レベル (高い順)", "BPM (遅い順)", "BPM (速い順)",
            "クリア状況 (まだの曲から)", "クリア状況 (良い順)", "最近遊んだ順", "しばらく遊んでいない順",
        };
        static_assert(std::size(names) == (size_t)Order::Count);
        return names[(size_t)FromInt((int)order)];
    }

    inline bool Descending(Order order) {
        return order == Order::LevelDesc || order == Order::BpmDesc || order == Order::ClearDesc || order == Order::RecentDesc;
    }

    // keys の順に並べた時の元の番号。値が無い譜面 (レベルの無いコース・遊んだことが無い曲など) は昇順・降順のどちらでも最後。
    // 同じ値のものは元の並びのまま
    inline std::vector<size_t> Arrange(const std::vector<std::optional<double>>& keys, bool descending) {
        std::vector<size_t> index(keys.size());
        std::iota(index.begin(), index.end(), (size_t)0);
        auto valid = [&](size_t i) { return keys[i] && !std::isnan(*keys[i]); };
        std::ranges::stable_sort(index, [&](size_t a, size_t b) {
            const bool va = valid(a), vb = valid(b);
            if (va != vb) { return va; }
            if (!va) { return false; }
            return descending ? *keys[a] > *keys[b] : *keys[a] < *keys[b];
            });
        return index;
    }
}
