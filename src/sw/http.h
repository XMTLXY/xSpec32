#pragma once
#include "common.h"

namespace sw {

// Minimal HTTP/1.1 GET client over Winsock, with HTTPS through the bundled mbedTLS
// (XP's own SChannel cannot do TLS 1.2). Follows redirects, supports Range requests
// and chunked transfer encoding. Blocking; meant to run on a worker thread.
class HttpStream {
public:
    HttpStream();
    ~HttpStream();

    // Connects, sends the request and reads the response headers (following redirects).
    // rangeStart > 0 asks the server to resume from that byte.
    // 'abort' is polled regularly; when it becomes non-zero the call gives up.
    bool Open(const std::string& url, long long rangeStart, volatile LONG* abort);

    // Reads body data. Returns >0 bytes, 0 at end of body, -1 on error, -2 if aborted.
    int Read(char* buf, int len);
    void Close();

    int status = 0;
    long long contentLength = -1;  // body length, -1 if unknown
    long long rangeStart = -1;     // first byte in a 206 response
    long long totalLength = -1;    // full size of the file, -1 if unknown
    bool permanent = false;        // retrying the same URL will not help
    bool aborted = false;
    std::wstring error;

    struct Impl;
private:
    Impl* p_;
};

void HttpSetInsecure(bool insecure);

} // namespace sw
