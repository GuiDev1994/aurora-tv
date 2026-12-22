/*
 * Minimal SSAP client: a WebSocket (RFC 6455) over TLS to the TV's own wss://127.0.0.1:3001,
 * or plain ws://127.0.0.1:3000 where the firmware still offers it. The TV's certificate is
 * self-signed, so it is not verified; the connection never leaves the TV.
 *
 * The registration manifest is the public one LG's remote app sends (as in aiowebostv and
 * bscpylgtv): the signed permissions include WRITE_SETTINGS and WRITE_NOTIFICATION_ALERT.
 */
#include "lg_ssap.h"

#include "logging.h"

#include <mbedtls/base64.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>

#include <pbnjson.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define SSAP_TLS_PORT 3001
#define SSAP_PLAIN_PORT 3000
#define SSAP_CONNECT_MS 1500
#define SSAP_REQUEST_MS 4000
#define SSAP_MAX_MESSAGE (256 * 1024)

struct lg_ssap_t {
    int fd;
    bool tls;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    bool tls_ready;
    unsigned char rbuf[4096];
    size_t rlen, rpos;
    unsigned next_id;
    /* settings/setSystemSettings refused once: go straight to the alert from then on. */
    bool direct_set_refused;
};

static const char *const SSAP_SIGNATURE =
        "eyJhbGdvcml0aG0iOiJSU0EtU0hBMjU2Iiwia2V5SWQiOiJ0ZXN0LXNpZ25pbm"
        "ctY2VydCIsInNpZ25hdHVyZVZlcnNpb24iOjF9.hrVRgjCwXVvE2OOSpDZ58hR"
        "+59aFNwYDyjQgKk3auukd7pcegmE2CzPCa0bJ0ZsRAcKkCTJrWo5iDzNhMBWRy"
        "aMOv5zWSrthlf7G128qvIlpMT0YNY+n/FaOHE73uLrS/g7swl3/qH/BGFG2Hu4"
        "RlL48eb3lLKqTt2xKHdCs6Cd4RMfJPYnzgvI4BNrFUKsjkcu+WD4OO2A27Pq1n"
        "50cMchmcaXadJhGrOqH5YmHdOCj5NSHzJYrsW0HPlpuAx/ECMeIZYDh6RMqaFM"
        "2DXzdKX9NmmyqzJ3o/0lkk/N97gfVRLW5hA29yeAwaCViZNCP8iC9aO0q9fQoj"
        "oa7NQnAtw==";

static const char *const SSAP_MANIFEST_FMT =
        "{\"forcePairing\":false,\"pairingType\":\"PROMPT\",%s"
        "\"manifest\":{\"manifestVersion\":1,\"appVersion\":\"1.1\","
        "\"signed\":{\"created\":\"20140509\",\"appId\":\"com.lge.test\",\"vendorId\":\"com.lge\","
        "\"localizedAppNames\":{\"\":\"LG Remote App\",\"ko-KR\":\"\xeb\xa6\xac\xeb\xaa\xa8\xec\xbb\xa8 "
        "\xec\x95\xb1\",\"zxx-XX\":\"\xd0\x9b\xd0\x93 R\xd1\x8d\xd0\xbcot\xd1\x8d A\xd0\x9f\xd0\x9f\"},"
        "\"localizedVendorNames\":{\"\":\"LG Electronics\"},"
        "\"permissions\":[\"TEST_SECURE\",\"CONTROL_INPUT_TEXT\",\"CONTROL_MOUSE_AND_KEYBOARD\","
        "\"READ_INSTALLED_APPS\",\"READ_LGE_SDX\",\"READ_NOTIFICATIONS\",\"SEARCH\",\"WRITE_SETTINGS\","
        "\"WRITE_NOTIFICATION_ALERT\",\"CONTROL_POWER\",\"READ_CURRENT_CHANNEL\",\"READ_RUNNING_APPS\","
        "\"READ_UPDATE_INFO\",\"UPDATE_FROM_REMOTE_APP\",\"READ_LGE_TV_INPUT_EVENTS\",\"READ_TV_CURRENT_TIME\"],"
        "\"serial\":\"2f930e2d2cfe083771f68e4fe7bb07\"},"
        "\"permissions\":[\"LAUNCH\",\"LAUNCH_WEBAPP\",\"APP_TO_APP\",\"CLOSE\",\"TEST_OPEN\",\"TEST_PROTECTED\","
        "\"CONTROL_AUDIO\",\"CONTROL_DISPLAY\",\"CONTROL_INPUT_JOYSTICK\",\"CONTROL_INPUT_MEDIA_RECORDING\","
        "\"CONTROL_INPUT_MEDIA_PLAYBACK\",\"CONTROL_INPUT_TV\",\"CONTROL_POWER\",\"CONTROL_TV_SCREEN\","
        "\"READ_APP_STATUS\",\"READ_CURRENT_CHANNEL\",\"READ_INPUT_DEVICE_LIST\",\"READ_NETWORK_STATE\","
        "\"READ_RUNNING_APPS\",\"READ_TV_CHANNEL_LIST\",\"WRITE_NOTIFICATION_TOAST\",\"READ_POWER_STATE\","
        "\"READ_COUNTRY_INFO\",\"CONTROL_INPUT_TEXT\",\"CONTROL_MOUSE_AND_KEYBOARD\",\"READ_INSTALLED_APPS\","
        "\"READ_SETTINGS\"],"
        "\"signatures\":[{\"signatureVersion\":1,\"signature\":\"%s\"}]}}";

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- transport ---- */

