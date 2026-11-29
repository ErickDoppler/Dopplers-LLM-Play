#include "web/tls.h"
#include "util/sys.h"
#include <ws2tcpip.h>
#include <schannel.h>
#include <algorithm>
#include <vector>

#ifndef SP_PROT_TLS1_2_SERVER
#define SP_PROT_TLS1_2_SERVER 0x00000400
#endif

namespace {
std::string code(unsigned long v) { char b[16]; snprintf(b, sizeof b, "0x%08lX", v); return b; }
std::wstring keyName() {
    unsigned long long h = 1469598103934665603ull;
    for (unsigned char c : sys::lower(sys::exeDir())) h = (h ^ c) * 1099511628211ull;
    return L"DopplersLLMPlay-" + std::to_wstring(h);
}
bool usable(PCCERT_CONTEXT c) {
    if (CertVerifyTimeValidity(nullptr, c->pCertInfo) != 0) return false;
    HCRYPTPROV_OR_NCRYPT_KEY_HANDLE key = 0; DWORD spec = 0; BOOL release = FALSE;
    if (!CryptAcquireCertificatePrivateKey(c, CRYPT_ACQUIRE_SILENT_FLAG, nullptr, &key, &spec, &release)) return false;
    if (release) CryptReleaseContext(key, 0);
    return true;
}
}

namespace {
// A self-signed certificate signed with SHA-256 through the classic provider. CertCreateSelfSignCertificate cannot be
// used: for SHA-256 it goes through CNG, which needs the "CNG Key Isolation" service that some PCs switch off.
PCCERT_CONTEXT signSelf(HCRYPTPROV prov, CERT_NAME_BLOB subject, CERT_EXTENSION* ext, DWORD extCount) {
    DWORD n = 0;
    if (!CryptExportPublicKeyInfo(prov, AT_KEYEXCHANGE, X509_ASN_ENCODING, nullptr, &n)) return nullptr;
    std::vector<BYTE> pub(n);
    if (!CryptExportPublicKeyInfo(prov, AT_KEYEXCHANGE, X509_ASN_ENCODING, (PCERT_PUBLIC_KEY_INFO)pub.data(), &n)) return nullptr;
    BYTE serial[16];
    const std::string random = sys::randomHex(16);
    for (int i = 0; i < 16; i++) serial[i] = (BYTE)strtoul(random.substr(i * 2, 2).c_str(), nullptr, 16);
    serial[15] = (serial[15] & 0x7F) | 0x40;                       // a positive number (stored little-endian)
    char sigOid[] = szOID_RSA_SHA256RSA;
    CERT_INFO ci = {};
    ci.dwVersion = CERT_V3;
    ci.SerialNumber.cbData = sizeof serial; ci.SerialNumber.pbData = serial;
    ci.SignatureAlgorithm.pszObjId = sigOid;
    ci.Issuer = subject; ci.Subject = subject;
    SYSTEMTIME now; GetSystemTime(&now);
    FILETIME from; SystemTimeToFileTime(&now, &from);
    ULARGE_INTEGER t; t.LowPart = from.dwLowDateTime; t.HighPart = from.dwHighDateTime;
    t.QuadPart -= 24ull * 3600 * 10000000;                          // tolerate clocks that are a little behind
    ci.NotBefore.dwLowDateTime = t.LowPart; ci.NotBefore.dwHighDateTime = t.HighPart;
    t.QuadPart += 730ull * 24 * 3600 * 10000000;                    // valid for two years
    ci.NotAfter.dwLowDateTime = t.LowPart; ci.NotAfter.dwHighDateTime = t.HighPart;
    ci.SubjectPublicKeyInfo = *(PCERT_PUBLIC_KEY_INFO)pub.data();
    ci.cExtension = extCount; ci.rgExtension = ext;

    BYTE* tbs = nullptr; DWORD tbsLen = 0;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &ci, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &tbs, &tbsLen)) return nullptr;
    PCCERT_CONTEXT result = nullptr;
    HCRYPTHASH hash = 0;
    DWORD sigLen = 0;
    if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash) && CryptHashData(hash, tbs, tbsLen, 0) &&
        CryptSignHashW(hash, AT_KEYEXCHANGE, nullptr, 0, nullptr, &sigLen)) {
        std::vector<BYTE> sig(sigLen);
        if (CryptSignHashW(hash, AT_KEYEXCHANGE, nullptr, 0, sig.data(), &sigLen)) {
            CERT_SIGNED_CONTENT_INFO signedInfo = {};
            signedInfo.ToBeSigned.cbData = tbsLen; signedInfo.ToBeSigned.pbData = tbs;
            signedInfo.SignatureAlgorithm.pszObjId = sigOid;
            signedInfo.Signature.cbData = sigLen; signedInfo.Signature.pbData = sig.data();
            BYTE* der = nullptr; DWORD derLen = 0;
            if (CryptEncodeObjectEx(X509_ASN_ENCODING, X509_CERT, &signedInfo, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &der, &derLen)) {
                result = CertCreateCertificateContext(X509_ASN_ENCODING, der, derLen);
                LocalFree(der);
            }
        }
    }
    const DWORD le = GetLastError();
    if (hash) CryptDestroyHash(hash);
    LocalFree(tbs);
    SetLastError(le);
    return result;
}

}  // namespace

