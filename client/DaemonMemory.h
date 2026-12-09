#pragma once

#include "IMemory.h"
#include "Protocol.h"

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <winsock2.h>

namespace mem {

enum class AttachErr {
    None,      // no error yet
    NoDaemon,  // could not connect: daemon not running or adb forward missing
    NoProc,    // daemon replied ST_NOPROC: target process not started
    BadReply   // daemon connection broke or reply was malformed
};

class DaemonMemory : public IMemory {
public:
    explicit DaemonMemory(const std::string& host = "127.0.0.1", int port = MLRD_HOST_PORT);
    ~DaemonMemory() override;

    const char* Backend() const override { return "daemon-tcp"; }

    bool     Attach(const char* processName) override;
    bool     IsAttached() const override { return m_connected; }
    int32_t  Pid() const override { return m_pid; }
    uint64_t ModuleBase(const char* moduleName, uint64_t* sizeOut = nullptr) override;
    bool     ReadRaw(uint64_t addr, void* out, size_t len) override;
    bool     Regions(std::vector<Region>& out) override;

    void     SetEndpoint(const std::string& host, int port);

    AttachErr LastAttachError() const { return m_attachErr; }
    bool      LastModuleNotFound() const { return m_moduleMissing; }

    // Raw request/response access for protocol extensions (ESP frame polling)
    bool SendReqRaw(uint16_t op, uint64_t a, uint64_t b, const void* payload, uint32_t plen) {
        return sendReq(op, a, b, payload, plen);
    }
    bool RecvRespRaw(MlrdResp& resp)     { return recvResp(resp); }
    bool RecvPayloadRaw(void* out, uint32_t len) { return recvPayload(out, len); }

private:
    bool     connectDaemon();
    bool     sendReq(uint16_t op, uint64_t a, uint64_t b, const void* payload, uint32_t plen);
    bool     recvResp(MlrdResp& resp);
    bool     recvPayload(void* out, uint32_t len);

    std::string m_host;
    int         m_port = 0;
    SOCKET      m_sock = INVALID_SOCKET;
    bool        m_connected = false;
    int32_t     m_pid = 0;
    AttachErr   m_attachErr = AttachErr::None;
    bool        m_moduleMissing = false;
};

}  // namespace mem
