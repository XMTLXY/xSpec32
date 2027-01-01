/* Random numbers and the two platform hooks mbedTLS needs on Windows XP.
 * mbedTLS 3.x uses BCryptGenRandom (Vista+) by default, so its platform entropy
 * is disabled in sm_mbedtls_config.h and RtlGenRandom (XP+) is supplied here. */
#include <windows.h>
#include <wincrypt.h>
#include <stddef.h>
#include <time.h>
#include "mbedtls/build_info.h"
#include "mbedtls/platform_util.h"

typedef BOOLEAN (WINAPI *RtlGenRandomFn)(PVOID, ULONG);

int sm_random(void *buf, size_t len)
{
    static RtlGenRandomFn fn = NULL;
    static int tried = 0;
    HCRYPTPROV prov;
    if (!tried) {
        HMODULE h = LoadLibraryW(L"advapi32.dll");
        if (h) fn = (RtlGenRandomFn)GetProcAddress(h, "SystemFunction036");
        tried = 1;
    }
    if (fn && fn(buf, (ULONG)len)) return 0;
    if (CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) {
        BOOL ok = CryptGenRandom(prov, (DWORD)len, (BYTE *)buf);
        CryptReleaseContext(prov, 0);
        if (ok) return 0;
    }
    return -1;
}

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    if (sm_random(output, len) != 0) {
        *olen = 0;
        return -1;
    }
    *olen = len;
    return 0;
}

/* XP's msvcrt.dll has no gmtime_s, which mbedTLS would otherwise use. */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm_buf)
{
    time_t t = (time_t)*tt;
    struct tm *r = gmtime(&t);
    if (!r) return NULL;
    *tm_buf = *r;
    return tm_buf;
}
