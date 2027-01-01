#include "http.h"
#include "util.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "psa/crypto.h"
#include <stdlib.h>
#include <string.h>

namespace sw {

namespace {

// Sites like SourceForge send a browser an HTML countdown page instead of the file,
// so identify as a download tool rather than as a browser.
const char kUserAgent[] = "xSpec32/1.0 (Windows; compatible; Wget/1.21)";

struct Url {
    bool https = false;
    std::string host, hostHeader, path;
    int port = 0;
};

std::string LowerA(std::string s)
{
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] + 32);
    return s;
}

std::string EncodePath(const std::string& s)
{
    static const char hex[] = "0123456789ABCDEF";
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>') {
            r += '%';
            r += hex[c >> 4];
            r += hex[c & 15];
        } else {
            r += (char)c;
        }
    }
    return r;
}

bool ParseUrl(const std::string& in, Url& u)
{
    std::string s = TrimA(in);
    size_t se = s.find("://");
    size_t firstSep = s.find_first_of("/?");
    if (se == std::string::npos || (firstSep != std::string::npos && firstSep < se)) {
        s = "https://" + s;
        se = 5;
    }
    std::string scheme = LowerA(s.substr(0, se));
    if (scheme == "https") u.https = true;
    else if (scheme == "http") u.https = false;
    else return false;
    std::string rest = s.substr(se + 3);
    size_t pe = rest.find_first_of("/?#");
    std::string auth = pe == std::string::npos ? rest : rest.substr(0, pe);
    std::string path = pe == std::string::npos ? "/" : rest.substr(pe);
    size_t hash = path.find('#');
    if (hash != std::string::npos) path.resize(hash);
    if (path.empty() || path[0] != '/') path = "/" + path;
    size_t at = auth.rfind('@');
    if (at != std::string::npos) auth = auth.substr(at + 1);
    if (auth.empty()) return false;
    u.hostHeader = auth;
    u.port = u.https ? 443 : 80;
    if (auth[0] == '[') {
        size_t rb = auth.find(']');
        if (rb == std::string::npos) return false;
        u.host = auth.substr(1, rb - 1);
        if (rb + 1 < auth.size() && auth[rb + 1] == ':') u.port = atoi(auth.c_str() + rb + 2);
    } else {
        size_t colon = auth.rfind(':');
        if (colon != std::string::npos) {
            u.host = auth.substr(0, colon);
            u.port = atoi(auth.c_str() + colon + 1);
        } else {
            u.host = auth;
        }
    }
    if (u.host.empty() || u.port <= 0 || u.port > 65535) return false;
    u.path = EncodePath(path);
    return true;
}

std::string ResolveUrl(const Url& base, const std::string& locIn)
{
    std::string l = TrimA(locIn);
    size_t se = l.find("://");
    size_t q = l.find_first_of("/?");
    if (se != std::string::npos && (q == std::string::npos || se < q)) return l;
    if (l.compare(0, 2, "//") == 0) return std::string(base.https ? "https:" : "http:") + l;
    std::string origin = std::string(base.https ? "https://" : "http://") + base.hostHeader;
    if (!l.empty() && l[0] == '/') return origin + l;
    std::string dir = base.path;
    size_t qp = dir.find('?');
    if (qp != std::string::npos) dir.resize(qp);
    size_t sl = dir.rfind('/');
    dir = sl == std::string::npos ? "/" : dir.substr(0, sl + 1);
    return origin + dir + l;
}

long long ParseHex(const std::string& s)
{
    long long v = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else break;
        v = v * 16 + d;
    }
    return v;
}

void ParseContentRange(const std::string& v, long long& start, long long& total)
{
    // "bytes 100-999/1000" or "bytes */1000"
    size_t sp = v.find(' ');
    std::string r = sp == std::string::npos ? v : v.substr(sp + 1);
    if (!r.empty() && r[0] != '*') start = _atoi64(r.c_str());
    size_t slash = r.find('/');
    if (slash != std::string::npos && slash + 1 < r.size() && r[slash + 1] != '*') total = _atoi64(r.c_str() + slash + 1);
}

std::wstring TlsErrText(int r)
{
    char b[256];
    mbedtls_strerror(r, b, sizeof b);
    return Utf8ToWide(b);
}