static int connect_local(int port) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons((uint16_t) port)};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(fd, (struct sockaddr *) &addr, sizeof(addr));
    if (rc != 0 && errno == EINPROGRESS) {
        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        if (poll(&pfd, 1, SSAP_CONNECT_MS) == 1) {
            int err = 0;
            socklen_t len = sizeof(err);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
            rc = err == 0 ? 0 : -1;
        } else {
            rc = -1;
        }
    }
    if (rc != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, flags);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    ssize_t n = send(*(int *) ctx, buf, len, MSG_NOSIGNAL);
    if (n < 0) {
        return errno == EAGAIN || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : -1;
    }
    return (int) n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    ssize_t n = recv(*(int *) ctx, buf, len, 0);
    if (n < 0) {
        return errno == EAGAIN || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : -1;
    }
    return n == 0 ? MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY : (int) n;
}

static bool io_write(lg_ssap_t *s, const unsigned char *buf, size_t len) {
    while (len > 0) {
        int n;
        if (s->tls) {
            n = mbedtls_ssl_write(&s->ssl, buf, len);
            if (n == MBEDTLS_ERR_SSL_WANT_WRITE || n == MBEDTLS_ERR_SSL_WANT_READ) {
                continue;
            }
        } else {
            n = (int) send(s->fd, buf, len, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) {
                continue;
            }
        }
        if (n <= 0) {
            return false;
        }
        buf += n;
        len -= (size_t) n;
    }
    return true;
}

/* Fills rbuf with whatever arrives before the deadline. */
static bool io_fill(lg_ssap_t *s, long long deadline) {
    if (s->rpos < s->rlen) {
        return true;
    }
    s->rpos = s->rlen = 0;
    for (;;) {
        if (!s->tls || mbedtls_ssl_get_bytes_avail(&s->ssl) == 0) {
            long long left = deadline - now_ms();
            if (left <= 0) {
                return false;
            }
            struct pollfd pfd = {.fd = s->fd, .events = POLLIN};
            int pr = poll(&pfd, 1, (int) left);
            if (pr < 0 && errno == EINTR) {
                continue;
            }
            if (pr <= 0) {
                return false;
            }
        }
        int n;
        if (s->tls) {
            n = mbedtls_ssl_read(&s->ssl, s->rbuf, sizeof(s->rbuf));
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                continue;
            }
        } else {
            n = (int) recv(s->fd, s->rbuf, sizeof(s->rbuf), 0);
            if (n < 0 && errno == EINTR) {
                continue;
            }
        }
        if (n <= 0) {
            return false;
        }
        s->rlen = (size_t) n;
        return true;
    }
}