TlsContext::~TlsContext() {
    if (haveCred_) FreeCredentialsHandle(&cred_);
    if (cert_) CertFreeCertificateContext(cert_);
    if (store_) CertCloseStore(store_, 0);
}

// A certificate for this PC. Its private key stays in the Windows key store of the current user.
bool TlsContext::selfSigned(std::string& err) {
    const std::string file = sys::join(sys::dataDir(), "tls\\self-signed.cer");
    std::wstring name = keyName();
    // the classic provider works also where the "CNG Key Isolation" service is switched off
    wchar_t provName[] = L"Microsoft Enhanced RSA and AES Cryptographic Provider";
    CRYPT_KEY_PROV_INFO info = {};
    info.pwszContainerName = &name[0];
    info.pwszProvName = provName;
    info.dwProvType = PROV_RSA_AES;
    info.dwKeySpec = AT_KEYEXCHANGE;

    std::string der;
    if (sys::readFile(file, der)) {
        PCCERT_CONTEXT c = CertCreateCertificateContext(X509_ASN_ENCODING, (const BYTE*)der.data(), (DWORD)der.size());
        if (c) {
            CertSetCertificateContextProperty(c, CERT_KEY_PROV_INFO_PROP_ID, 0, &info);
            if (usable(c)) { cert_ = c; return true; }
            CertFreeCertificateContext(c);
        }
    }

    HCRYPTPROV prov = 0; HCRYPTKEY key = 0;
    bool have = CryptAcquireContextW(&prov, name.c_str(), provName, PROV_RSA_AES, CRYPT_NEWKEYSET | CRYPT_SILENT) != 0;
    if (!have && GetLastError() == (DWORD)NTE_EXISTS)
        have = CryptAcquireContextW(&prov, name.c_str(), provName, PROV_RSA_AES, CRYPT_SILENT) != 0;
    if (!have || !CryptGenKey(prov, AT_KEYEXCHANGE, 2048u << 16, &key)) {
        err = "cannot create a key for the certificate (" + code(GetLastError()) + ")";
        if (prov) CryptReleaseContext(prov, 0);
        return false;
    }

    // names the certificate is valid for: this PC by name and by its addresses
    char host[256] = "localhost";
    gethostname(host, sizeof host - 1);
    std::vector<std::wstring> dns = {L"localhost", sys::widen(host)};
    std::vector<std::vector<BYTE>> ips = {{127, 0, 0, 1}};
    addrinfo hints = {}, *res = nullptr; hints.ai_family = AF_INET;
    if (getaddrinfo(host, nullptr, &hints, &res) == 0) {
        for (addrinfo* a = res; a; a = a->ai_next) {
            const BYTE* b = (const BYTE*)&((sockaddr_in*)a->ai_addr)->sin_addr;
            ips.push_back({b, b + 4});
        }
        freeaddrinfo(res);
    }
    std::vector<CERT_ALT_NAME_ENTRY> alt;
    for (auto& d : dns) { CERT_ALT_NAME_ENTRY e = {}; e.dwAltNameChoice = CERT_ALT_NAME_DNS_NAME; e.pwszDNSName = &d[0]; alt.push_back(e); }
    for (auto& ip : ips) { CERT_ALT_NAME_ENTRY e = {}; e.dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS; e.IPAddress.cbData = 4; e.IPAddress.pbData = ip.data(); alt.push_back(e); }
    CERT_ALT_NAME_INFO altInfo = {(DWORD)alt.size(), alt.data()};
    char serverAuth[] = szOID_PKIX_KP_SERVER_AUTH;
    LPSTR usages[] = {serverAuth};
    CERT_ENHKEY_USAGE eku = {1, usages};
    BYTE* altDer = nullptr; DWORD altLen = 0; BYTE* ekuDer = nullptr; DWORD ekuLen = 0;
    bool ok = CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ALTERNATE_NAME, &altInfo, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &altDer, &altLen) &&
              CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &eku, CRYPT_ENCODE_ALLOC_FLAG, nullptr, &ekuDer, &ekuLen);
    char altOid[] = szOID_SUBJECT_ALT_NAME2, ekuOid[] = szOID_ENHANCED_KEY_USAGE;
    CERT_EXTENSION ext[] = {{altOid, FALSE, {altLen, altDer}}, {ekuOid, FALSE, {ekuLen, ekuDer}}};
    BYTE subjectDer[256]; DWORD subjectLen = sizeof subjectDer;
    ok = ok && CertStrToNameW(X509_ASN_ENCODING, L"CN=Dopplers LLM Play", CERT_X500_NAME_STR, nullptr, subjectDer, &subjectLen, nullptr);
    CERT_NAME_BLOB subject = {subjectLen, subjectDer};
    if (ok) cert_ = signSelf(prov, subject, ext, 2);
    const DWORD le = GetLastError();
    if (altDer) LocalFree(altDer);
    if (ekuDer) LocalFree(ekuDer);
    CryptDestroyKey(key); CryptReleaseContext(prov, 0);
    if (!cert_) { err = "cannot create the certificate (" + code(le) + ")"; return false; }
    CertSetCertificateContextProperty(cert_, CERT_KEY_PROV_INFO_PROP_ID, 0, &info);
    sys::writeFile(file, std::string((const char*)cert_->pbCertEncoded, cert_->cbCertEncoded));
    return true;
}

