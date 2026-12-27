#pragma once
// ルーターのポートを UPnP で自動で開け閉めする (miniupnpc)。
// 期限付きで開けるので、サーバーが落ちて閉じられなくても、しばらくすると自動で閉じる (期限に対応していないルーターを除く)。
#include "Server.hpp"

#define MINIUPNP_STATICLIB
#include <miniupnpc/miniupnpc.h>
#include <miniupnpc/upnpcommands.h>
#include <miniupnpc/upnperrors.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "libminiupnpc.lib")

namespace fasserver {
    // インターネットから届かないアドレス (LAN・プロバイダの NAT の内側など)
    inline bool IsReservedAddress(const std::array<uint8_t, 4>& ip) {
        return ip[0] == 0 || ip[0] == 10 || ip[0] == 127 || ip[0] >= 224
            || (ip[0] == 100 && (ip[1] & 0xC0) == 64)       // 100.64.0.0/10: 複数の契約者で共有するアドレス
            || (ip[0] == 169 && ip[1] == 254)
            || (ip[0] == 172 && (ip[1] & 0xF0) == 16)
            || (ip[0] == 192 && ip[1] == 0 && (ip[2] == 0 || ip[2] == 2))
            || (ip[0] == 192 && ip[1] == 168)
            || (ip[0] == 198 && (ip[1] & 0xFE) == 18);
    }

    class UpnpPortMapper : public PortMapper {
    public:
        static constexpr const char* Description = "FreedomApopicStyle";
        static constexpr int LeaseSeconds = 3600;       // Server は RenewInterval ごとに延長する
        static constexpr int PortCandidates = 10;       // ほかの機器が使っている時に試す外側のポートの数
        static constexpr int DiscoverMs = 1500;

        // rootdesc: ルーターの説明の URL が分かっている時だけ指定する (自動テスト用)。空なら LAN から探す
        explicit UpnpPortMapper(std::string rootdesc = {}) : m_RootDesc(std::move(rootdesc)) {
            WSADATA data{};
            m_Wsa = WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }
        ~UpnpPortMapper() override {
            Forget();
            if (m_Wsa) { WSACleanup(); }
        }
        UpnpPortMapper(const UpnpPortMapper&) = delete;
        UpnpPortMapper& operator=(const UpnpPortMapper&) = delete;

        PortMapResult Open(uint16_t port, const std::atomic_bool& stop) override {
            // 延長: 前回のルーターが答えなければ (再起動・つなぎ替え)、探すところからやり直す
            if (m_Found) {
                PortMapResult result = Map(port, stop);
                if (result.Ok || stop) { return result; }
                Forget();
            }
            if (!Discover(stop)) {
                return Fail("UPnP で操作できるルーターが見つかりません (ルーターの設定で UPnP が無効の可能性があります)");
            }
            return Map(port, stop);
        }

        bool Close() override {
            if (!m_Found || m_Mapped == 0) { return false; }
            const std::string external = std::to_string(m_Mapped);
            m_Mapped = 0;
            return UPNP_DeletePortMapping(m_Urls.controlURL, m_Data.first.servicetype, external.c_str(), "TCP", nullptr) == UPNPCOMMAND_SUCCESS;
        }

    private:
        static PortMapResult Fail(std::string message) {
            PortMapResult result;
            result.Message = std::move(message);
            return result;
        }

        void Forget() {
            if (m_Found) { FreeUPNPUrls(&m_Urls); }
            m_Found = false;
            m_Mapped = 0;
        }

        bool Discover(const std::atomic_bool& stop) {
            if (!m_RootDesc.empty()) {
                m_Found = UPNP_GetIGDFromUrl(m_RootDesc.c_str(), &m_Urls, &m_Data, m_Lan, sizeof(m_Lan)) != 0;
                return m_Found;
            }
            constexpr const char* gateway = "urn:schemas-upnp-org:device:InternetGatewayDevice:1";
            if (Search(gateway, nullptr)) { return true; }
            // 仮想のネットワーク (VPN・Hyper-V など) へ問い合わせてしまった時のため、この PC の各アドレスからも探す
            for (const auto& ip : LocalAddresses()) {
                if (stop) { return false; }
                if (Search(gateway, IpText(ip).c_str())) { return true; }
            }
            for (const char* type : { "urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANPPPConnection:1" }) {
                if (stop) { return false; }
                if (Search(type, nullptr)) { return true; }
            }
            return false;
        }

