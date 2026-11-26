/* Minimal TLS 1.2 client for HTTPS sources, backed by vendored mbedTLS.
   No curl, no wget, no libssl: just sockets + a trusted CA bundle. */
#include "thigh.h"
#include "tls.h"

#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/x509.h"
#include "mbedtls/error.h"

static void tls_error(char **err, const char *what, int code)
{
    char msg[256];
    mbedtls_strerror(code, msg, sizeof(msg));
    if (asprintf(err, "%s: %s", what, msg) < 0) *err = strdup(what);
}

void *https_get_raw(const char *host, const char *port, const char *path,
                    size_t *out_len, char **err)
{
    const char *ca_bundle = getenv("THIGH_CA_BUNDLE");
    if (!ca_bundle || !*ca_bundle) ca_bundle = "/etc/ssl/certs/ca-certificates.crt";
    if (!port || !*port) port = "443";
    if (!path || !*path) path = "/";

    mbedtls_net_context fd;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt cacert;

    mbedtls_net_init(&fd);
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_x509_crt_init(&cacert);

    void *out = NULL;
    int rc = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                                   (const unsigned char *)"thigh", 5);
    if (rc != 0) { tls_error(err, "RNG seed failed", rc); goto done; }

    rc = mbedtls_x509_crt_parse_file(&cacert, ca_bundle);
    if (rc != 0) {
        tls_error(err, "cannot load CA bundle", rc);
        goto done;
    }

    rc = mbedtls_net_connect(&fd, host, port, MBEDTLS_NET_PROTO_TCP);
    if (rc != 0) { tls_error(err, "TLS connect failed", rc); goto done; }

    rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) { tls_error(err, "TLS config failed", rc); goto done; }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf, &cacert, NULL);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr_drbg);

    rc = mbedtls_ssl_setup(&ssl, &conf);
    if (rc != 0) { tls_error(err, "TLS setup failed", rc); goto done; }
    rc = mbedtls_ssl_set_hostname(&ssl, host);
    if (rc != 0) { tls_error(err, "TLS hostname failed", rc); goto done; }
    mbedtls_ssl_set_bio(&ssl, &fd, mbedtls_net_send, mbedtls_net_recv, NULL);

    rc = mbedtls_ssl_handshake(&ssl);
    if (rc != 0) { tls_error(err, "TLS handshake failed", rc); goto done; }
    uint32_t flags = mbedtls_ssl_get_verify_result(&ssl);
    if (flags != 0) {
        char buf[512];
        mbedtls_x509_crt_verify_info(buf, sizeof(buf), "certificate verify failed: ", flags);
        *err = strdup(buf);
        goto done;
    }

    char req[8192];
    int rn = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: thigh/%s\r\n"
        "Connection: close\r\nAccept: */*\r\n\r\n",
        path, host, THIGH_VERSION);
    if (rn < 0 || (size_t)rn >= sizeof(req)) {
        *err = strdup("request too long");
        goto done;
    }
    size_t sent = 0;
    while (sent < (size_t)rn) {
        rc = mbedtls_ssl_write(&ssl, (const unsigned char *)req + sent, (size_t)rn - sent);
        if (rc > 0) { sent += (size_t)rc; continue; }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        tls_error(err, "TLS send failed", rc);
        goto done;
    }

    size_t cap = 65536, n = 0;
    out = malloc(cap);
    if (!out) { *err = strdup("out of memory"); goto done; }
    unsigned char buf[8192];
    for (;;) {
        if (n + sizeof(buf) > cap) {
            cap *= 2;
            void *tmp = realloc(out, cap);
            if (!tmp) { free(out); out = NULL; *err = strdup("out of memory"); goto done; }
            out = tmp;
        }
        rc = mbedtls_ssl_read(&ssl, buf, sizeof(buf));
        if (rc > 0) { memcpy((char *)out + n, buf, (size_t)rc); n += (size_t)rc; continue; }
        if (rc == 0 || rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) break;
        tls_error(err, "TLS read failed", rc);
        free(out); out = NULL;
        goto done;
    }
    mbedtls_ssl_close_notify(&ssl);
    *out_len = n;

done:
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_x509_crt_free(&cacert);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    mbedtls_net_free(&fd);
    return out;
}