static bool io_read_exact(lg_ssap_t *s, unsigned char *out, size_t len, long long deadline) {
    while (len > 0) {
        if (!io_fill(s, deadline)) {
            return false;
        }
        size_t take = s->rlen - s->rpos;
        if (take > len) {
            take = len;
        }
        memcpy(out, s->rbuf + s->rpos, take);
        s->rpos += take;
        out += take;
        len -= take;
    }
    return true;
}

static bool tls_start(lg_ssap_t *s) {
    mbedtls_ssl_init(&s->ssl);
    mbedtls_ssl_config_init(&s->conf);
    mbedtls_entropy_init(&s->entropy);
    mbedtls_ctr_drbg_init(&s->drbg);
    s->tls_ready = true;
    static const char pers[] = "aurora-ssap";
    if (mbedtls_ctr_drbg_seed(&s->drbg, mbedtls_entropy_func, &s->entropy, (const unsigned char *) pers,
                              sizeof(pers) - 1) != 0 ||
        mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        return false;
    }
    /* The TV's own self-signed certificate, on loopback. */
    mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&s->conf, mbedtls_ctr_drbg_random, &s->drbg);
    if (mbedtls_ssl_setup(&s->ssl, &s->conf) != 0) {
        return false;
    }
    mbedtls_ssl_set_bio(&s->ssl, &s->fd, bio_send, bio_recv, NULL);
    long long deadline = now_ms() + SSAP_CONNECT_MS * 2;
    for (;;) {
        int rc = mbedtls_ssl_handshake(&s->ssl);
        if (rc == 0) {
            return true;
        }
        if ((rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) || now_ms() > deadline) {
            commons_log_info("SSAP", "TLS handshake failed: -0x%04x", (unsigned) -rc);
            return false;
        }
        struct pollfd pfd = {.fd = s->fd, .events = rc == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT};
        poll(&pfd, 1, 200);
    }
}

static void transport_close(lg_ssap_t *s) {
    if (s->tls_ready) {
        if (s->fd >= 0) {
            mbedtls_ssl_close_notify(&s->ssl);
        }
        mbedtls_ssl_free(&s->ssl);
        mbedtls_ssl_config_free(&s->conf);
        mbedtls_ctr_drbg_free(&s->drbg);
        mbedtls_entropy_free(&s->entropy);
        s->tls_ready = false;
    }
    if (s->fd >= 0) {
        close(s->fd);
        s->fd = -1;
    }
    s->rlen = s->rpos = 0;
}

/* ---- WebSocket ---- */

static void random_bytes(lg_ssap_t *s, unsigned char *out, size_t len) {
    if (s->tls_ready && mbedtls_ctr_drbg_random(&s->drbg, out, len) == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = (unsigned char) (rand() & 0xFF);
    }
}

static bool ws_upgrade(lg_ssap_t *s, int port) {
    unsigned char nonce[16];
    random_bytes(s, nonce, sizeof(nonce));
    unsigned char key[32];
    size_t key_len = 0;
    mbedtls_base64_encode(key, sizeof(key), &key_len, nonce, sizeof(nonce));
    char req[320];
    int n = snprintf(req, sizeof(req),
                     "GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %.*s\r\nSec-WebSocket-Version: 13\r\n\r\n",
                     port, (int) key_len, key);
    if (n <= 0 || !io_write(s, (const unsigned char *) req, (size_t) n)) {
        return false;
    }
    char head[1024];
    size_t used = 0;
    long long deadline = now_ms() + SSAP_CONNECT_MS * 2;
    while (used + 1 < sizeof(head)) {
        if (!io_read_exact(s, (unsigned char *) head + used, 1, deadline)) {
            return false;
        }
        used++;
        if (used >= 4 && memcmp(head + used - 4, "\r\n\r\n", 4) == 0) {
            head[used] = '\0';
            bool ok = strncmp(head, "HTTP/1.1 101", 12) == 0;
            if (!ok) {
                commons_log_info("SSAP", "upgrade refused: %.40s", head);
            }
            return ok;
        }
    }
    return false;
}

