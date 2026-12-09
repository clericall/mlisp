#define _WINSOCK_DEPRECATED_NO_WARNINGS

#include "DaemonMemory.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstring>
#include <cstdio>

#pragma comment(lib, "ws2_32.lib")

namespace mem {

DaemonMemory::DaemonMemory(const std::string& host, int port)
    : m_host(host), m_port(port) {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
}

DaemonMemory::~DaemonMemory() {
    if (m_sock != INVALID_SOCKET) {
        shutdown(m_sock, SD_BOTH);
        closesocket(m_sock);
        m_sock = INVALID_SOCKET;
    }
    WSACleanup();
}

bool DaemonMemory::connectDaemon() {
    if (m_sock != INVALID_SOCKET) {
        closesocket(m_sock);
        m_sock = INVALID_SOCKET;
    }
    m_connected = false;

    m_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_sock == INVALID_SOCKET) return false;

    int one = 1;
    setsockopt(m_sock, SOL_SOCKET, SO_RCVBUF, (const char*)&one, sizeof(one));
    setsockopt(m_sock, SOL_SOCKET, SO_SNDBUF, (const char*)&one, sizeof(one));

    struct sockaddr_in sa{};
    sa.sin_family      = AF_INET;
    sa.sin_port        = htons((u_short)m_port);
    sa.sin_addr.s_addr = inet_addr(m_host.c_str());

    if (connect(m_sock, (struct sockaddr*)&sa, sizeof(sa)) != 0) {
        closesocket(m_sock);
        m_sock = INVALID_SOCKET;
        return false;
    }

    m_connected = true;
    return true;
}

bool DaemonMemory::sendReq(uint16_t op, uint64_t a, uint64_t b, const void* payload, uint32_t plen) {
    if (!m_connected || m_sock == INVALID_SOCKET) return false;

    MlrdReq req;
    memset(&req, 0, sizeof req);
    req.magic       = MLRD_MAGIC;
    req.op          = op;
    req.a           = a;
    req.b           = b;
    req.payload_len = plen;

    const uint8_t* p = (const uint8_t*)&req;
    size_t sent = 0;
    while (sent < sizeof req) {
        int n = send(m_sock, (const char*)(p + sent), (int)(sizeof req - sent), 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    if (plen && payload) {
        sent = 0;
        while (sent < plen) {
            int n = send(m_sock, (const char*)((uint8_t*)payload + sent), (int)(plen - sent), 0);
            if (n <= 0) return false;
            sent += (size_t)n;
        }
    }
    return true;
}

bool DaemonMemory::recvResp(MlrdResp& resp) {
    if (!m_connected || m_sock == INVALID_SOCKET) return false;
    uint8_t* p = (uint8_t*)&resp;
    size_t got = 0;
    while (got < sizeof resp) {
        int n = recv(m_sock, (char*)(p + got), (int)(sizeof resp - got), 0);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    if (resp.magic != MLRD_MAGIC) return false;
    return true;
}

bool DaemonMemory::recvPayload(void* out, uint32_t len) {
    if (!m_connected || m_sock == INVALID_SOCKET || len == 0) return true;
    uint8_t* p = (uint8_t*)out;
    size_t got = 0;
    while (got < len) {
        int n = recv(m_sock, (char*)(p + got), (int)(len - got), 0);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    return true;
}

bool DaemonMemory::Attach(const char* processName) {
    m_attachErr = AttachErr::None;
    if (!connectDaemon()) {
        m_attachErr = AttachErr::NoDaemon;
        return false;
    }

    uint32_t len = (uint32_t)strlen(processName) + 1;
    if (!sendReq(OP_ATTACH, 0, 0, processName, len)) {
        m_attachErr = AttachErr::BadReply;
        return false;
    }

    MlrdResp resp;
    if (!recvResp(resp)) {
        m_attachErr = AttachErr::BadReply;
        return false;
    }
    if (resp.status == ST_NOPROC) {
        m_attachErr = AttachErr::NoProc;
        return false;
    }
    if (resp.status != ST_OK) {
        m_attachErr = AttachErr::BadReply;
        return false;
    }

    m_pid = (int)resp.a;
    return true;
}

uint64_t DaemonMemory::ModuleBase(const char* moduleName, uint64_t* sizeOut) {
    m_moduleMissing = false;
    if (!m_connected || !m_pid) return 0;

    uint32_t len = (uint32_t)strlen(moduleName) + 1;
    if (!sendReq(OP_MODULE, 0, 0, moduleName, len)) return 0;

    MlrdResp resp;
    if (!recvResp(resp)) return 0;
    if (resp.status == ST_NOMODULE) {
        m_moduleMissing = true;
        return 0;
    }
    if (resp.status != ST_OK) return 0;

    if (sizeOut) *sizeOut = (size_t)resp.b;
    return resp.a;
}

bool DaemonMemory::ReadRaw(uint64_t addr, void* out, size_t len) {
    if (!m_connected || !m_pid) return false;
    if (len > MLRD_MAX_PAYLOAD) return false;

    if (!sendReq(OP_READ, addr, len, nullptr, 0)) return false;

    MlrdResp resp;
    if (!recvResp(resp)) return false;
    if (resp.status != ST_OK) return false;
    if ((uint64_t)resp.b != len) return false;

    if (!recvPayload(out, (uint32_t)len)) return false;
    return true;
}

bool DaemonMemory::Regions(std::vector<Region>& out) {
    if (!m_connected || !m_pid) return false;

    if (!sendReq(OP_REGIONS, 0, 0, nullptr, 0)) return false;

    MlrdResp resp;
    if (!recvResp(resp)) return false;
    if (resp.status != ST_OK) return false;

    uint32_t count = (uint32_t)resp.a;
    if (count == 0) return false;
    size_t totalSize = (size_t)count * sizeof(MlrdRegion);

    std::vector<MlrdRegion> regions(count);
    if (!recvPayload(regions.data(), (uint32_t)totalSize)) return false;

    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Region r;
        r.base  = regions[i].base;
        r.size  = regions[i].size;
        r.prot  = regions[i].prot;
        out.push_back(r);
    }
    return true;
}

void DaemonMemory::SetEndpoint(const std::string& host, int port) {
    m_host = host;
    m_port = port;
    m_connected = false;
    if (m_sock != INVALID_SOCKET) {
        closesocket(m_sock);
        m_sock = INVALID_SOCKET;
    }
}

}  // namespace mem
