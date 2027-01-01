/* Force-included (gcc -include) into every translation unit so mbedTLS picks up our config
 * without fragile quoting on the command line. */
#define MBEDTLS_USER_CONFIG_FILE "sm_mbedtls_config.h"