        bool Search(const char* type, const char* from) {
            int error = 0;
            UPNPDev* devices = upnpDiscoverDevice(type, DiscoverMs, from, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &error);
            if (devices == nullptr) { return false; }
            char wan[64]{};
            const int kind = UPNP_GetValidIGD(devices, &m_Urls, &m_Data, m_Lan, sizeof(m_Lan), wan, sizeof(wan));
            freeUPNPDevlist(devices);
            if (kind == UPNP_NO_IGD) { return false; }
            if (kind == UPNP_UNKNOWN_DEVICE) {      // ルーターではない機器
                FreeUPNPUrls(&m_Urls);
                return false;
            }
            m_Found = true;
            return true;
        }

        PortMapResult Map(uint16_t port, const std::atomic_bool& stop) {
            const char* url = m_Urls.controlURL;
            const char* service = m_Data.first.servicetype;

            char wan[64]{};
            if (const int r = UPNP_GetExternalIPAddress(url, service, wan); r != UPNPCOMMAND_SUCCESS) {
                if (r < 0) { return Fail("ルーターが答えません" + ErrorText(r)); }
                return Fail(NoAddress);         // 未接続と答えるルーター (モバイル回線のホームルーターなど)
            }
            const auto ip = ParseIPv4(wan);
            if (!ip || *ip == std::array<uint8_t, 4>{}) { return Fail(NoAddress); }
            if (IsReservedAddress(*ip)) {
                return Fail("この回線はインターネットから直接参加できません (ルーターが二重か、プロバイダが共有アドレスを使っています)");
            }

            const std::string internal = std::to_string(port);
            const uint16_t first = m_Mapped != 0 ? m_Mapped : port;
            for (int i = 0; i < PortCandidates && first + i <= 65535 && !stop; ++i) {
                const uint16_t outside = (uint16_t)(first + i);
                const std::string external = std::to_string(outside);

                // 上書きを許すルーターがあるので、ほかの機器やプログラムの設定が無いか先に確かめる
                char client[16]{}, inside[6]{}, description[80]{}, enabled[4]{}, lease[16]{};
                if (UPNP_GetSpecificPortMappingEntry(url, service, external.c_str(), "TCP", nullptr, client, inside, description, enabled, lease) == UPNPCOMMAND_SUCCESS) {
                    if (std::string_view(client) != m_Lan || internal != inside) { continue; }
                    const bool ours = outside == m_Mapped || std::string_view(description).starts_with(Description);
                    if (!ours && std::string_view(enabled) != "0") {
                        return Done(*ip, outside, "ポートはすでに開いています");     // 利用者が開けたもの。閉じる時もそのままにする
                    }
                }

                int r = Add(external, internal, LeaseSeconds);
                if (r != UPNPCOMMAND_SUCCESS && r != ConflictError) { r = Add(external, internal, 0); }     // 期限に対応していないルーター
                if (r == UPNPCOMMAND_SUCCESS) {
                    m_Mapped = outside;
                    return Done(*ip, outside, "ポートを自動で開けました");
                }
                if (r != ConflictError) {
                    return Fail("ルーターにポートの開放を断られました" + ErrorText(r));
                }
            }
            return Fail(stop ? "中止しました" : "空いているポートがルーターにありません (ポート番号を変えてください)");
        }

        int Add(const std::string& external, const std::string& internal, int lease) {
            return UPNP_AddPortMapping(m_Urls.controlURL, m_Data.first.servicetype, external.c_str(), internal.c_str(),
                m_Lan, Description, "TCP", nullptr, std::to_string(lease).c_str());
        }

        static PortMapResult Done(const std::array<uint8_t, 4>& ip, uint16_t port, std::string message) {
            PortMapResult result;
            result.Ok = true;
            result.Ip = ip;
            result.Port = port;
            result.Message = std::move(message);
            return result;
        }
        static std::string ErrorText(int code) {
            const char* text = strupnperror(code);
            return std::format(" ({}{}{})", code, text ? ": " : "", text ? text : "");
        }

        static constexpr const char* NoAddress = "ルーターに IPv4 の外部アドレスがありません (モバイル回線や、IPv4 を共有する回線では使えません)";
        static constexpr int ConflictError = 718;       // ConflictInMappingEntry

        std::string m_RootDesc;
        bool m_Wsa = false;
        bool m_Found = false;
        UPNPUrls m_Urls{};
        IGDdatas m_Data{};
        char m_Lan[64]{};
        uint16_t m_Mapped = 0;      // こちらで開けた外側のポート (0: 開けていない)
    };
}
