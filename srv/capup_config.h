/* mbed TLS 2.28's configuration for v90capup (capup.c): a TLS 1.2 client
 * that checks the server's certificate chain against roots compiled into
 * it, and nothing more. It takes the place of mbed TLS's own config.h in
 * the tree srv/Makefile unpacks and builds for capup alone
 * (OpenVPN keeps the default one, fw/mkvpn.sh).
 *
 * What the server may choose: ECDHE key exchange (P-256 or P-384)
 * with an ECDSA or RSA certificate, and AES-GCM (every Let's Encrypt server
 * offers it; ChaCha20 and X25519 left out for size). The
 * chain's signatures: RSA PKCS#1 v1.5 and ECDSA, with SHA-256, SHA-384 or
 * SHA-512 (ISRG Root X1 is RSA 4096, X2 ECDSA P-384). Nothing else: no
 * CBC, no static RSA key exchange, no TLS before 1.2, no session tickets,
 * no renegotiation, no PEM (the roots are DER), no error strings.
 *
 * V90CAPUP_TEST (the host's build for srv's tests only) adds the server
 * side and PEM, for the test's own TLS server (test/test_diagsvc.c). Ours. */
#ifndef V90D_CAPUP_CONFIG_H
#define V90D_CAPUP_CONFIG_H

/* the platform */
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE          /* certificate dates checked (capup waits for a set clock) */
#define MBEDTLS_DEPRECATED_REMOVED

/* what the handshake may use */
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_X509_CHECK_KEY_USAGE
#define MBEDTLS_X509_CHECK_EXTENDED_KEY_USAGE

/* the modules */
#define MBEDTLS_AES_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_GCM_C
#define MBEDTLS_MD_C
#define MBEDTLS_OID_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_RSA_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA512_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C

/* smaller, where speed does not matter (one upload after a call) */
#define MBEDTLS_AES_FEWER_TABLES
#define MBEDTLS_SHA256_SMALLER
#define MBEDTLS_SHA512_SMALLER
#define MBEDTLS_MPI_MAX_SIZE            512     /* 4096-bit RSA, ISRG Root X1's */
#define MBEDTLS_ECP_MAX_BITS            384
#define MBEDTLS_ECP_WINDOW_SIZE         2
#define MBEDTLS_ECP_FIXED_POINT_OPTIM   0
#define MBEDTLS_SSL_OUT_CONTENT_LEN     4096    /* ours: the request in 4 KB records */
#define MBEDTLS_SSL_CIPHERSUITES \
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, \
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, \
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256, \
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384

#ifdef V90CAPUP_TEST
#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_PEM_PARSE_C
#define MBEDTLS_BASE64_C
#endif

#include "mbedtls/check_config.h"
#endif