static bool ws_send(lg_ssap_t *s, int opcode, const char *data, size_t len) {
    unsigned char header[14];
    size_t h = 0;
    header[h++] = (unsigned char) (0x80 | opcode);
    if (len < 126) {
        header[h++] = (unsigned char) (0x80 | len);
    } else if (len <= 0xFFFF) {
        header[h++] = 0x80 | 126;
        header[h++] = (unsigned char) (len >> 8);
        header[h++] = (unsigned char) len;
    } else {
        header[h++] = 0x80 | 127;
        for (int i = 7; i >= 0; i--) {
            header[h++] = (unsigned char) ((uint64_t) len >> (i * 8));
        }
    }
    unsigned char mask[4];
    random_bytes(s, mask, 4);
    memcpy(header + h, mask, 4);
    h += 4;
    unsigned char *frame = malloc(h + len);
    if (frame == NULL) {
        return false;
    }
    memcpy(frame, header, h);
    for (size_t i = 0; i < len; i++) {
        frame[h + i] = (unsigned char) data[i] ^ mask[i & 3];
    }
    bool ok = io_write(s, frame, h + len);
    free(frame);
    return ok;
}

/* One whole text message, or NULL on timeout / close / error. */
static char *ws_recv(lg_ssap_t *s, long long deadline) {
    char *msg = NULL;
    size_t msg_len = 0;
    for (;;) {
        unsigned char hdr[2];
        if (!io_read_exact(s, hdr, 2, deadline)) {
            break;
        }
        bool fin = (hdr[0] & 0x80) != 0;
        int opcode = hdr[0] & 0x0F;
        bool masked = (hdr[1] & 0x80) != 0;
        uint64_t len = hdr[1] & 0x7F;
        if (len == 126) {
            unsigned char ext[2];
            if (!io_read_exact(s, ext, 2, deadline)) {
                break;
            }
            len = ((uint64_t) ext[0] << 8) | ext[1];
        } else if (len == 127) {
            unsigned char ext[8];
            if (!io_read_exact(s, ext, 8, deadline)) {
                break;
            }
            len = 0;
            for (int i = 0; i < 8; i++) {
                len = (len << 8) | ext[i];
            }
        }
        unsigned char mask[4] = {0};
        if (masked && !io_read_exact(s, mask, 4, deadline)) {
            break;
        }
        if (len > SSAP_MAX_MESSAGE || msg_len + len > SSAP_MAX_MESSAGE) {
            break;
        }
        unsigned char *payload = malloc((size_t) len + 1);
        if (payload == NULL || !io_read_exact(s, payload, (size_t) len, deadline)) {
            free(payload);
            break;
        }
        for (uint64_t i = 0; masked && i < len; i++) {
            payload[i] ^= mask[i & 3];
        }
        if (opcode == 0x9) { /* ping */
            ws_send(s, 0xA, (const char *) payload, (size_t) len);
            free(payload);
            continue;
        }
        if (opcode == 0x8) { /* close */
            free(payload);
            break;
        }
        if (opcode == 0xA) {
            free(payload);
            continue;
        }
        char *grown = realloc(msg, msg_len + (size_t) len + 1);
        if (grown == NULL) {
            free(payload);
            break;
        }
        msg = grown;
        memcpy(msg + msg_len, payload, (size_t) len);
        msg_len += (size_t) len;
        msg[msg_len] = '\0';
        free(payload);
        if (fin) {
            return msg;
        }
    }
    free(msg);
    return NULL;
}

/* ---- SSAP messages ---- */

typedef struct {
    jdomparser_ref parser;
    jvalue_ref root;
} json_doc_t;

static bool json_parse(json_doc_t *doc, const char *text) {
    JSchemaInfo schema;
    jschema_info_init(&schema, jschema_all(), NULL, NULL);
    doc->parser = jdomparser_create(&schema, 0);
    doc->root = NULL;
    if (doc->parser == NULL || !jdomparser_feed(doc->parser, text, (int) strlen(text)) ||
        !jdomparser_end(doc->parser)) {
        return false;
    }
    doc->root = jdomparser_get_result(doc->parser);
    return jis_object(doc->root);
}

