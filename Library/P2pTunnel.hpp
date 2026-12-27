#pragma once
// ポートを開けずに遊ぶための通り道。P2P サービス (EOS など) の小さなパケットの上に、今の TCP の接続をそのまま通す。
//
//   参加者のゲーム ─TCP(この PC の中)─ P2pTunnel ─P2P のパケット─ P2pTunnel ─TCP(この PC の中)─ サーバー
//
// 流れるのは Net.hpp で暗号化済みのデータなので、中継するサーバーからも中身は見えない。
// P2P サービスの SDK はスレッドセーフではないため、すべて 1 つのスレッドから呼ぶ (待たずに戻る)。
// パケットは順番どおりに必ず届く送り方 (EOS なら ReliableOrdered) で送ること。
#include "Net.hpp"
#include <map>
#include <memory>
#ifndef _WIN32
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace fasnet {

    // P2P サービスの側。相手は文字列の ID (EOS なら Product User ID) で表す
    struct PacketLink {
        virtual ~PacketLink() = default;
        virtual size_t MaxPacketSize() const = 0;
        virtual bool Send(const std::string& peer, std::span<const uint8_t> packet) = 0;    // 送信待ちがいっぱいなら false (後で送り直す)
    };

    class P2pTunnel {
    public:
        static constexpr size_t MaxStreams = 16;                        // サーバー側で受け付ける相手の数
        static constexpr size_t MaxBuffered = 64u * 1024 * 1024;        // 受け取ったのに渡せていない量の上限
        static constexpr size_t PumpBytes = 256 * 1024;                 // 1 回の Pump で 1 本から読む量 (ほかの相手を待たせない)
        // 届いたと分かる前に送ってよい量。P2P サービスは際限なく預かるので、これが無いと曲を送る間、後の小さなメッセージが何十秒も待たされる
        static constexpr size_t WindowBytes = 64 * 1024;
        static constexpr size_t AckBytes = 16 * 1024;                   // これだけ渡すごとに、届いたことを知らせる
        static constexpr auto DrainTime = std::chrono::seconds(2);

        explicit P2pTunnel(PacketLink& link) : m_Link(link) {}
        ~P2pTunnel() {
            for (auto& [key, stream] : m_Streams) { CloseSocket(stream.Sock); }
            CloseSocket(m_Listener);
        }
        P2pTunnel(const P2pTunnel&) = delete;
        P2pTunnel& operator=(const P2pTunnel&) = delete;

        // サーバー側: 届いた接続を、この PC のサーバーへつなぐ
        void Serve(uint16_t serverport) { m_ServerPort = serverport; }

        // 参加者側: この PC の中だけで待ち受け、つながったら host へ通す。返すポートへゲームからつなぐ (失敗は 0)
        uint16_t Listen(std::string host) {
            CloseSocket(m_Listener);
            m_Host = std::move(host);
            m_Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in addr = Loopback(0);
            SockLen size = sizeof(addr);
            if (m_Listener == Invalid || !SetNonBlocking(m_Listener)
                || bind(m_Listener, reinterpret_cast<sockaddr*>(&addr), size) != 0 || listen(m_Listener, 4) != 0
                || getsockname(m_Listener, reinterpret_cast<sockaddr*>(&addr), &size) != 0) {
                CloseSocket(m_Listener);
                return 0;
            }
            return ntohs(addr.sin_port);
        }

        void OnPacket(const std::string& peer, std::span<const uint8_t> packet) {
            if (packet.size() < HeaderSize) { return; }
            const Kind kind = (Kind)packet[0];
            const uint32_t id = crypto::LoadLE32(packet.data() + 1);
            const auto data = packet.subspan(HeaderSize);
            const Key key{ peer, id };
            auto it = m_Streams.find(key);
            if (kind == Kind::Open) {
                if (m_ServerPort == 0 || it != m_Streams.end()) { return; }
                Drop(peer);         // つなぎ直した相手の、前の接続が残っていれば切る
                const Socket sock = m_Streams.size() < MaxStreams ? ConnectServer() : Invalid;
                if (sock == Invalid) { SendControl(peer, Kind::Close, id); return; }
                m_Streams[key].Sock = sock;
            }
            else if (it == m_Streams.end()) {
                if (kind == Kind::Data) { SendControl(peer, Kind::Close, id); }     // もう無い接続
            }
            else if (kind == Kind::Data) {
                Stream& stream = it->second;
                if (stream.PeerClosed || stream.Incoming.size() - stream.Written + data.size() > MaxBuffered) { stream.Broken = true; return; }
                stream.Incoming.insert(stream.Incoming.end(), data.begin(), data.end());
            }
            else if (kind == Kind::Ack && data.size() == 4) {
                it->second.InFlight -= std::min<size_t>(it->second.InFlight, crypto::LoadLE32(data.data()));
            }
            else if (kind == Kind::Close) {
                it->second.PeerClosed = true;       // 先に届いた分を渡し終えてから閉じる (参加を断られた理由などを失わない)
                it->second.Deadline = std::chrono::steady_clock::now() + DrainTime;
            }
        }

        // P2P の接続そのものが切れた
        void OnDisconnected(const std::string& peer) { Drop(peer); }

        // 送れるもの・渡せるものを進める。何か進んだら true (続けて呼ぶとよい)
        bool Pump() {
            bool moved = Accept();
            for (auto it = m_Streams.begin(); it != m_Streams.end();) {
                Stream& stream = it->second;
                moved |= Deliver(stream);
                SendAck(it->first, stream);
                moved |= Collect(it->first, stream);
                if (stream.Broken && !stream.PeerClosed && !stream.CloseSent) {
                    // 残りを送り終えてから、閉じたことを知らせる
                    if (stream.Outgoing.empty()) { stream.CloseSent = SendControl(it->first.Peer, Kind::Close, it->first.Id); }
                    if (!stream.CloseSent) { ++it; continue; }
                }
                if (stream.Broken) {
                    CloseSocket(stream.Sock);
                    it = m_Streams.erase(it);
                    moved = true;
                    continue;
                }
                ++it;
            }
            return moved;
        }

        size_t StreamCount() const { return m_Streams.size(); }

    private:
#ifdef _WIN32
        using Socket = SOCKET;
        using SockLen = int;
        static constexpr Socket Invalid = INVALID_SOCKET;
        static constexpr int SendFlags = 0;
        static void CloseSocket(Socket& s) { if (s != Invalid) { closesocket(s); s = Invalid; } }
        static bool SetNonBlocking(Socket s) { u_long on = 1; return ioctlsocket(s, FIONBIO, &on) == 0; }
        static bool WouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
        static constexpr int ShutSend = SD_SEND;
#else
        using Socket = int;
        using SockLen = socklen_t;
        static constexpr Socket Invalid = -1;
        static constexpr int SendFlags = MSG_NOSIGNAL;
        static void CloseSocket(Socket& s) { if (s != Invalid) { ::close(s); s = Invalid; } }
        static bool SetNonBlocking(Socket s) { return fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK) == 0; }
        static bool WouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
        static constexpr int ShutSend = SHUT_WR;
#endif
        enum class Kind : uint8_t { Open = 1, Data = 2, Close = 3, Ack = 4 };
        static constexpr size_t HeaderSize = 5;     // Kind(1) + 接続の番号(4)

        struct Key {
            std::string Peer;
            uint32_t Id = 0;        // つなぎ直した時に、前の接続のデータと混ざらないようにする
            auto operator<=>(const Key&) const = default;
        };
        struct Stream {
            Socket Sock = Invalid;
            std::vector<uint8_t> Incoming;      // 相手から届き、ソケットへ渡す分
            size_t Written = 0;
            std::vector<uint8_t> Outgoing;      // ソケットから読み、送信待ちがいっぱいで送れていないパケット
            size_t InFlight = 0;                // 送って、まだ届いたと分かっていない量
            size_t Unreported = 0;              // ソケットへ渡して、まだ相手に知らせていない量
            bool Opened = true;                 // 参加者側: Open を送ったか
            bool PeerClosed = false, HalfClosed = false, Broken = false, CloseSent = false;
            std::chrono::steady_clock::time_point Deadline{};
        };

        static sockaddr_in Loopback(uint16_t port) {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(port);
            return addr;
        }
        static void Prepare(Socket s) {
            SetNonBlocking(s);
            const int on = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
        }
        Socket ConnectServer() const {
            Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == Invalid) { return s; }
            const sockaddr_in addr = Loopback(m_ServerPort);
            if (connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) { CloseSocket(s); return s; }   // この PC の中なのですぐ終わる
            Prepare(s);
            return s;
        }

        std::vector<uint8_t> MakePacket(Kind kind, uint32_t id) const {
            std::vector<uint8_t> packet(HeaderSize);
            packet[0] = (uint8_t)kind;
            crypto::StoreLE32(packet.data() + 1, id);
            return packet;
        }
        bool SendControl(const std::string& peer, Kind kind, uint32_t id) { return m_Link.Send(peer, MakePacket(kind, id)); }

        void SendAck(const Key& key, Stream& stream) {
            if (stream.Unreported < AckBytes || stream.PeerClosed) { return; }
            std::vector<uint8_t> packet = MakePacket(Kind::Ack, key.Id);
            packet.resize(HeaderSize + 4);
            crypto::StoreLE32(packet.data() + HeaderSize, (uint32_t)stream.Unreported);
            if (m_Link.Send(key.Peer, packet)) { stream.Unreported = 0; }
        }

        void Drop(const std::string& peer) {
            std::erase_if(m_Streams, [&](auto& item) {
                if (item.first.Peer != peer) { return false; }
                CloseSocket(item.second.Sock);
                return true;
            });
        }

        bool Accept() {
            if (m_Listener == Invalid) { return false; }
            const Socket s = accept(m_Listener, nullptr, nullptr);
            if (s == Invalid) { return false; }
            Prepare(s);
            uint32_t id = 0;
            crypto::RandomBytes(reinterpret_cast<uint8_t*>(&id), sizeof(id));
            Drop(m_Host);
            Stream& stream = m_Streams[{ m_Host, id }];
            stream.Sock = s;
            stream.Opened = false;
            return true;
        }

        // 相手 → ソケット
        bool Deliver(Stream& stream) {
            bool moved = false;
            while (!stream.Broken && stream.Written < stream.Incoming.size()) {
                const int size = (int)std::min<size_t>(stream.Incoming.size() - stream.Written, PumpBytes);
                const int n = (int)send(stream.Sock, reinterpret_cast<const char*>(stream.Incoming.data() + stream.Written), size, SendFlags);
                if (n <= 0) {
                    if (n == 0 || !WouldBlock()) { stream.Broken = true; }
                    break;
                }
                stream.Written += n;
                stream.Unreported += n;
                moved = true;
            }
            if (stream.Written == stream.Incoming.size()) { stream.Incoming.clear(); stream.Written = 0; }
            else if (stream.Written >= PumpBytes) {
                stream.Incoming.erase(stream.Incoming.begin(), stream.Incoming.begin() + stream.Written);
                stream.Written = 0;
            }
            if (stream.PeerClosed) {
                // すぐ閉じると、渡したばかりのデータが読まれる前に捨てられることがある。相手が閉じるまで少し待つ
                if (stream.Incoming.empty() && !stream.HalfClosed) { shutdown(stream.Sock, ShutSend); stream.HalfClosed = true; }
                if (std::chrono::steady_clock::now() >= stream.Deadline) { stream.Broken = true; }
            }
            return moved;
        }

        // ソケット → 相手
        bool Collect(const Key& key, Stream& stream) {
            if (!stream.Opened) {
                if (!SendControl(key.Peer, Kind::Open, key.Id)) { return false; }
                stream.Opened = true;
            }
            bool moved = false;
            const size_t room = m_Link.MaxPacketSize() - HeaderSize;
            for (size_t total = 0; total < PumpBytes;) {
                if (!stream.Outgoing.empty()) {
                    if (!m_Link.Send(key.Peer, stream.Outgoing)) { break; }    // いっぱいの間は読まない (送る側のサーバーやゲームも自然に待つ)
                    stream.InFlight += stream.Outgoing.size() - HeaderSize;
                    stream.Outgoing.clear();
                    moved = true;
                }
                if (stream.Broken) { break; }
                if (stream.InFlight >= WindowBytes && !stream.PeerClosed) { break; }       // 届くのを待つ
                std::vector<uint8_t> packet = MakePacket(Kind::Data, key.Id);
                packet.resize(HeaderSize + room);
                const int n = (int)recv(stream.Sock, reinterpret_cast<char*>(packet.data() + HeaderSize), (int)room, 0);
                if (n <= 0) {
                    if (n == 0 || !WouldBlock()) { stream.Broken = true; }
                    break;
                }
                total += n;
                if (stream.PeerClosed) { continue; }        // もう受け取る相手がいない
                packet.resize(HeaderSize + n);
                stream.Outgoing = std::move(packet);
            }
            return moved;
        }

        PacketLink& m_Link;
        uint16_t m_ServerPort = 0;
        std::string m_Host;
        Socket m_Listener = Invalid;
        std::map<Key, Stream> m_Streams;
    };
}