int WaitReadable(SOCKET s, int ms)
{
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(s, &rf);
    timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return select(0, &rf, NULL, NULL, &tv);
}

// ---- Shared TLS state (only ever used from the download worker thread) ----
struct TlsGlobal {
    bool inited = false, ready = false;
    std::wstring error;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt ca;
    mbedtls_ssl_config conf;
};
TlsGlobal g_tls;
volatile LONG g_insecure = 0;

bool LoadCaBundle(std::string& pem)
{
    // A cacert.pem in the xSpec32 folder overrides the built-in bundle (for updating it later).
    std::wstring ext = PathJoin(GetExeDir(), L"cacert.pem");
    std::wstring err;
    if (FileExists(ext) && ReadWholeFile(ext, pem, err) && !pem.empty()) return true;
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(IDR_CACERT), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!r) return false;
    HGLOBAL g = LoadResource(NULL, r);
    DWORD size = SizeofResource(NULL, r);
    const char* data = g ? (const char*)LockResource(g) : NULL;
    if (!data || !size) return false;
    pem.assign(data, size);
    return true;
}

bool TlsInit(std::wstring& err)
{
    if (g_tls.ready) return true;
    if (g_tls.inited) { err = g_tls.error; return false; }
    g_tls.inited = true;
    psa_crypto_init();
    mbedtls_entropy_init(&g_tls.entropy);
    mbedtls_ctr_drbg_init(&g_tls.drbg);
    mbedtls_x509_crt_init(&g_tls.ca);
    mbedtls_ssl_config_init(&g_tls.conf);
    static const char pers[] = "xSpec32";
    if (mbedtls_ctr_drbg_seed(&g_tls.drbg, mbedtls_entropy_func, &g_tls.entropy, (const unsigned char*)pers,
                              sizeof pers - 1) != 0) {
        g_tls.error = err = L"HTTPS unavailable: could not initialise the random number generator.";
        return false;
    }
    std::string pem;
    if (!LoadCaBundle(pem)) {
        g_tls.error = err = L"HTTPS unavailable: the trusted certificate list is missing.";
        return false;
    }
    pem.push_back('\0');
    if (mbedtls_x509_crt_parse(&g_tls.ca, (const unsigned char*)pem.c_str(), pem.size()) < 0) {
        g_tls.error = err = L"HTTPS unavailable: the trusted certificate list could not be read.";
        return false;
    }
    if (mbedtls_ssl_config_defaults(&g_tls.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        g_tls.error = err = L"HTTPS unavailable: TLS configuration failed.";
        return false;
    }
    mbedtls_ssl_conf_rng(&g_tls.conf, mbedtls_ctr_drbg_random, &g_tls.drbg);
    mbedtls_ssl_conf_ca_chain(&g_tls.conf, &g_tls.ca, NULL);
    g_tls.ready = true;
    return true;
}

bool IsWantCode(int r)
{
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) return true;
#ifdef MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS
    if (r == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS) return true;
#endif
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
    if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) return true;
#endif
    return false;
}

}  // namespace

void HttpSetInsecure(bool insecure) { InterlockedExchange(&g_insecure, insecure ? 1 : 0); }

struct HttpStream::Impl {
    HttpStream* o = nullptr;
    SOCKET sock = INVALID_SOCKET;
    bool tls = false, sslInit = false;
    mbedtls_ssl_context ssl;
    volatile LONG* abort = nullptr;
    char rbuf[16384];
    int rpos = 0, rlen = 0;
    bool chunked = false, bodyDone = false, firstChunk = true;
    long long remaining = -1, chunkLeft = 0;
    std::string location;

    bool Aborted()
    {
        if (abort && *abort) {
            o->aborted = true;
            o->error = L"Stopped";
            return true;
        }
        return false;
    }

    void Close()
    {
        if (sslInit) {
            mbedtls_ssl_free(&ssl);
            sslInit = false;
        }
        if (sock != INVALID_SOCKET) {
            closesocket(sock);
            sock = INVALID_SOCKET;
        }
        tls = false;
        rpos = rlen = 0;
        chunked = bodyDone = false;
        firstChunk = true;
        remaining = -1;
        chunkLeft = 0;
        location.clear();
    }

