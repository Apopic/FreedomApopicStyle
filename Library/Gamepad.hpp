#pragma once
// ゲームパッド・太鼓コントローラー (HID) のボタンを、キーボードのキーと同じ番号として扱う。
// 番号はキーボードが使わない範囲 (Windows の VK_GAMEPAD_* と同じ 0xC3～) を使うので、キーの割り当て・判定・メニューの処理をそのまま通る。
//   ボタン 1～16 / 十字キー (ハットスイッチ) の上下左右 / Z 軸の両側 (Xbox のコントローラーでは左右のトリガー)
// ここには機器から読んだ値を番号に直す部分だけを置く (Windows の読み取りは Input.hpp)。
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace gamepad {
    inline constexpr int FirstCode = 0xC3;
    inline constexpr int ButtonCount = 16;
    enum Code : int {
        Button1 = FirstCode,
        HatUp = FirstCode + ButtonCount, HatDown, HatLeft, HatRight,
        AxisMinus, AxisPlus,
        EndCode,
    };
    inline constexpr int CodeCount = EndCode - FirstCode;

    inline constexpr bool IsCode(int code) { return code >= FirstCode && code < EndCode; }
    inline constexpr uint32_t Bit(int code) { return IsCode(code) ? 1u << (code - FirstCode) : 0u; }

    // 設定の画面などに出す名前
    inline std::string Name(int code) {
        if (!IsCode(code)) { return {}; }
        switch (code) {
        case HatUp: return "Pad ↑";
        case HatDown: return "Pad ↓";
        case HatLeft: return "Pad ←";
        case HatRight: return "Pad →";
        case AxisMinus: return "Pad Z-";
        case AxisPlus: return "Pad Z+";
        default: return "Pad " + std::to_string(code - FirstCode + 1);
        }
    }

    // ボタンの番号 (HID の Usage。1 始まり) → ビット。16 より大きい番号は使わない
    inline constexpr uint32_t ButtonMask(unsigned usage) { return usage >= 1 && usage <= (unsigned)ButtonCount ? 1u << (usage - 1) : 0u; }

    // ハットスイッチ: index は論理最小値からの番号、count は向きの数 (8 方向か 4 方向)。範囲の外は「押していない」
    inline constexpr uint32_t HatMask(long index, long count) {
        if (count != 4 && count != 8) { count = 8; }
        if (index < 0 || index >= count) { return 0; }
        const long dir = count == 4 ? index * 2 : index;     // 0 = 上、時計回りに 45 度ずつ
        uint32_t mask = 0;
        if (dir == 7 || dir == 0 || dir == 1) { mask |= Bit(HatUp); }
        if (dir >= 1 && dir <= 3) { mask |= Bit(HatRight); }
        if (dir >= 3 && dir <= 5) { mask |= Bit(HatDown); }
        if (dir >= 5 && dir <= 7) { mask |= Bit(HatLeft); }
        return mask;
    }

    // 軸: 中央から 6 割倒すと押した扱い、3.5 割まで戻すと離した扱い (境目で震えないように)。held は今の状態
    inline constexpr uint32_t AxisMask(long value, long min, long max, uint32_t held) {
        if (max <= min) { return 0; }
        const double pos = ((double)(value - min) / (double)(max - min)) * 2.0 - 1.0;
        uint32_t mask = 0;
        if (pos < ((held & Bit(AxisMinus)) ? -0.35 : -0.6)) { mask |= Bit(AxisMinus); }
        if (pos > ((held & Bit(AxisPlus)) ? 0.35 : 0.6)) { mask |= Bit(AxisPlus); }
        return mask;
    }

    struct Change { int Code; bool Down; };

    // つないでいる機器ごとの状態。どれか 1 台で押していれば「押している」
    class State {
    public:
        // 1 台の今の状態を入れ、変わったボタンを out に足す (ほかの機器で押したままのボタンは「離した」にしない)
        void Update(uintptr_t device, uint32_t mask, std::vector<Change>& out) {
            const uint32_t before = Merged();
            m_Devices[device] = mask;
            Diff(before, out);
        }
        void Remove(uintptr_t device, std::vector<Change>& out) {
            const uint32_t before = Merged();
            m_Devices.erase(device);
            Diff(before, out);
        }
        void Clear(std::vector<Change>& out) {
            const uint32_t before = Merged();
            m_Devices.clear();
            Diff(before, out);
        }
        uint32_t Of(uintptr_t device) const {
            const auto it = m_Devices.find(device);
            return it != m_Devices.end() ? it->second : 0u;
        }
        uint32_t Merged() const {
            uint32_t mask = 0;
            for (const auto& [device, value] : m_Devices) { mask |= value; }
            return mask;
        }
    private:
        void Diff(uint32_t before, std::vector<Change>& out) const {
            const uint32_t now = Merged();
            for (int i = 0; i < CodeCount; ++i) {
                const uint32_t bit = 1u << i;
                if ((before ^ now) & bit) { out.push_back({ FirstCode + i, (now & bit) != 0 }); }
            }
        }
        std::map<uintptr_t, uint32_t> m_Devices;
    };
}
