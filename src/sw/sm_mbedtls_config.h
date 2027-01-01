/* Adjustments to the default mbedTLS configuration so the result runs on Windows XP. */
#ifndef SM_MBEDTLS_CONFIG_H
#define SM_MBEDTLS_CONFIG_H

/* Default Windows entropy uses BCryptGenRandom (Vista+); use RtlGenRandom via random.c */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

/* Default uses gmtime_s, which XP's msvcrt.dll lacks; replacement in random.c */
#define MBEDTLS_PLATFORM_GMTIME_R_ALT

/* The app does its own socket handling */
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C

#endif