    static int BioSend(void* ctx, const unsigned char* b, size_t n)
    {
        Impl* c = (Impl*)ctx;
        int r = send(c->sock, (const char*)b, (int)n, 0);
        if (r == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK || e == WSAETIMEDOUT) return MBEDTLS_ERR_SSL_WANT_WRITE;
            return MBEDTLS_ERR_NET_SEND_FAILED;
        }
        return r;
    }

    static int BioRecv(void* ctx, unsigned char* b, size_t n)
    {
        Impl* c = (Impl*)ctx;
        int w = WaitReadable(c->sock, 1000);
        if (w == 0) return MBEDTLS_ERR_SSL_WANT_READ;  // lets the caller check for abort
        if (w < 0) return MBEDTLS_ERR_NET_RECV_FAILED;
        int r = recv(c->sock, (char*)b, (int)n, 0);
        if (r == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK || e == WSAETIMEDOUT) return MBEDTLS_ERR_SSL_WANT_READ;
            if (e == WSAECONNRESET) return MBEDTLS_ERR_NET_CONN_RESET;
            return MBEDTLS_ERR_NET_RECV_FAILED;
        }
        return r;
    }

    bool Connect(const Url& u)
    {
        std::wstring hostW = Utf8ToWide(u.host);
        addrinfo hints;
        ZeroMemory(&hints, sizeof hints);
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        addrinfo* res = NULL;
        std::string port = I64ToStr(u.port);
        if (getaddrinfo(u.host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
            o->error = L"Could not find the server " + hostW + L" (no internet connection, or wrong address)";
            return false;
        }
        // IPv4 addresses first: many PCs have half-working IPv6 (Teredo etc.) where
        // connecting hangs until timeout.
        std::vector<addrinfo*> order;
        for (addrinfo* ai = res; ai; ai = ai->ai_next)
            if (ai->ai_family == AF_INET) order.push_back(ai);
        for (addrinfo* ai = res; ai; ai = ai->ai_next)
            if (ai->ai_family != AF_INET) order.push_back(ai);
        for (size_t k = 0; k < order.size() && sock == INVALID_SOCKET; ++k) {
            addrinfo* ai = order[k];
            SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (s == INVALID_SOCKET) continue;
            u_long nb = 1;
            ioctlsocket(s, FIONBIO, &nb);
            bool ok = false;
            int r = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
            if (r == 0) {
                ok = true;
            } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
                DWORD start = GetTickCount();
                for (;;) {
                    if (Aborted()) {
                        closesocket(s);
                        freeaddrinfo(res);
                        return false;
                    }
                    fd_set wf, ef;
                    FD_ZERO(&wf);
                    FD_ZERO(&ef);
                    FD_SET(s, &wf);
                    FD_SET(s, &ef);
                    timeval tv = { 1, 0 };
                    int n = select(0, NULL, &wf, &ef, &tv);
                    if (n < 0) break;
                    if (n > 0) {
                        ok = FD_ISSET(s, &wf) != 0;
                        break;
                    }
                    if (GetTickCount() - start > 15000) break;
                }
            }
            if (ok) {
                nb = 0;
                ioctlsocket(s, FIONBIO, &nb);
                sock = s;
            } else {
                closesocket(s);
            }
        }
        freeaddrinfo(res);
        if (sock == INVALID_SOCKET) {
            o->error = L"Could not connect to " + hostW;
            return false;
        }
        DWORD to = 30000;
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof to);
        int rcvbuf = 256 * 1024;
        setsockopt(sock, SOL_SOCKET, SO_RCVBUF, (const char*)&rcvbuf, sizeof rcvbuf);
        if (!u.https) return true;

        std::wstring terr;
        if (!TlsInit(terr)) {
            o->error = terr;
            o->permanent = true;
            return false;
        }
        mbedtls_ssl_conf_authmode(&g_tls.conf, g_insecure ? MBEDTLS_SSL_VERIFY_NONE : MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_init(&ssl);
        sslInit = true;
        if (mbedtls_ssl_setup(&ssl, &g_tls.conf) != 0) {
            o->error = L"Secure connection setup failed";
            return false;
        }
        mbedtls_ssl_set_hostname(&ssl, u.host.c_str());
        mbedtls_ssl_set_bio(&ssl, this, BioSend, BioRecv, NULL);
        tls = true;
        DWORD start = GetTickCount();
        for (;;) {
            int r = mbedtls_ssl_handshake(&ssl);
            if (r == 0) break;
            if (IsWantCode(r)) {
                if (Aborted()) return false;
                if (GetTickCount() - start > 30000) {
                    o->error = L"Secure connection to " + hostW + L" timed out";
                    return false;
                }
                continue;
            }
            if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
                char info[512];
                info[0] = 0;
                mbedtls_x509_crt_verify_info(info, sizeof info, "", mbedtls_ssl_get_verify_result(&ssl));
                std::wstring why = Trim(Utf8ToWide(info));
                for (size_t i = 0; i < why.size(); ++i)
                    if (why[i] == L'\n') why[i] = L';';
                o->error = L"Certificate of " + hostW + L" is not trusted (" + why + L")";
                o->permanent = true;
                return false;
            }
            o->error = L"Secure connection to " + hostW + L" failed: " + TlsErrText(r);
            return false;
        }
        return true;
    }

    bool SendAll(const std::string& d)
    {
        size_t off = 0;
        DWORD start = GetTickCount();
        while (off < d.size()) {
            if (Aborted()) return false;
            if (GetTickCount() - start > 60000) {
                o->error = L"Timed out sending the request";
                return false;
            }
            int r;
            if (tls) {
                r = mbedtls_ssl_write(&ssl, (const unsigned char*)d.data() + off, d.size() - off);
                if (IsWantCode(r)) continue;
                if (r < 0) {
                    o->error = L"Send failed: " + TlsErrText(r);
                    return false;
                }
            } else {
                r = send(sock, d.data() + off, (int)(d.size() - off), 0);
                if (r == SOCKET_ERROR) {
                    o->error = Fmt(L"Send failed (network error %d)", WSAGetLastError());
                    return false;
                }
            }
            off += (size_t)r;
        }
        return true;
    }

    // >0 bytes, 0 = connection closed, -1 error, -2 aborted
    int RawRecv(char* b, int n)
    {
        DWORD start = GetTickCount();
        for (;;) {
            if (Aborted()) return -2;
            if (GetTickCount() - start > 60000) {
                o->error = L"The server stopped responding (timed out)";
                return -1;
            }
            if (tls) {
                int r = mbedtls_ssl_read(&ssl, (unsigned char*)b, (size_t)n);
                if (r > 0) return r;
                if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_NET_CONN_RESET) return 0;
#ifdef MBEDTLS_ERR_SSL_CONN_EOF
                if (r == MBEDTLS_ERR_SSL_CONN_EOF) return 0;
#endif
                if (IsWantCode(r)) continue;
                o->error = L"Secure connection error: " + TlsErrText(r);
                return -1;
            }
            int w = WaitReadable(sock, 1000);
            if (w == 0) continue;
            if (w < 0) {
                o->error = L"Network error";
                return -1;
            }
            int r = recv(sock, b, n, 0);
            if (r >= 0) return r;
            int e = WSAGetLastError();
            if (e == WSAECONNRESET) return 0;
            if (e == WSAEWOULDBLOCK || e == WSAETIMEDOUT) continue;
            o->error = Fmt(L"Network error %d", e);
            return -1;
        }
    }

    int Fill()
    {
        int r = RawRecv(rbuf, sizeof rbuf);
        rpos = 0;
        rlen = r > 0 ? r : 0;
        return r;
    }

    int ReadSome(char* b, int n)
    {
        if (rpos < rlen) {
            int k = rlen - rpos;
            if (k > n) k = n;
            memcpy(b, rbuf + rpos, (size_t)k);
            rpos += k;
            return k;
        }
        return RawRecv(b, n);
    }

    bool ReadLine(std::string& line)
    {
        line.clear();
        for (;;) {
            if (rpos >= rlen) {
                int r = Fill();
                if (r <= 0) {
                    if (r == 0) o->error = L"The server closed the connection unexpectedly";
                    return false;
                }
            }
            char c = rbuf[rpos++];
            if (c == '\n') {
                if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
                return true;
            }
            line += c;
            if (line.size() > 32768) {
                o->error = L"Invalid response from the server (header too long)";
                return false;
            }
        }
    }

    bool ReadHeaders()
    {
        std::string line;
        for (;;) {
            if (!ReadLine(line)) return false;
            if (line.compare(0, 5, "HTTP/") != 0) {
                o->error = L"Invalid response from the server";
                return false;
            }
            size_t sp = line.find(' ');
            o->status = sp == std::string::npos ? 0 : atoi(line.c_str() + sp + 1);
            long long clen = -1;
            bool isChunked = false;
            location.clear();
            o->rangeStart = -1;
            o->totalLength = -1;
            for (;;) {
                if (!ReadLine(line)) return false;
                if (line.empty()) break;
                size_t colon = line.find(':');
                if (colon == std::string::npos) continue;
                std::string name = LowerA(TrimA(line.substr(0, colon)));
                std::string val = TrimA(line.substr(colon + 1));
                if (name == "content-length") clen = _atoi64(val.c_str());
                else if (name == "transfer-encoding") isChunked = LowerA(val).find("chunked") != std::string::npos;
                else if (name == "location") location = val;
                else if (name == "content-range") ParseContentRange(val, o->rangeStart, o->totalLength);
            }
            if (o->status >= 100 && o->status < 200) continue;  // e.g. "100 Continue"
            chunked = isChunked;
            o->contentLength = isChunked ? -1 : clen;
            remaining = o->contentLength;
            if (o->status == 200 && o->contentLength >= 0) o->totalLength = o->contentLength;
            return true;
        }
    }
};

