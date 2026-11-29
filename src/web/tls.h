// A connection that is either plain TCP or TLS (Windows SChannel), and the server certificate.
#pragma once
#include <winsock2.h>
#include <string>

#define SECURITY_WIN32
#include <security.h>
#include <wincrypt.h>

class TlsContext {
public:
    ~TlsContext();
    // pfx: path of the owner's certificate, or "" to use (and create when needed) a self-signed one in DATA\tls
    bool init(const std::string& pfx, const std::string& password, std::string& err);
    std::string fingerprint() const { return fingerprint_; }
    CredHandle* credentials() { return &cred_; }
private:
    bool selfSigned(std::string& err);
    CredHandle cred_{};
    bool haveCred_ = false;
    PCCERT_CONTEXT cert_ = nullptr;
    HCERTSTORE store_ = nullptr;
    std::string fingerprint_;
};

class Stream {
public:
    explicit Stream(SOCKET s) : s_(s) {}
    ~Stream();
    bool handshake(TlsContext& tls, double deadline);     // only for TLS connections
    int read(char* out, int max);                         // >0 bytes, 0 closed, <0 error or time-out
    bool write(const char* data, size_t size);
    void close();                                         // says goodbye and closes the socket
private:
    bool sendRaw(const char* data, size_t size);
    SOCKET s_;
    CtxtHandle ctx_{};
    bool tls_ = false, haveCtx_ = false;
    SecPkgContext_StreamSizes sizes_{};
    std::string enc_, plain_;
};
