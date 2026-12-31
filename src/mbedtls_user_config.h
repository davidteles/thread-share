/* Changes to Mbed TLS's default configuration: add the handshake Thread uses, drop what isn't needed. */
#define MBEDTLS_KEY_EXCHANGE_ECJPAKE_ENABLED
#undef MBEDTLS_SSL_PROTO_TLS1_3