bool TlsContext::init(const std::string& pfx, const std::string& password, std::string& err) {
    if (pfx.empty()) { if (!selfSigned(err)) return false; }
    else {
        std::string data;
        if (!sys::readFile(pfx, data) || data.empty()) { err = "cannot read the certificate file " + pfx; return false; }
        CRYPT_DATA_BLOB blob = {(DWORD)data.size(), (BYTE*)&data[0]};
        const std::wstring pw = sys::widen(password);
        store_ = PFXImportCertStore(&blob, pw.c_str(), CRYPT_USER_KEYSET);
        if (!store_) { err = "cannot open the certificate file (wrong tls_pfx_password?)"; return false; }
        for (PCCERT_CONTEXT c = nullptr; (c = CertEnumCertificatesInStore(store_, c)) != nullptr;) {
            DWORD n = 0;
            if (CertGetCertificateContextProperty(c, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &n)) { cert_ = CertDuplicateCertificateContext(c); CertFreeCertificateContext(c); break; }
        }
        if (!cert_) { err = "the certificate file has no private key"; return false; }
    }
    SCHANNEL_CRED sc = {};
    sc.dwVersion = SCHANNEL_CRED_VERSION;
    sc.cCreds = 1; sc.paCred = &cert_;
    sc.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
    sc.dwFlags = SCH_USE_STRONG_CRYPTO;
    char package[] = "Microsoft Unified Security Protocol Provider";
    TimeStamp ts;
    SECURITY_STATUS st = AcquireCredentialsHandleA(nullptr, package, SECPKG_CRED_INBOUND, nullptr, &sc, nullptr, nullptr, &cred_, &ts);
    if (st != SEC_E_OK) { err = "Windows refused the certificate (" + code(st) + ")"; return false; }
    haveCred_ = true;
    BYTE hash[32]; DWORD n = sizeof hash;
    if (CertGetCertificateContextProperty(cert_, CERT_SHA256_HASH_PROP_ID, hash, &n)) {
        char b[4];
        for (DWORD i = 0; i < n; i++) { snprintf(b, sizeof b, "%s%02X", i ? ":" : "", hash[i]); fingerprint_ += b; }
    }
    return true;
}

Stream::~Stream() { close(); }

void Stream::close() {
    if (haveCtx_) {
        DWORD type = SCHANNEL_SHUTDOWN;
        SecBuffer in = {sizeof type, SECBUFFER_TOKEN, &type};
        SecBufferDesc inDesc = {SECBUFFER_VERSION, 1, &in};
        ApplyControlToken(&ctx_, &inDesc);
        DeleteSecurityContext(&ctx_); haveCtx_ = false;
    }
    if (s_ != INVALID_SOCKET) { shutdown(s_, SD_SEND); closesocket(s_); s_ = INVALID_SOCKET; }
}

bool Stream::sendRaw(const char* data, size_t size) {
    size_t off = 0;
    while (off < size) {
        int n = send(s_, data + off, (int)std::min<size_t>(size - off, 1 << 20), 0);
        if (n <= 0) return false;
        off += n;
    }
    return true;
}