static void json_free(json_doc_t *doc) {
    /* jdomparser_get_result() hands out its own reference. */
    if (doc->root != NULL) {
        j_release(&doc->root);
    }
    if (doc->parser != NULL) {
        jdomparser_release(&doc->parser);
    }
    doc->root = NULL;
}

static bool json_str_eq(jvalue_ref v, const char *s) {
    if (!jis_string(v)) {
        return false;
    }
    raw_buffer b = jstring_get_fast(v);
    return b.m_str != NULL && b.m_len == strlen(s) && memcmp(b.m_str, s, b.m_len) == 0;
}

static char *json_value_dup(jvalue_ref v) {
    if (jis_string(v)) {
        raw_buffer b = jstring_get_fast(v);
        return b.m_str != NULL ? strndup(b.m_str, b.m_len) : NULL;
    }
    if (jis_number(v)) {
        int32_t i = 0;
        if (jnumber_get_i32(v, &i) == CONV_OK) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%d", (int) i);
            return strdup(buf);
        }
    }
    return NULL;
}

static bool payload_return_true(jvalue_ref root) {
    jvalue_ref payload = jobject_get(root, J_CSTR_TO_BUF("payload"));
    bool ok = false;
    if (jis_object(payload)) {
        jvalue_ref rv = jobject_get(payload, J_CSTR_TO_BUF("returnValue"));
        if (jis_boolean(rv)) {
            jboolean_get(rv, &ok);
        }
    }
    return ok;
}

/* Sends a request and waits for the message answering it. doc is filled on success. */
static bool ssap_request(lg_ssap_t *s, const char *uri, const char *payload, json_doc_t *doc) {
    char id[24];
    snprintf(id, sizeof(id), "aurora_%u", ++s->next_id);
    size_t need = strlen(uri) + strlen(payload) + 96;
    char *msg = malloc(need);
    if (msg == NULL) {
        return false;
    }
    int n = snprintf(msg, need, "{\"id\":\"%s\",\"type\":\"request\",\"uri\":\"%s\",\"payload\":%s}", id, uri,
                     payload);
    bool sent = n > 0 && ws_send(s, 0x1, msg, (size_t) n);
    free(msg);
    if (!sent) {
        return false;
    }
    long long deadline = now_ms() + SSAP_REQUEST_MS;
    for (;;) {
        char *text = ws_recv(s, deadline);
        if (text == NULL) {
            return false;
        }
        json_doc_t d;
        bool parsed = json_parse(&d, text);
        free(text);
        if (parsed && json_str_eq(jobject_get(d.root, J_CSTR_TO_BUF("id")), id)) {
            *doc = d;
            return true;
        }
        json_free(&d);
    }
}

static char *read_key(const char *path) {
    FILE *fp = path != NULL ? fopen(path, "r") : NULL;
    if (fp == NULL) {
        return NULL;
    }
    char buf[128];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
        buf[--n] = '\0';
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '"' || buf[i] == '\\') {
            return NULL;
        }
    }
    return n > 0 ? strdup(buf) : NULL;
}

static void write_key(const char *path, const char *key) {
    FILE *fp = path != NULL ? fopen(path, "w") : NULL;
    if (fp == NULL) {
        return;
    }
    fputs(key, fp);
    fclose(fp);
}