HttpStream::HttpStream() : p_(new Impl) { p_->o = this; }

HttpStream::~HttpStream()
{
    p_->Close();
    delete p_;
}

void HttpStream::Close() { p_->Close(); }

bool HttpStream::Open(const std::string& urlIn, long long range, volatile LONG* abort)
{
    p_->abort = abort;
    std::string url = urlIn;
    for (int redirects = 0; redirects < 12; ++redirects) {
        p_->Close();
        status = 0;
        contentLength = rangeStart = totalLength = -1;
        Url u;
        if (!ParseUrl(url, u)) {
            error = L"Invalid download address: " + Utf8ToWide(url);
            permanent = true;
            return false;
        }
        if (!p_->Connect(u)) return false;
        std::string req = "GET " + u.path + " HTTP/1.1\r\nHost: " + u.hostHeader + "\r\nUser-Agent: " + kUserAgent +
                          "\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
        if (range > 0) req += "Range: bytes=" + I64ToStr(range) + "-\r\n";
        req += "\r\n";
        if (!p_->SendAll(req)) return false;
        if (!p_->ReadHeaders()) return false;
        if (status >= 300 && status < 400 && status != 304 && !p_->location.empty()) {
            url = ResolveUrl(u, p_->location);
            continue;
        }
        return true;
    }
    error = L"Too many redirects";
    permanent = true;
    return false;
}