bool Stream::handshake(TlsContext& tls, double deadline) {
    char tmp[16384];
    bool needData = true;
    for (;;) {
        if (needData) {
            if (sys::now() > deadline || enc_.size() > 65536) return false;
            int n = recv(s_, tmp, sizeof tmp, 0);
            if (n <= 0) return false;
            enc_.append(tmp, n);
        }
        SecBuffer in[2] = {{(unsigned long)enc_.size(), SECBUFFER_TOKEN, &enc_[0]}, {0, SECBUFFER_EMPTY, nullptr}};
        SecBuffer out[1] = {{0, SECBUFFER_TOKEN, nullptr}};
        SecBufferDesc inDesc = {SECBUFFER_VERSION, 2, in}, outDesc = {SECBUFFER_VERSION, 1, out};
        DWORD attr = 0; TimeStamp ts;
        const DWORD flags = ASC_REQ_STREAM | ASC_REQ_CONFIDENTIALITY | ASC_REQ_REPLAY_DETECT | ASC_REQ_SEQUENCE_DETECT |
                            ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_EXTENDED_ERROR;
        SECURITY_STATUS st = AcceptSecurityContext(tls.credentials(), haveCtx_ ? &ctx_ : nullptr, &inDesc, flags, 0,
                                                   haveCtx_ ? nullptr : &ctx_, &outDesc, &attr, &ts);
        if (st == SEC_E_INCOMPLETE_MESSAGE) { needData = true; continue; }
        if (st == SEC_E_OK || st == SEC_I_CONTINUE_NEEDED) haveCtx_ = true;
        bool sent = true;
        if (out[0].pvBuffer) {
            if (out[0].cbBuffer) sent = sendRaw((const char*)out[0].pvBuffer, out[0].cbBuffer);
            FreeContextBuffer(out[0].pvBuffer);
        }
        if (!sent || (st != SEC_E_OK && st != SEC_I_CONTINUE_NEEDED)) return false;
        if (in[1].BufferType == SECBUFFER_EXTRA && in[1].cbBuffer) enc_.erase(0, enc_.size() - in[1].cbBuffer);
        else enc_.clear();
        if (st == SEC_E_OK) break;
        needData = enc_.empty();
    }
    tls_ = true;
    return QueryContextAttributes(&ctx_, SECPKG_ATTR_STREAM_SIZES, &sizes_) == SEC_E_OK;
}

int Stream::read(char* out, int max) {
    if (!tls_) return recv(s_, out, max, 0);
    char tmp[16384];
    while (plain_.empty()) {
        if (!enc_.empty()) {
            SecBuffer b[4] = {{(unsigned long)enc_.size(), SECBUFFER_DATA, &enc_[0]}, {0, SECBUFFER_EMPTY, nullptr},
                              {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc d = {SECBUFFER_VERSION, 4, b};
            SECURITY_STATUS st = DecryptMessage(&ctx_, &d, 0, nullptr);
            if (st == SEC_E_OK) {
                size_t extra = 0;
                for (auto& x : b) {
                    if (x.BufferType == SECBUFFER_DATA) plain_.append((const char*)x.pvBuffer, x.cbBuffer);
                    if (x.BufferType == SECBUFFER_EXTRA) extra = x.cbBuffer;
                }
                enc_.erase(0, enc_.size() - extra);
                continue;
            }
            if (st == SEC_I_CONTEXT_EXPIRED) return 0;
            if (st != SEC_E_INCOMPLETE_MESSAGE) return -1;       // renegotiation is not supported
        }
        if (enc_.size() > 65536) return -1;
        int n = recv(s_, tmp, sizeof tmp, 0);
        if (n <= 0) return n;
        enc_.append(tmp, n);
    }
    const int n = (int)std::min<size_t>((size_t)max, plain_.size());
    memcpy(out, plain_.data(), n);
    plain_.erase(0, n);
    return n;
}

bool Stream::write(const char* data, size_t size) {
    if (!tls_) return sendRaw(data, size);
    std::vector<char> buf(sizes_.cbHeader + sizes_.cbMaximumMessage + sizes_.cbTrailer);
    size_t off = 0;
    while (off < size) {
        const unsigned long part = (unsigned long)std::min<size_t>(size - off, sizes_.cbMaximumMessage);
        memcpy(buf.data() + sizes_.cbHeader, data + off, part);
        SecBuffer b[4] = {{sizes_.cbHeader, SECBUFFER_STREAM_HEADER, buf.data()},
                          {part, SECBUFFER_DATA, buf.data() + sizes_.cbHeader},
                          {sizes_.cbTrailer, SECBUFFER_STREAM_TRAILER, buf.data() + sizes_.cbHeader + part},
                          {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc d = {SECBUFFER_VERSION, 4, b};
        if (EncryptMessage(&ctx_, 0, &d, 0) != SEC_E_OK) return false;
        if (!sendRaw(buf.data(), (size_t)b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer)) return false;
        off += part;
    }
    return true;
}
