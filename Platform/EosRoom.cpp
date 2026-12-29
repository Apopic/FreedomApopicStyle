#include "../Library/RelayRoom.hpp"

#if defined(FAS_EOS) && defined(_WIN32)
#include "../Library/P2pTunnel.hpp"
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <eos_sdk.h>
#include <eos_connect.h>
#include <eos_lobby.h>
#include <eos_p2p.h>

// DLL は使う時に読み込む (/DELAYLOAD)。無くてもゲームは起動できる
#pragma comment(lib, "EOSSDK-Win64-Shipping.lib")
#pragma comment(lib, "delayimp.lib")

namespace fasnet {
    namespace {
        using Clock = std::chrono::steady_clock;
        using Phase = RelayStatus::Phase;
        constexpr wchar_t DllName[] = L"dll\\EOSSDK-Win64-Shipping.dll";        // ゲームのフォルダから。EOS が使う Microsoft のランタイムも同じ所に置く

        std::wstring DllPath() {
            std::wstring path(1024, L'\0');
            path.resize(GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size()));
            return path.substr(0, path.find_last_of(L"\\/") + 1) + DllName;
        }

        // Epic のデベロッパー ポータルの値。ビルドの時に dependencies/EOS/credentials.txt をリソースとして入れる (Build/Eos.rc)
        struct Credentials {
            std::string Product, Sandbox, Deployment, Client, Secret;
            bool Valid() const { return !Product.empty() && !Sandbox.empty() && !Deployment.empty() && !Client.empty() && !Secret.empty(); }
        };
        Credentials LoadCredentials() {
            Credentials c;
            const HRSRC res = FindResourceW(nullptr, L"EOS_CREDENTIALS", MAKEINTRESOURCEW(10));     // RT_RCDATA
            const HGLOBAL data = res != nullptr ? LoadResource(nullptr, res) : nullptr;
            if (data == nullptr) { return c; }
            std::string_view text(static_cast<const char*>(LockResource(data)), SizeofResource(nullptr, res));
            while (!text.empty()) {
                const size_t end = text.find('\n');
                std::string_view line = text.substr(0, end);
                text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
                const size_t eq = line.find('=');
                if (line.empty() || line[0] == '#' || eq == std::string_view::npos) { continue; }
                auto trim = [](std::string_view s) {
                    while (!s.empty() && (unsigned char)s.front() <= ' ') { s.remove_prefix(1); }
                    while (!s.empty() && (unsigned char)s.back() <= ' ') { s.remove_suffix(1); }
                    return s;
                };
                const std::string_view key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
                if (key == "ProductId") { c.Product = value; }
                else if (key == "SandboxId") { c.Sandbox = value; }
                else if (key == "DeploymentId") { c.Deployment = value; }
                else if (key == "ClientId") { c.Client = value; }
                else if (key == "ClientSecret") { c.Secret = value; }
            }
            return c;
        }

        // 部屋コードから、Epic に登録する部屋の ID と、P2P の合言葉を別々に作る。コードそのものは Epic へ送らない
        std::string Derive(const char* purpose, const std::string& code) {
            const std::string text = std::string("FreedomApopicStyle ") + purpose + ":" + code;
            const auto hash = crypto::Sha256::Hash({ reinterpret_cast<const uint8_t*>(text.data()), text.size() });
            std::string hex;
            for (size_t i = 0; i < 16; ++i) {
                hex += "0123456789abcdef"[hash[i] >> 4];
                hex += "0123456789abcdef"[hash[i] & 15];
            }
            return hex;
        }
        std::string NewRoomCode() {
            uint8_t bytes[RoomCodeLength]{};
            if (!crypto::RandomBytes(bytes, sizeof(bytes))) { return {}; }
            std::string code;
            for (const uint8_t b : bytes) { code += RoomCodeChars[b % RoomCodeChars.size()]; }
            return code;
        }