static lg_ssap_result_t ssap_register(lg_ssap_t *s, const char *key_path, int prompt_timeout_ms,
                                      lg_ssap_prompt_cb on_prompt, void *userdata) {
    char *key = read_key(key_path);
    char key_field[160] = "";
    if (key != NULL) {
        snprintf(key_field, sizeof(key_field), "\"client-key\":\"%s\",", key);
    }
    size_t need = strlen(SSAP_MANIFEST_FMT) + strlen(SSAP_SIGNATURE) + sizeof(key_field) + 64;
    char *payload = malloc(need);
    if (payload == NULL) {
        free(key);
        return LG_SSAP_NO_SERVICE;
    }
    snprintf(payload, need, SSAP_MANIFEST_FMT, key_field, SSAP_SIGNATURE);
    size_t msg_need = strlen(payload) + 64;
    char *msg = malloc(msg_need);
    int n = msg != NULL ? snprintf(msg, msg_need, "{\"type\":\"register\",\"id\":\"register_0\",\"payload\":%s}",
                                   payload) : -1;
    free(payload);
    bool sent = n > 0 && ws_send(s, 0x1, msg, (size_t) n);
    free(msg);
    if (!sent) {
        free(key);
        return LG_SSAP_NO_SERVICE;
    }
    long long deadline = now_ms() + (key != NULL ? SSAP_REQUEST_MS : 0) + prompt_timeout_ms;
    lg_ssap_result_t result = LG_SSAP_TIMEOUT;
    bool prompted = false;
    for (;;) {
        char *text = ws_recv(s, deadline);
        if (text == NULL) {
            break;
        }
        json_doc_t d;
        bool parsed = json_parse(&d, text);
        free(text);
        if (!parsed || !json_str_eq(jobject_get(d.root, J_CSTR_TO_BUF("id")), "register_0")) {
            json_free(&d);
            continue;
        }
        jvalue_ref type = jobject_get(d.root, J_CSTR_TO_BUF("type"));
        if (json_str_eq(type, "registered")) {
            jvalue_ref payload_v = jobject_get(d.root, J_CSTR_TO_BUF("payload"));
            char *new_key = jis_object(payload_v) ? json_value_dup(jobject_get(payload_v, J_CSTR_TO_BUF("client-key")))
                                                  : NULL;
            if (new_key != NULL && (key == NULL || strcmp(new_key, key) != 0)) {
                write_key(key_path, new_key);
                commons_log_info("SSAP", "paired, client key saved");
            }
            free(new_key);
            json_free(&d);
            result = LG_SSAP_OK;
            break;
        }
        if (json_str_eq(type, "error")) {
            const char *err = jvalue_stringify(d.root);
            commons_log_warn("SSAP", "registration refused: %.160s", err != NULL ? err : "?");
            json_free(&d);
            result = LG_SSAP_DENIED;
            break;
        }
        if (!prompted && json_str_eq(type, "response")) {
            /* {"pairingType":"PROMPT"}: the TV is asking the user now. */
            prompted = true;
            commons_log_info("SSAP", "waiting for the user at the TV's prompt");
            if (on_prompt != NULL) {
                on_prompt(userdata);
            }
            deadline = now_ms() + prompt_timeout_ms;
        }
        json_free(&d);
    }
    free(key);
    return result;
}

lg_ssap_result_t lg_ssap_open(lg_ssap_t **out, const char *key_path, int prompt_timeout_ms,
                              lg_ssap_prompt_cb on_prompt, void *userdata) {
    *out = NULL;
    lg_ssap_t *s = calloc(1, sizeof(lg_ssap_t));
    if (s == NULL) {
        return LG_SSAP_NO_SERVICE;
    }
    s->fd = -1;
    static const struct {
        int port;
        bool tls;
    } routes[] = {{SSAP_TLS_PORT, true}, {SSAP_PLAIN_PORT, false}};
    bool up = false;
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]) && !up; i++) {
        s->fd = connect_local(routes[i].port);
        if (s->fd < 0) {
            commons_log_info("SSAP", "port %d: no answer", routes[i].port);
            continue;
        }
        s->tls = routes[i].tls;
        if ((!s->tls || tls_start(s)) && ws_upgrade(s, routes[i].port)) {
            commons_log_info("SSAP", "connected on %s://127.0.0.1:%d", s->tls ? "wss" : "ws", routes[i].port);
            up = true;
        } else {
            transport_close(s);
        }
    }
    if (!up) {
        free(s);
        return LG_SSAP_NO_SERVICE;
    }
    lg_ssap_result_t result = ssap_register(s, key_path, prompt_timeout_ms, on_prompt, userdata);
    if (result != LG_SSAP_OK) {
        lg_ssap_close(s);
        return result;
    }
    *out = s;
    return LG_SSAP_OK;
}

