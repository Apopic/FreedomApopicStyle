#pragma once
// ポートを開けずに遊ぶための「部屋」。Epic Online Services (EOS) を使い、部屋コードで相手を見つけて P2P でつなぐ。
//   ホスト: この PC で動いているサーバーを、部屋コードを知っている人に公開する
//   参加者: 部屋コードから、この PC の中の待ち受け (Port) を作る。ゲームはそこへ普通につなぐ
// 実装は Platform/EosRoom.cpp。EOS の SDK を入れずにビルドした時や、DLL が無い時は Available() が false になる
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace fasnet {

    // 部屋コード: 読み間違えやすい I O 0 1 を除いた 32 文字を 8 つ (40 ビット)。画面では ABCD-EFGH と書く
    inline constexpr std::string_view RoomCodeChars = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    inline constexpr size_t RoomCodeLength = 8;

    // 入力をそろえる (小文字・全角・区切りを許す)。正しくなければ空
    inline std::string NormalizeRoomCode(std::string_view text) {
        std::string code;
        for (size_t i = 0; i < text.size(); ++i) {
            unsigned char c = (unsigned char)text[i];
            if (c == 0xEF && i + 2 < text.size()) {         // 全角の英数字 (U+FF01～FF5E) は半角にする
                const unsigned cp = 0xF000u | ((unsigned char)text[i + 1] & 0x3Fu) << 6 | ((unsigned char)text[i + 2] & 0x3Fu);
                if (cp < 0xFF01 || cp > 0xFF5E) { return {}; }
                c = (unsigned char)(cp - 0xFEE0);
                i += 2;
            }
            if (c == '-' || c == ' ' || c == '\t' || c == '\r' || c == '\n') { continue; }
            if (c >= 'a' && c <= 'z') { c = (unsigned char)(c - 'a' + 'A'); }
            if (RoomCodeChars.find((char)c) == std::string_view::npos) { return {}; }
            code += (char)c;
        }
        return code.size() == RoomCodeLength ? code : std::string();
    }
    inline std::string FormatRoomCode(const std::string& code) {
        return code.size() == RoomCodeLength ? code.substr(0, 4) + "-" + code.substr(4) : code;
    }

    struct RelayStatus {
        enum class Phase { Idle, Starting, Ready, Failed };
        Phase State = Phase::Idle;
        std::string Code;           // 部屋コード (ホストは Ready になってから)
        std::string Error;          // Failed の理由
        uint16_t Port = 0;          // 参加者: ゲームからつなぐ、この PC の中のポート
        int Route = 0;              // 0: まだ, 1: 直接, 2: Epic の中継サーバー経由
    };

    class RelayRoom {
    public:
        RelayRoom();
        ~RelayRoom();               // 部屋を閉じ、Epic との接続を終える
        RelayRoom(const RelayRoom&) = delete;
        RelayRoom& operator=(const RelayRoom&) = delete;

        static bool Available();
        // どれもすぐ戻る。結果は Status で確かめる。初めて呼んだ時に Epic のサーバーへつなぐ
        void Host(uint16_t serverport);
        void Join(const std::string& code);
        void Leave();
        RelayStatus Status() const;

        // 確認用: 別の利用者としてつなぐ (同じ PC で 2 人分を試すため。この PC のデバイス ID を作り直す)
        void UseNewDeviceId();
        // 確認用: 直接はつながず、必ず Epic の中継サーバーを通す。Host / Join の前に呼ぶ
        void UseRelayOnly();

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
}