        std::string ToText(EOS_ProductUserId id) {
            char buf[EOS_PRODUCTUSERID_MAX_LENGTH + 1]{};
            int32_t size = sizeof(buf);
            return EOS_ProductUserId_ToString(id, buf, &size) == EOS_EResult::EOS_Success ? std::string(buf) : std::string();
        }
        std::string Reason(const char* what, EOS_EResult result) {
            const char* why = "";
            switch (result) {
            case EOS_EResult::EOS_NoConnection:
            case EOS_EResult::EOS_TimedOut: why = ": インターネットにつながっていないか、Epic のサーバーが応答しません"; break;
            case EOS_EResult::EOS_TooManyRequests: why = ": 短い時間に試しすぎています。1 分ほど待ってください"; break;
            default: break;
            }
            return std::string(what) + why + " (" + EOS_EResult_ToString(result) + ")";
        }

        // 1 回だけ呼ばれるコールバック。EOS_Platform_Tick の中 (= 同じスレッド) から呼ばれる
        template <class Info> using Handler = std::function<void(const Info&)>;
        template <class Info> void* Once(Handler<Info> f) { return new Handler<Info>(std::move(f)); }
        template <class Info> void EOS_CALL OnDone(const Info* info) {
            if (!EOS_EResult_IsOperationComplete(info->ResultCode)) { return; }     // SDK が再試行している途中
            const std::unique_ptr<Handler<Info>> f(static_cast<Handler<Info>*>(info->ClientData));
            (*f)(*info);
        }
    }

    struct RelayRoom::Impl : PacketLink {
        enum class Job { None, Host, Join, Leave };

        // ---- ゲームのスレッドと共有するもの
        mutable std::mutex Mutex;
        std::condition_variable Wake;
        RelayStatus Shared;
        Job NextJob = Job::None;
        uint16_t NextPort = 0;
        std::string NextCode;
        bool Stop = false;
        std::atomic_bool NewDevice = false, RelayOnly = false;
        std::thread Thread;

        // ---- ここから下は専用のスレッドだけが触る (SDK はスレッドセーフではない)
        EOS_HPlatform Platform = nullptr;
        EOS_HConnect Connect = nullptr;
        EOS_HLobby Lobby = nullptr;
        EOS_HP2P P2p = nullptr;
        EOS_ProductUserId Me = nullptr;
        bool LoggingIn = false;
        uint32_t Generation = 0;            // 部屋を変えるたびに増やす。前の部屋の結果が遅れて届いても使わない
        bool Hosting = false;
        uint16_t ServerPort = 0;
        std::string Code;
        std::string LobbyId;                // 作った部屋 (空なら無い)
        bool LobbyBusy = false;
        Clock::time_point LobbyRetry{}, Deadline{};
        EOS_P2P_SocketId Socket{};
        EOS_NotificationId OnRequest = EOS_INVALID_NOTIFICATIONID, OnClosed = EOS_INVALID_NOTIFICATIONID, OnOpened = EOS_INVALID_NOTIFICATIONID;
        std::map<std::string, EOS_ProductUserId> Peers;
        std::unique_ptr<P2pTunnel> Tunnel;

        void Publish(const std::function<void(RelayStatus&)>& change) {
            std::lock_guard lock(Mutex);
            if (NextJob == Job::None) { change(Shared); }       // 次の指示が来ていれば、前の部屋の状態で上書きしない
        }
        void Fail(const std::string& reason) {
            Publish([&](RelayStatus& s) { s = RelayStatus(); s.State = Phase::Failed; s.Error = reason; });
            CloseRoom();
        }

        void Request(Job job, uint16_t port, std::string code) {
            {
                std::lock_guard lock(Mutex);
                NextJob = job;
                NextPort = port;
                NextCode = std::move(code);
                Shared = RelayStatus();
                if (job != Job::Leave) { Shared.State = Phase::Starting; }
                if (!Thread.joinable()) {
                    if (job == Job::Leave) { NextJob = Job::None; return; }     // まだ一度も使っていない
                    Thread = std::thread([this] { Run(); });
                }
            }
            Wake.notify_all();
        }

        // ---------------------------------------------------------------- 準備とログイン
        bool CreatePlatform() {
            if (Platform != nullptr) { return true; }
            static bool initialized = false;            // EOS_Initialize はプロセスで 1 回だけ
            if (LoadLibraryExW(DllPath().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) == nullptr) {
                Fail("dll フォルダの EOSSDK-Win64-Shipping.dll を読み込めません (Microsoft Visual C++ 再頒布可能パッケージ (x64) を入れると直ることがあります)");
                return false;
            }
            if (!initialized) {
                EOS_InitializeOptions options{};
                options.ApiVersion = EOS_INITIALIZE_API_LATEST;
                options.ProductName = "FreedomApopicStyle";
                options.ProductVersion = "1.0";
                const EOS_EResult result = EOS_Initialize(&options);
                if (result != EOS_EResult::EOS_Success) { Fail(Reason("EOS を準備できませんでした", result)); return false; }
                initialized = true;
            }
            const Credentials c = LoadCredentials();
            EOS_Platform_Options options{};
            options.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
            options.ProductId = c.Product.c_str();
            options.SandboxId = c.Sandbox.c_str();
            options.DeploymentId = c.Deployment.c_str();
            options.ClientCredentials = { c.Client.c_str(), c.Secret.c_str() };
            options.Flags = EOS_PF_DISABLE_OVERLAY | EOS_PF_DISABLE_SOCIAL_OVERLAY;
            Platform = EOS_Platform_Create(&options);
            if (Platform == nullptr) { Fail(std::string("EOS を準備できませんでした (認証情報が正しくありません)")); return false; }
            Connect = EOS_Platform_GetConnectInterface(Platform);
            Lobby = EOS_Platform_GetLobbyInterface(Platform);
            P2p = EOS_Platform_GetP2PInterface(Platform);

            if (RelayOnly) {
                EOS_P2P_SetRelayControlOptions relay{ EOS_P2P_SETRELAYCONTROL_API_LATEST, EOS_ERelayControl::EOS_RC_ForceRelays };
                EOS_P2P_SetRelayControl(P2p, &relay);
            }
            EOS_Connect_AddNotifyAuthExpirationOptions expire{ EOS_CONNECT_ADDNOTIFYAUTHEXPIRATION_API_LATEST };
            EOS_Connect_AddNotifyAuthExpiration(Connect, &expire, this, [](const EOS_Connect_AuthExpirationCallbackInfo* i) {
                static_cast<Impl*>(i->ClientData)->Login();       // 1 時間ごとの期限の前に更新する
            });
            EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions member{ EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST };
            EOS_Lobby_AddNotifyLobbyMemberStatusReceived(Lobby, &member, this, [](const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo* i) {
                Impl& self = *static_cast<Impl*>(i->ClientData);
                const bool gone = i->CurrentStatus == EOS_ELobbyMemberStatus::EOS_LMS_CLOSED || (i->TargetUserId == self.Me
                    && (i->CurrentStatus == EOS_ELobbyMemberStatus::EOS_LMS_DISCONNECTED || i->CurrentStatus == EOS_ELobbyMemberStatus::EOS_LMS_KICKED));
                if (gone && i->LobbyId != nullptr && self.LobbyId == i->LobbyId) { self.LobbyId.clear(); }     // 回線が一度切れた。同じコードで作り直す
            });
            return true;
        }

        void LoginFailed(EOS_EResult result) {
            LoggingIn = false;
            if (Me != nullptr && Tunnel) { return; }        // 更新に失敗しただけ。つながっている間は続ける
            Fail(Reason("Epic のサーバーにログインできませんでした", result));
        }
        // デバイス ID (この PC の匿名の ID) でログインする。Epic のアカウントは要らない
        void Login() {
            if (LoggingIn) { return; }
            LoggingIn = true;
            if (NewDevice.exchange(false)) {
                EOS_Connect_DeleteDeviceIdOptions options{ EOS_CONNECT_DELETEDEVICEID_API_LATEST };
                EOS_Connect_DeleteDeviceId(Connect, &options, Once<EOS_Connect_DeleteDeviceIdCallbackInfo>([this](auto&) { CreateDevice(); }), OnDone<EOS_Connect_DeleteDeviceIdCallbackInfo>);
                return;
            }
            CreateDevice();
        }
        void CreateDevice() {
            EOS_Connect_CreateDeviceIdOptions options{ EOS_CONNECT_CREATEDEVICEID_API_LATEST, "Windows PC" };
            EOS_Connect_CreateDeviceId(Connect, &options, Once<EOS_Connect_CreateDeviceIdCallbackInfo>([this](auto& i) {
                if (i.ResultCode != EOS_EResult::EOS_Success && i.ResultCode != EOS_EResult::EOS_DuplicateNotAllowed) { LoginFailed(i.ResultCode); return; }
                EOS_Connect_Credentials credentials{ EOS_CONNECT_CREDENTIALS_API_LATEST, nullptr, EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN };
                EOS_Connect_UserLoginInfo info{ EOS_CONNECT_USERLOGININFO_API_LATEST, "Player" };     // ゲーム内の名前は送らない
                EOS_Connect_LoginOptions login{ EOS_CONNECT_LOGIN_API_LATEST, &credentials, &info };
                EOS_Connect_Login(Connect, &login, Once<EOS_Connect_LoginCallbackInfo>([this](auto& r) {
                    if (r.ResultCode == EOS_EResult::EOS_Success) { LoggedIn(r.LocalUserId); return; }
                    if (r.ResultCode != EOS_EResult::EOS_InvalidUser || r.ContinuanceToken == nullptr) { LoginFailed(r.ResultCode); return; }
                    EOS_Connect_CreateUserOptions create{ EOS_CONNECT_CREATEUSER_API_LATEST, r.ContinuanceToken };       // 初めての PC
                    EOS_Connect_CreateUser(Connect, &create, Once<EOS_Connect_CreateUserCallbackInfo>([this](auto& u) {
                        if (u.ResultCode == EOS_EResult::EOS_Success) { LoggedIn(u.LocalUserId); }
                        else { LoginFailed(u.ResultCode); }
                    }), OnDone<EOS_Connect_CreateUserCallbackInfo>);
                }), OnDone<EOS_Connect_LoginCallbackInfo>);
            }), OnDone<EOS_Connect_CreateDeviceIdCallbackInfo>);
        }
        void LoggedIn(EOS_ProductUserId id) {
            LoggingIn = false;
            Me = id;
            if (!Code.empty() && !Tunnel) { OpenRoom(); }
        }

        // ---------------------------------------------------------------- 部屋
        void OpenRoom() {
            if (Hosting) { StartTunnel(); Tunnel->Serve(ServerPort); CreateLobby(); return; }
            EOS_Lobby_CreateLobbySearchOptions options{ EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST, 1 };
            EOS_HLobbySearch search = nullptr;
            EOS_EResult result = EOS_Lobby_CreateLobbySearch(Lobby, &options, &search);
            const std::string id = Derive("room", Code);
            EOS_LobbySearch_SetLobbyIdOptions target{ EOS_LOBBYSEARCH_SETLOBBYID_API_LATEST, id.c_str() };
            if (result == EOS_EResult::EOS_Success) { result = EOS_LobbySearch_SetLobbyId(search, &target); }
            if (result != EOS_EResult::EOS_Success) {
                if (search != nullptr) { EOS_LobbySearch_Release(search); }
                Fail(Reason("部屋を探せませんでした", result));
                return;
            }
            EOS_LobbySearch_FindOptions find{ EOS_LOBBYSEARCH_FIND_API_LATEST, Me };
            EOS_LobbySearch_Find(search, &find, Once<EOS_LobbySearch_FindCallbackInfo>([this, search, gen = Generation](auto& i) {
                EOS_ProductUserId host = nullptr;
                EOS_LobbySearch_CopySearchResultByIndexOptions first{ EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST, 0 };
                EOS_HLobbyDetails details = nullptr;
                if (i.ResultCode == EOS_EResult::EOS_Success && EOS_LobbySearch_CopySearchResultByIndex(search, &first, &details) == EOS_EResult::EOS_Success) {
                    EOS_LobbyDetails_GetLobbyOwnerOptions owner{ EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST };
                    host = EOS_LobbyDetails_GetLobbyOwner(details, &owner);
                    EOS_LobbyDetails_Release(details);
                }
                EOS_LobbySearch_Release(search);
                if (gen != Generation) { return; }
                if (i.ResultCode != EOS_EResult::EOS_Success && i.ResultCode != EOS_EResult::EOS_NotFound) { Fail(Reason("部屋を探せませんでした", i.ResultCode)); }
                else if (host == nullptr) { Fail("部屋が見つかりません (部屋コードが違うか、ホストが部屋を閉じています)"); }
                else if (host == Me) { Fail("同じ PC の部屋には部屋コードで入れません (接続先に 127.0.0.1 を入力してください)"); }
                else { JoinHost(host); }
            }), OnDone<EOS_LobbySearch_FindCallbackInfo>);
        }
        void JoinHost(EOS_ProductUserId host) {
            const std::string peer = ToText(host);
            Peers[peer] = host;
            StartTunnel();
            const uint16_t port = Tunnel->Listen(peer);
            if (port == 0) { Fail("この PC の中の待ち受けを作れませんでした"); return; }
            Publish([&](RelayStatus& s) { s.State = Phase::Ready; s.Port = port; s.Code = Code; });
        }

        void CreateLobby() {
            const std::string id = Derive("room", Code);
            EOS_Lobby_CreateLobbyOptions options{};
            options.ApiVersion = EOS_LOBBY_CREATELOBBY_API_LATEST;
            options.LocalUserId = Me;
            options.MaxLobbyMembers = 2;                    // 部屋を見つけるためだけに使う。参加者はロビーには入らない
            options.PermissionLevel = EOS_ELobbyPermissionLevel::EOS_LPL_JOINVIAPRESENCE;       // 一覧の検索には出ない。ID を知っている人だけが見つけられる
            options.BucketId = "fas";
            options.bDisableHostMigration = EOS_TRUE;
            options.LobbyId = id.c_str();
            options.bEnableJoinById = EOS_TRUE;
            LobbyBusy = true;
            EOS_Lobby_CreateLobby(Lobby, &options, Once<EOS_Lobby_CreateLobbyCallbackInfo>([this, gen = Generation](auto& i) {
                const bool current = gen == Generation;
                if (current) { LobbyBusy = false; }
                if (i.ResultCode == EOS_EResult::EOS_Success) {
                    if (!current) { DestroyLobby(i.LobbyId); return; }
                    LobbyId = i.LobbyId;
                    Publish([&](RelayStatus& s) { s.State = Phase::Ready; s.Code = Code; });
                }
                else if (current) {
                    if (Status().State != Phase::Ready) { Fail(Reason("部屋を作れませんでした", i.ResultCode)); return; }
                    LobbyRetry = Clock::now() + std::chrono::seconds(10);        // 作り直しに失敗した。つながっている人はそのまま遊べる
                }
            }), OnDone<EOS_Lobby_CreateLobbyCallbackInfo>);
        }
        void DestroyLobby(const char* id) {
            EOS_Lobby_DestroyLobbyOptions options{ EOS_LOBBY_DESTROYLOBBY_API_LATEST, Me, id };
            ++Destroying;
            EOS_Lobby_DestroyLobby(Lobby, &options, Once<EOS_Lobby_DestroyLobbyCallbackInfo>([this](auto&) { --Destroying; }), OnDone<EOS_Lobby_DestroyLobbyCallbackInfo>);
        }
        int Destroying = 0;

        void StartTunnel() {
            Tunnel = std::make_unique<P2pTunnel>(*this);
            Socket = { EOS_P2P_SOCKETID_API_LATEST };
            const std::string name = Derive("p2p", Code);
            std::copy_n(name.c_str(), std::min(name.size() + 1, sizeof(Socket.SocketName)), Socket.SocketName);
            Socket.SocketName[sizeof(Socket.SocketName) - 1] = '\0';

            if (Hosting) {
                // 合言葉 (ソケットの名前) が合う相手だけを受け入れる
                EOS_P2P_AddNotifyPeerConnectionRequestOptions request{ EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST, Me, &Socket };
                OnRequest = EOS_P2P_AddNotifyPeerConnectionRequest(P2p, &request, this, [](const EOS_P2P_OnIncomingConnectionRequestInfo* i) {
                    Impl& self = *static_cast<Impl*>(i->ClientData);
                    if (!self.IsMySocket(i->SocketId) || self.Peers.size() >= P2pTunnel::MaxStreams) { return; }
                    EOS_P2P_AcceptConnectionOptions accept{ EOS_P2P_ACCEPTCONNECTION_API_LATEST, self.Me, i->RemoteUserId, &self.Socket };
                    if (EOS_P2P_AcceptConnection(self.P2p, &accept) == EOS_EResult::EOS_Success) { self.Peers[ToText(i->RemoteUserId)] = i->RemoteUserId; }
                });
            }
            EOS_P2P_AddNotifyPeerConnectionEstablishedOptions opened{ EOS_P2P_ADDNOTIFYPEERCONNECTIONESTABLISHED_API_LATEST, Me, &Socket };
            OnOpened = EOS_P2P_AddNotifyPeerConnectionEstablished(P2p, &opened, this, [](const EOS_P2P_OnPeerConnectionEstablishedInfo* i) {
                Impl& self = *static_cast<Impl*>(i->ClientData);
                if (!self.IsMySocket(i->SocketId)) { return; }
                self.Publish([&](RelayStatus& s) { s.Route = i->NetworkType == EOS_ENetworkConnectionType::EOS_NCT_RelayedConnection ? 2 : 1; });
            });
            EOS_P2P_AddNotifyPeerConnectionClosedOptions closed{ EOS_P2P_ADDNOTIFYPEERCONNECTIONCLOSED_API_LATEST, Me, &Socket };
            OnClosed = EOS_P2P_AddNotifyPeerConnectionClosed(P2p, &closed, this, [](const EOS_P2P_OnRemoteConnectionClosedInfo* i) {
                Impl& self = *static_cast<Impl*>(i->ClientData);
                if (!self.IsMySocket(i->SocketId) || !self.Tunnel) { return; }
                const std::string peer = ToText(i->RemoteUserId);
                if (self.Hosting) { self.Tunnel->OnDisconnected(peer); self.Peers.erase(peer); return; }
                self.Lost = i->Reason == EOS_EConnectionClosedReason::EOS_CCR_ClosedByPeer ? "ホストが部屋を閉じました"
                    : "ホストとつながらないか、接続が切れました (回線が UDP を通さないか、PC の時計がずれている可能性があります)";
                self.Publish([&](RelayStatus& s) { s = RelayStatus(); s.State = Phase::Failed; s.Error = self.Lost; });      // 切る前に理由を知らせる
                self.Tunnel->OnDisconnected(peer);
            });
        }
        std::string Lost;       // 参加者: P2P が切れた理由。コールバックの中では片付けず、次の Step で閉じる

        bool IsMySocket(const EOS_P2P_SocketId* id) const { return id != nullptr && std::string_view(id->SocketName) == Socket.SocketName; }

        void CloseRoom() {
            ++Generation;
            if (Tunnel) {
                // 退出したことが相手に届くよう、残りを少しだけ送る
                for (int i = 0; i < 5; ++i) { Tunnel->Pump(); EOS_Platform_Tick(Platform); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
                Tunnel.reset();
                if (OnRequest != EOS_INVALID_NOTIFICATIONID) { EOS_P2P_RemoveNotifyPeerConnectionRequest(P2p, OnRequest); }
                EOS_P2P_RemoveNotifyPeerConnectionEstablished(P2p, OnOpened);
                EOS_P2P_RemoveNotifyPeerConnectionClosed(P2p, OnClosed);
                OnRequest = OnOpened = OnClosed = EOS_INVALID_NOTIFICATIONID;
                EOS_P2P_CloseConnectionsOptions options{ EOS_P2P_CLOSECONNECTIONS_API_LATEST, Me, &Socket };
                EOS_P2P_CloseConnections(P2p, &options);
            }
            if (!LobbyId.empty()) { DestroyLobby(LobbyId.c_str()); LobbyId.clear(); }
            LobbyBusy = false;
            Peers.clear();
            Code.clear();
            Lost.clear();
        }

        // ---------------------------------------------------------------- P2P のパケット
        size_t MaxPacketSize() const override { return EOS_P2P_MAX_PACKET_SIZE; }
        bool Send(const std::string& peer, std::span<const uint8_t> packet) override {
            const auto it = Peers.find(peer);
            if (it == Peers.end()) { return true; }         // もういない相手
            EOS_P2P_SendPacketOptions options{};
            options.ApiVersion = EOS_P2P_SENDPACKET_API_LATEST;
            options.LocalUserId = Me;
            options.RemoteUserId = it->second;
            options.SocketId = &Socket;
            options.DataLengthBytes = (uint32_t)packet.size();
            options.Data = packet.data();
            options.bAllowDelayedDelivery = EOS_TRUE;
            options.Reliability = EOS_EPacketReliability::EOS_PR_ReliableOrdered;
            options.bDisableAutoAcceptConnection = Hosting ? EOS_TRUE : EOS_FALSE;
            return EOS_P2P_SendPacket(P2p, &options) != EOS_EResult::EOS_LimitExceeded;
        }
        bool Receive() {
            uint8_t data[EOS_P2P_MAX_PACKET_SIZE];
            EOS_P2P_ReceivePacketOptions options{ EOS_P2P_RECEIVEPACKET_API_LATEST, Me, sizeof(data), nullptr };
            int count = 0;
            for (; count < 1000; ++count) {
                EOS_ProductUserId peer = nullptr;
                EOS_P2P_SocketId socket{ EOS_P2P_SOCKETID_API_LATEST };
                uint8_t channel = 0;
                uint32_t size = 0;
                if (EOS_P2P_ReceivePacket(P2p, &options, &peer, &socket, &channel, data, &size) != EOS_EResult::EOS_Success) { break; }
                if (const std::string name = ToText(peer); IsMySocket(&socket) && Peers.contains(name)) { Tunnel->OnPacket(name, { data, size }); }
            }
            return count > 0;
        }

        // ---------------------------------------------------------------- 専用のスレッド
        RelayStatus Status() const { std::lock_guard lock(Mutex); return Shared; }

        void Start(Job job, uint16_t port, std::string code) {
            CloseRoom();
            if (job == Job::Leave) { return; }
            Hosting = job == Job::Host;
            ServerPort = port;
            Code = Hosting ? NewRoomCode() : std::move(code);
            Deadline = Clock::now() + std::chrono::seconds(30);
            if (Code.empty()) { Fail("乱数を作れませんでした"); return; }
            if (!CreatePlatform()) { return; }
            if (Me != nullptr && EOS_Connect_GetLoginStatus(Connect, Me) == EOS_ELoginStatus::EOS_LS_LoggedIn) { OpenRoom(); }
            else { Me = nullptr; Login(); }
        }

        void Run() {
            for (;;) {
                Job job;
                uint16_t port;
                std::string code;
                bool stop;
                {
                    std::unique_lock lock(Mutex);
                    if (NextJob == Job::None && !Stop) {
                        // つながっている間は細かく、待っている間はゆっくり動かす
                        const auto wait = Tunnel ? std::chrono::milliseconds(Moved ? 0 : Tunnel->StreamCount() > 0 ? 1 : 10) : std::chrono::milliseconds(Code.empty() && Destroying == 0 ? 100 : 10);
                        if (wait.count() > 0) { Wake.wait_for(lock, wait, [&] { return NextJob != Job::None || Stop; }); }
                    }
                    job = std::exchange(NextJob, Job::None);
                    port = NextPort;
                    code = NextCode;
                    stop = Stop;
                }
                if (stop) { break; }
                if (job != Job::None) { Start(job, port, std::move(code)); }
                if (Platform == nullptr) { continue; }
                EOS_Platform_Tick(Platform);
                Moved = false;
                if (!Lost.empty()) { Fail(std::string(Lost)); }
                if (Tunnel) {
                    Moved = Receive();
                    Moved |= Tunnel->Pump();
                    if (Hosting && LobbyId.empty() && !LobbyBusy && Clock::now() >= LobbyRetry) { CreateLobby(); }
                }
                if (!Code.empty() && Status().State == Phase::Starting && Clock::now() > Deadline) {
                    Fail("Epic のサーバーから返事がありません (インターネットにつながっているか確かめてください)");
                }
            }
            if (Platform == nullptr) { return; }
            CloseRoom();
            for (const auto limit = Clock::now() + std::chrono::milliseconds(1500); Destroying > 0 && Clock::now() < limit;) {
                EOS_Platform_Tick(Platform);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            EOS_Platform_Release(Platform);
            EOS_Shutdown();
        }
        bool Moved = false;
    };

    RelayRoom::RelayRoom() : m_Impl(std::make_unique<Impl>()) {}
    RelayRoom::~RelayRoom() {
        { std::lock_guard lock(m_Impl->Mutex); m_Impl->Stop = true; }
        m_Impl->Wake.notify_all();
        if (m_Impl->Thread.joinable()) { m_Impl->Thread.join(); }
    }
    bool RelayRoom::Available() {
        static const bool available = LoadCredentials().Valid() && GetFileAttributesW(DllPath().c_str()) != INVALID_FILE_ATTRIBUTES;
        return available;
    }
    void RelayRoom::Host(uint16_t serverport) { m_Impl->Request(Impl::Job::Host, serverport, {}); }
    void RelayRoom::Join(const std::string& code) { m_Impl->Request(Impl::Job::Join, 0, code); }
    void RelayRoom::Leave() { m_Impl->Request(Impl::Job::Leave, 0, {}); }
    RelayStatus RelayRoom::Status() const { return m_Impl->Status(); }
    void RelayRoom::UseNewDeviceId() { m_Impl->NewDevice = true; }
    void RelayRoom::UseRelayOnly() { m_Impl->RelayOnly = true; }
}

#else       // EOS を使わないビルド

namespace fasnet {
    struct RelayRoom::Impl {};
    RelayRoom::RelayRoom() = default;
    RelayRoom::~RelayRoom() = default;
    bool RelayRoom::Available() { return false; }
    void RelayRoom::Host(uint16_t) {}
    void RelayRoom::Join(const std::string&) {}
    void RelayRoom::Leave() {}
    RelayStatus RelayRoom::Status() const { return {}; }
    void RelayRoom::UseNewDeviceId() {}
    void RelayRoom::UseRelayOnly() {}
}
#endif