void lg_ssap_close(lg_ssap_t *ssap) {
    if (ssap == NULL) {
        return;
    }
    if (ssap->fd >= 0) {
        ws_send(ssap, 0x8, "", 0);
    }
    transport_close(ssap);
    free(ssap);
}

char *lg_ssap_get_setting(lg_ssap_t *ssap, const char *category, const char *key) {
    char payload[256];
    snprintf(payload, sizeof(payload), "{\"category\":\"%s\",\"keys\":[\"%s\"]}", category, key);
    json_doc_t d;
    if (!ssap_request(ssap, "ssap://settings/getSystemSettings", payload, &d)) {
        return NULL;
    }
    char *value = NULL;
    jvalue_ref p = jobject_get(d.root, J_CSTR_TO_BUF("payload"));
    if (jis_object(p)) {
        jvalue_ref settings = jobject_get(p, J_CSTR_TO_BUF("settings"));
        if (jis_object(settings)) {
            value = json_value_dup(jobject_get(settings, j_cstr_to_buffer(key)));
        }
    }
    if (value == NULL) {
        const char *raw = jvalue_stringify(d.root);
        commons_log_info("SSAP", "get %s.%s: %.160s", category, key, raw != NULL ? raw : "?");
    }
    json_free(&d);
    return value;
}

bool lg_ssap_set_settings(lg_ssap_t *ssap, const char *category, const char *settings_json) {
    char params[512];
    snprintf(params, sizeof(params), "{\"category\":\"%s\",\"settings\":%s}", category, settings_json);
    json_doc_t d;
    if (!ssap->direct_set_refused) {
        if (ssap_request(ssap, "ssap://settings/setSystemSettings", params, &d)) {
            bool ok = payload_return_true(d.root);
            if (!ok) {
                const char *raw = jvalue_stringify(d.root);
                commons_log_info("SSAP", "direct set refused, using the alert: %.160s", raw != NULL ? raw : "?");
                ssap->direct_set_refused = true;
            }
            json_free(&d);
            if (ok) {
                return true;
            }
        } else {
            return false;
        }
    }
    /* The alert runs its onclose call as the system, with the TV's own rights. */
    static const char *const luna = "luna://com.webos.settingsservice/setSystemSettings";
    char alert[1600];
    snprintf(alert, sizeof(alert),
             "{\"message\":\" \",\"buttons\":[{\"label\":\"\",\"onClick\":\"%s\",\"params\":%s}],"
             "\"onclose\":{\"uri\":\"%s\",\"params\":%s},\"onfail\":{\"uri\":\"%s\",\"params\":%s}}",
             luna, params, luna, params, luna, params);
    if (!ssap_request(ssap, "ssap://system.notifications/createAlert", alert, &d)) {
        return false;
    }
    char *alert_id = NULL;
    jvalue_ref p = jobject_get(d.root, J_CSTR_TO_BUF("payload"));
    if (jis_object(p)) {
        alert_id = json_value_dup(jobject_get(p, J_CSTR_TO_BUF("alertId")));
    }
    if (alert_id == NULL) {
        const char *raw = jvalue_stringify(d.root);
        commons_log_warn("SSAP", "createAlert refused: %.160s", raw != NULL ? raw : "?");
        json_free(&d);
        return false;
    }
    json_free(&d);
    for (char *c = alert_id; *c; c++) {
        if (*c == '"' || *c == '\\') {
            *c = '_';
        }
    }
    char close_payload[192];
    snprintf(close_payload, sizeof(close_payload), "{\"alertId\":\"%s\"}", alert_id);
    free(alert_id);
    if (!ssap_request(ssap, "ssap://system.notifications/closeAlert", close_payload, &d)) {
        return false;
    }
    bool ok = payload_return_true(d.root);
    json_free(&d);
    return ok;
}