int HttpStream::Read(char* buf, int len)
{
    Impl* c = p_;
    if (c->bodyDone) return 0;
    if (c->chunked) {
        if (c->chunkLeft == 0) {
            std::string line;
            if (!c->firstChunk && !c->ReadLine(line)) return aborted ? -2 : -1;  // CRLF after chunk data
            c->firstChunk = false;
            if (!c->ReadLine(line)) return aborted ? -2 : -1;
            long long size = ParseHex(TrimA(line));
            if (size <= 0) {
                while (c->ReadLine(line) && !line.empty()) {
                }
                c->bodyDone = true;
                return 0;
            }
            c->chunkLeft = size;
        }
        int want = c->chunkLeft < len ? (int)c->chunkLeft : len;
        int r = c->ReadSome(buf, want);
        if (r == 0) {
            error = L"The connection closed before the download finished";
            return -1;
        }
        if (r < 0) return r;
        c->chunkLeft -= r;
        return r;
    }
    if (c->remaining >= 0) {
        if (c->remaining == 0) {
            c->bodyDone = true;
            return 0;
        }
        int want = c->remaining < len ? (int)c->remaining : len;
        int r = c->ReadSome(buf, want);
        if (r == 0) {
            error = L"The connection closed before the download finished";
            return -1;
        }
        if (r < 0) return r;
        c->remaining -= r;
        return r;
    }
    int r = c->ReadSome(buf, len);
    if (r == 0) c->bodyDone = true;
    return r;
}

} // namespace sw
