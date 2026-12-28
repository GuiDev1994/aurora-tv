/*
 * This file is part of Moonlight Embedded.
 *
 * Copyright (C) 2015-2017 Iwan Timmer
 *
 * Moonlight is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Moonlight is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Moonlight; if not, see <http://www.gnu.org/licenses/>.
 */

#include "http.h"
#include "json.h"
#include "xml.h"
#include "client.h"
#include "errors.h"
#include "priv.h"
#include "logging.h"

#include <Limelight.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <mbedtls/md.h>
#include <mbedtls/aes.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/error.h>
#include <curl/curl.h>

#include "uuidstr.h"

#if __WIN32
#include <winsock.h>
#else

#include <arpa/inet.h>

#endif

#include <assert.h>

#include "crypto.h"
#include "set_error.h"
#include "conf.h"

static int load_server_status(GS_CLIENT hnd, PSERVER_DATA server);

static int resolve_ports(GS_CLIENT hnd, const char *address, uint16_t port, uint16_t *https_port);

static bool construct_url(GS_CLIENT, char *url, size_t ulen, bool secure, const char *address, uint16_t port,
                          const char *action, const char *fmt, ...);

static bool append_param(char *url, size_t ulen, const char *param, const char *value_fmt, ...);

static bool append_params_raw(char *url, size_t ulen, const char *params);

static void append_launch_mode_param(char *url, size_t url_len, int width, int height, int fps,
                                     int client_refresh_x100, bool is_gfe);

static uint16_t server_port(const SERVER_DATA *server, bool secure);

static void bytes_to_hex(const unsigned char *in, char *out, size_t len) {
    for (int i = 0; i < len; i++) {
        sprintf(out + i * 2, "%02x", in[i]);
    }
    out[len * 2] = 0;
}

static void hex_to_bytes(const char *in, unsigned char *out, size_t maxlen, size_t *len) {
    static const uint8_t map_table[] = {
            0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 0, 0, 0, 0, 0, /* 0x30(0)-0x3F(?) */
            0, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x40(@)-0x4F(O) */
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x50(P)-0x4F(_) */
            0, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf, /* 0x60(`)-0x66(f) */
    };
    size_t inl = strlen(in);
    if (inl % 2) { return; }
    assert (maxlen >= inl / 2);
    for (int count = 0; count < inl; count += 2) {
        char ch1 = in[count], ch2 = in[count + 1];
        if (ch1 < 0x30 || ch1 > 0x66 || ch2 < 0x30 || ch2 > 0x66) { return; }
        out[count / 2] = (map_table[ch1 - 0x30] << 4 | map_table[ch2 - 0x30]) & 0xFF;
    }
    if (len) {
        *len = inl / 2;
    }
}

int gs_unpair(GS_CLIENT hnd, PSERVER_DATA server) {
    int ret = GS_OK;
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (data == NULL) {
        return GS_OUT_OF_MEMORY;
    }

    construct_url(hnd, url, sizeof(url), false, server->serverInfo.address, server_port(server, false), "unpair", NULL);
    ret = http_request(hnd->http, url, data);
    if (ret != GS_OK) {
        goto cleanup;
    }

    if (xml_status(data->memory, data->size) == GS_ERROR) {
        ret = GS_ERROR;
        goto cleanup;
    }

    ret = GS_OK;
    server->paired = false;

    cleanup:
    http_data_free(data);

    return ret;
}

struct challenge_response_t {
    unsigned char challenge[16];
    unsigned char signature[256];
    unsigned char secret[16];
};

struct pairing_secret_t {
    unsigned char secret[16];
    unsigned char signature[256];
};

int gs_pair(GS_CLIENT hnd, PSERVER_DATA server, const char *pin) {
    mbedtls_md_type_t hash_algo;
    size_t hash_length;
    if (server->serverMajorVersion >= 7) {
        // Gen 7+ uses SHA-256 hashing
        hash_algo = MBEDTLS_MD_SHA256;
        hash_length = 32;
    } else {
        // Prior to Gen 7, SHA-1 is used
        hash_algo = MBEDTLS_MD_SHA1;
        hash_length = 20;
    }
    int ret = GS_OK;
    char *result = NULL;
    char url[5120];
    HTTP_DATA *data = NULL;

    mbedtls_entropy_context entropy;
    mbedtls_entropy_init(&entropy);

    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ctr_drbg_init(&ctr_drbg);

    mbedtls_aes_context aes_enc, aes_dec;
    mbedtls_aes_init(&aes_enc);
    mbedtls_aes_init(&aes_dec);

    mbedtls_x509_crt server_cert;
    mbedtls_x509_crt_init(&server_cert);

    if ((ret = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy, NULL, 0)) != 0) {
        goto cleanup;
    }

    if (server->paired) {
        ret = gs_set_error(GS_WRONG_STATE, "Already paired");
        goto cleanup;
    }

    if (server->currentGame != 0) {
        ret = GS_WRONG_STATE;
        gs_set_error(GS_WRONG_STATE, "The computer is currently in a game. You must close the game before pairing");
        goto cleanup;
    }

    // Generate the salted pin, then create an AES key from them
    struct {
        unsigned char salt[16];
        unsigned char pin[4];
    } salted_pin;
    memcpy(salted_pin.pin, pin, 4);
    mbedtls_ctr_drbg_random(&ctr_drbg, salted_pin.salt, 16);

    char salt_hex[33];
    bytes_to_hex(salted_pin.salt, salt_hex, 16);

    unsigned char aes_key[32];

    hash_data(hash_algo, (unsigned char *) &salted_pin, sizeof(salted_pin), aes_key, NULL);

    // Send the salt and get the server cert. This doesn't have a read timeout
    // because the user must enter the PIN before the server responds
    construct_url(hnd, url, sizeof(url), false, server->serverInfo.address, server_port(server, false), "pair",
                  "devicename=%s&updateState=1&phrase=getservercert&salt=%s&clientcert=%s", hnd->device_name, salt_hex,
                  hnd->cert_hex);
    data = http_data_alloc();

    if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
        gs_set_error(ret, "Failed to request pairing. Check connection.");
        goto cleanup;
    }

    if ((ret = xml_status(data->memory, data->size)) != GS_OK) {
        gs_set_error(ret, "Host returned malformed data.");
        goto cleanup;
    } else if ((ret = xml_search(data->memory, data->size, "paired", &result)) != GS_OK) {
        gs_set_error(ret, "Host returned incorrect response.");
        goto cleanup;
    }

    if (strcmp(result, "1") != 0) {
        gs_set_error(GS_FAILED, "Pairing was declined.");
        goto cleanup;
    }

    free(result);
    result = NULL;
    // Save this cert for retrieval later
    if ((ret = xml_search(data->memory, data->size, "plaincert", &result)) != GS_OK) {
        // Attempting to pair while another device is pairing will cause GFE
        // to give an empty cert in the response.
        gs_set_error(GS_FAILED, "Failed to parse plaincert");
        goto cleanup;
    }

    if (strlen(result) / 2 > 8191) {
        gs_set_error(GS_FAILED, "Server certificate too big");
        goto cleanup;
    }

    unsigned char server_cert_str[8192];
    size_t plaincert_len = 0;
    hex_to_bytes(result, server_cert_str, sizeof(server_cert_str) - 1, &plaincert_len);
    server_cert_str[plaincert_len] = 0;

    if ((ret = mbedtls_x509_crt_parse(&server_cert, server_cert_str, plaincert_len + 1)) != 0) {
        char errstr[4096];
        mbedtls_strerror(ret, errstr, 4096);
        printf("%s\n", errstr);
        ret = gs_set_error(GS_FAILED, "Failed to parse server cert");
        goto cleanup;
    }

    mbedtls_aes_setkey_enc(&aes_enc, aes_key, 128);
    mbedtls_aes_setkey_dec(&aes_dec, aes_key, 128);

    // Generate a random challenge and encrypt it with our AES key
    unsigned char random_challenge[16];
    mbedtls_ctr_drbg_random(&ctr_drbg, random_challenge, 16);

    unsigned char encrypted_challenge[16];
    if (!crypt_data(&aes_enc, MBEDTLS_AES_ENCRYPT, random_challenge, encrypted_challenge, 16)) {
        ret = gs_set_error(GS_FAILED, "Failed to encrypt random_challenge");
        goto cleanup;
    }

    char encrypted_challenge_hex[33];
    bytes_to_hex(encrypted_challenge, encrypted_challenge_hex, 16);

    // Send the encrypted challenge to the server
    construct_url(hnd, url, sizeof(url), false, server->serverInfo.address, server_port(server, false), "pair",
                  "devicename=%s&updateState=1&clientchallenge=%s", hnd->device_name, encrypted_challenge_hex);
    if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
        goto cleanup;
    }

    free(result);
    result = NULL;
    if ((ret = xml_status(data->memory, data->size)) != GS_OK) {
        goto cleanup;
    }
    if ((ret = xml_search(data->memory, data->size, "paired", &result)) != GS_OK) {
        goto cleanup;
    }

    if (strcmp(result, "1") != 0) {
        ret = gs_set_error(GS_FAILED, "Failed pairing at stage #2");
        goto cleanup;
    }

    free(result);
    result = NULL;
    // Decode the server's response and subsequent challenge
    if (xml_search(data->memory, data->size, "challengeresponse", &result) != GS_OK) {
        ret = GS_INVALID;
        goto cleanup;
    }

    unsigned char enc_server_challenge_response[128];
    size_t challenge_resp_len;
    hex_to_bytes(result, enc_server_challenge_response, sizeof(enc_server_challenge_response), &challenge_resp_len);

    unsigned char dec_server_challenge_response[128];
    crypt_data(&aes_dec, MBEDTLS_AES_DECRYPT, enc_server_challenge_response, dec_server_challenge_response,
               challenge_resp_len);

    // Using another 16 bytes secret, compute a challenge response hash using the secret, our cert sig, and the challenge
    unsigned char client_secret[16];
    mbedtls_ctr_drbg_random(&ctr_drbg, client_secret, 16);

    struct challenge_response_t challenge_response;
    memcpy(challenge_response.challenge, &dec_server_challenge_response[hash_length],
           sizeof(challenge_response.challenge));

#if MBEDTLS_VERSION_NUMBER >= 0x03020100
    memcpy(challenge_response.signature, hnd->cert.private_sig.p, sizeof(challenge_response.signature));
#else
    memcpy(challenge_response.signature, hnd->cert.sig.p, sizeof(challenge_response.signature));
#endif
    memcpy(challenge_response.secret, client_secret, sizeof(challenge_response.secret));

    unsigned char challenge_response_hash[32];
    memset(challenge_response_hash, 0, sizeof(challenge_response_hash));
    hash_data(hash_algo, (unsigned char *) &challenge_response, sizeof(struct challenge_response_t),
              challenge_response_hash, NULL);

    unsigned char challenge_response_encrypted[32];
    crypt_data(&aes_enc, MBEDTLS_AES_ENCRYPT, challenge_response_hash, challenge_response_encrypted, 32);

    char challenge_response_hex[65];
    bytes_to_hex(challenge_response_encrypted, challenge_response_hex, 32);

    construct_url(hnd, url, sizeof(url), false, server->serverInfo.address, server_port(server, false), "pair",
                  "devicename=%s&updateState=1&serverchallengeresp=%s", hnd->device_name, challenge_response_hex);
    if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
        goto cleanup;
    }

    free(result);
    result = NULL;
    if ((ret = xml_status(data->memory, data->size)) != GS_OK) {
        goto cleanup;
    }
    if ((ret = xml_search(data->memory, data->size, "paired", &result)) != GS_OK) {
        goto cleanup;
    }

    if (strcmp(result, "1") != 0) {
        ret = gs_set_error(GS_FAILED, "Failed pairing at stage #3");
        goto cleanup;
    }

    free(result);
    result = NULL;
    // Get the server's signed secret
    if (xml_search(data->memory, data->size, "pairingsecret", &result) != GS_OK) {
        ret = GS_INVALID;
        goto cleanup;
    }

    struct pairing_secret_t pairing_secret;
    hex_to_bytes(result, (unsigned char *) &pairing_secret, sizeof(pairing_secret), NULL);

    // Ensure the authenticity of the data
    if (!verifySignature(pairing_secret.secret, sizeof(pairing_secret.secret),
                         pairing_secret.signature, sizeof(pairing_secret.signature), &server_cert)) {
        ret = gs_set_error(GS_FAILED, "MITM attack detected");
        goto cleanup;
    }

    // Ensure the server challenge matched what we expected (aka the PIN was correct)
    struct challenge_response_t expected_response_data;
    memcpy(expected_response_data.challenge, random_challenge, 16);
#if MBEDTLS_VERSION_NUMBER >= 0x03020100
    memcpy(expected_response_data.signature, server_cert.private_sig.p, 256);
#else
    memcpy(expected_response_data.signature, server_cert.sig.p, 256);
#endif
    memcpy(expected_response_data.secret, pairing_secret.secret, 16);

    unsigned char expected_hash[32];
    hash_data(hash_algo, (unsigned char *) &expected_response_data, sizeof(expected_response_data),
              expected_hash, NULL);
    if (memcmp(expected_hash, dec_server_challenge_response, hash_length) != 0) {
        // Probably got the wrong PIN
        ret = gs_set_error(GS_FAILED, "Incorrect PIN");
        goto cleanup;
    }

    // Send the server our signed secret
    struct pairing_secret_t client_pairing_secret;
    memcpy(client_pairing_secret.secret, client_secret, 16);
    size_t s_len = sizeof(client_pairing_secret.signature);
    if (!generateSignature(client_pairing_secret.secret, 16, client_pairing_secret.signature, &s_len,
                           (struct mbedtls_pk_context *) &hnd->pk, &ctr_drbg)) {
        ret = gs_set_error(GS_FAILED, "Failed to sign data");
        goto cleanup;
    }

    char client_pairing_secret_hex[sizeof(client_pairing_secret) * 2 + 1];
    bytes_to_hex((unsigned char *) &client_pairing_secret, client_pairing_secret_hex, sizeof(client_pairing_secret));

    construct_url(hnd, url, sizeof(url), false, server->serverInfo.address, server_port(server, false), "pair",
                  "devicename=%s&updateState=1&clientpairingsecret=%s", hnd->device_name, client_pairing_secret_hex);
    if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
        goto cleanup;
    }

    free(result);
    result = NULL;
    if ((ret = xml_status(data->memory, data->size)) != GS_OK) {
        goto cleanup;
    }
    if ((ret = xml_search(data->memory, data->size, "paired", &result)) != GS_OK) {
        goto cleanup;
    }

    if (strcmp(result, "1") != 0) {
        ret = gs_set_error(GS_FAILED, "Failed pairing at stage #4");
        goto cleanup;
    }

    // Do the initial challenge (seems neccessary for us to show as paired)
    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "pair",
                  "devicename=%s&updateState=1&phrase=pairchallenge", hnd->device_name);
    if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
        goto cleanup;
    }

    free(result);
    result = NULL;
    if ((ret = xml_status(data->memory, data->size)) != GS_OK) {
        goto cleanup;
    }
    if ((ret = xml_search(data->memory, data->size, "paired", &result)) != GS_OK) {
        goto cleanup;
    }

    if (strcmp(result, "1") != 0) {
        ret = gs_set_error(GS_FAILED, "Failed pairing at stage #5");
        goto cleanup;
    }

    server->paired = true;

    cleanup:
    if (ret != GS_OK) {
        gs_unpair(hnd, server);
    }

    if (result != NULL) {
        free(result);
    }

    if (data != NULL) {
        http_data_free(data);
    }

    mbedtls_aes_free(&aes_enc);
    mbedtls_aes_free(&aes_dec);
    mbedtls_entropy_free(&entropy);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_x509_crt_free(&server_cert);

    return ret;
}

int gs_applist(GS_CLIENT hnd, const SERVER_DATA *server, PAPP_LIST *list) {
    int ret = GS_OK;
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (data == NULL) {
        return gs_set_error(GS_OUT_OF_MEMORY, "Out of memory");
    }

    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "applist", NULL);
    if (http_request(hnd->http, url, data) != GS_OK) {
        ret = gs_set_error(GS_IO_ERROR, "Failed to get apps list");
    } else if (xml_status(data->memory, data->size) == GS_ERROR) {
        ret = GS_ERROR;
    } else if (xml_applist(data->memory, data->size, list) != GS_OK) {
        ret = GS_INVALID;
    }

    http_data_free(data);
    return ret;
}

static void append_launch_mode_param(char *url, size_t url_len, int width, int height, int fps,
                                     int client_refresh_x100, bool is_gfe) {
    /* Apollo and several Sunshine forks parse the third mode component with atof() and
     * store refresh rate in millihertz (119.88 -> 119880). Sending an integer (120) makes
     * them run at exactly 120 Hz even when clientRefreshRateX100 carries 11988.
     *
     * At native 4K, a fractional mode string (e.g. 3840x2160x119.88) produces a black video
     * plane on some LG webOS sets (C5). Keep mode integer at 4K; clientRefreshRateX100 is
     * still sent separately for encode pacing when NTSC is enabled. */
    const bool fractional = !is_gfe && client_refresh_x100 > 0 && (client_refresh_x100 % 100) != 0;
    const bool uhd_4k = width >= 3840 && height >= 2160;
    if (fractional && !uhd_4k) {
        append_param(url, url_len, "mode", "%dx%dx%d.%02d", width, height,
                     client_refresh_x100 / 100, client_refresh_x100 % 100);
    } else {
        append_param(url, url_len, "mode", "%dx%dx%d", width, height, fps);
    }
}

void gs_append_hdr_launch_params(char *url, size_t url_len, int supported_video_formats, bool hdr) {
    if (!(supported_video_formats & VIDEO_FORMAT_MASK_10BIT)) {
        return;
    }
    append_param(url, url_len, "hdrMode", "%d", hdr ? 1 : 0);
    append_param(url, url_len, "clientHdrCapVersion", "0");
    append_param(url, url_len, "clientHdrCapSupportedFlagsInUint32", "0");
    append_param(url, url_len, "clientHdrCapMetaDataId", "NV_STATIC_METADATA_TYPE_1");
    append_param(url, url_len, "clientHdrCapDisplayData", "0x0x0x0x0x0x0x0x0x0x0");
}

int gs_start_app(GS_CLIENT hnd, PSERVER_DATA server, STREAM_CONFIGURATION *config, int appId, bool is_gfe, bool sops,
                 bool localaudio, int gamepad_mask, const char* surround_params, bool hdr, bool force_relaunch) {
    int ret = GS_OK;
    char *result = NULL;
    HTTP_DATA *data = NULL;

    mbedtls_entropy_context entropy;
    mbedtls_entropy_init(&entropy);

    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ctr_drbg_init(&ctr_drbg);

    if ((ret = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy, NULL, 0)) != 0) {
        goto cleanup;
    }

    PDISPLAY_MODE mode = server->modes;
    bool correct_mode = false;
    while (mode != NULL) {
        if (mode->width == config->width && mode->height == config->height) {
            if (mode->refresh == config->fps) {
                correct_mode = true;
            }
        }

        mode = mode->next;
    }

    if (!correct_mode && !server->unsupported) {
        return gs_set_error(GS_NOT_SUPPORTED_MODE, "Selected mode is not supported by the host");
    }

    if (config->height >= 2160 && !server->supports4K) {
        return gs_set_error(GS_NOT_SUPPORTED_4K, "Host doesn't support 4K");
    }

    mbedtls_ctr_drbg_random(&ctr_drbg, (unsigned char *) config->remoteInputAesKey, 16);
    memset(config->remoteInputAesIv, 0, 16);
    mbedtls_ctr_drbg_random(&ctr_drbg, (unsigned char *) config->remoteInputAesIv, 4);
    uint32_t rikeyid = 0;
    memcpy(&rikeyid, config->remoteInputAesIv, 4);
    rikeyid = htonl(rikeyid);

    char url[4096];
    char rikey_hex[33];
    bytes_to_hex((unsigned char *) config->remoteInputAesKey, rikey_hex, 16);

    data = http_data_alloc();
    /* Resume only when reconnecting to the same app already running on the host.
     * Switching apps (e.g. game -> Desktop) must use launch, not resume. */
    bool reconnect_same_app = server->currentGame != 0 && server->currentGame == appId;
    /* Sunshine forks (Vibepollo/Apollo): force launch when HDR configuration changed since
     * the last session so the host renegotiates its virtual display and HDR profile.
     * Only applies to 10-bit streams where HDR profile matters. */
    bool forced_launch = !is_gfe && reconnect_same_app && force_relaunch &&
                         (config->supportedVideoFormats & VIDEO_FORMAT_MASK_10BIT);
    if (forced_launch) {
        reconnect_same_app = false;
        commons_log_info("GameStream", "Forcing launch: HDR configuration changed since last session");
    }

    if (reconnect_same_app) {
        gs_set_timeout(hnd, 120);
    } else {
        gs_set_timeout(hnd, 30);
    }

    // Using an FPS value over 60 causes SOPS to default to 720p60,
    // so force it to 0 to ensure the correct resolution is set. We
    // used to use 60 here but that locked the frame rate to 60 FPS
    // on GFE 3.20.3.
    int fps = is_gfe && config->fps > 60 ? 0 : config->fps;

    int surround_info = SURROUNDAUDIOINFO_FROM_AUDIO_CONFIGURATION(config->audioConfiguration);
    const char *action = reconnect_same_app ? "resume" : "launch";
    if (config->clientRefreshRateX100 > 0) {
        if (!is_gfe && (config->clientRefreshRateX100 % 100) != 0) {
            commons_log_info("GameStream",
                             "App %d via %s (host currentGame=%d, mode=%dx%dx%d.%02d, clientRefreshRateX100=%d)",
                             appId, action, server->currentGame, config->width, config->height,
                             config->clientRefreshRateX100 / 100, config->clientRefreshRateX100 % 100,
                             config->clientRefreshRateX100);
        } else {
            commons_log_info("GameStream",
                             "App %d via %s (host currentGame=%d, mode=%dx%dx%d, clientRefreshRateX100=%d)",
                             appId, action, server->currentGame, config->width, config->height, fps,
                             config->clientRefreshRateX100);
        }
    } else {
        commons_log_info("GameStream", "App %d via %s (host currentGame=%d, mode=%dx%dx%d)",
                         appId, action, server->currentGame, config->width, config->height, fps);
    }
    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), action,
                  "appid=%d", appId);

    append_launch_mode_param(url, sizeof(url), config->width, config->height, fps,
                             config->clientRefreshRateX100, is_gfe);
    /* Send precise fractional refresh rate (Hz * 100) so Sunshine forks that read this parameter
     * can configure their virtual display at the actual rate (e.g. 11988 = 119.88 Hz). The integer
     * `mode` FPS above stays as a fallback for hosts that don't recognize this hint. */
    if (!is_gfe && config->clientRefreshRateX100 > 0) {
        append_param(url, sizeof(url), "clientRefreshRateX100", "%d", config->clientRefreshRateX100);
        /* Many Sunshine virtual-display drivers work in millihertz; provide that form too. */
        append_param(url, sizeof(url), "displayRefreshRateMillihertz", "%d",
                     config->clientRefreshRateX100 * 10);
    }
    append_param(url, sizeof(url), "additionalStates", "1");
    append_param(url, sizeof(url), "sops", "%d", sops);
    append_param(url, sizeof(url), "rikey", "%s", rikey_hex);
    append_param(url, sizeof(url), "rikeyid", "%d", rikeyid);
    append_param(url, sizeof(url), "surroundAudioInfo", "%d", surround_info);
    if (surround_params) {
        append_param(url, sizeof(url), "surroundParams", surround_params);
    }
    append_param(url, sizeof(url), "continuousAudio", "1");
    if (!reconnect_same_app || !is_gfe) {
        gs_append_hdr_launch_params(url, sizeof(url), config->supportedVideoFormats, hdr);
        append_param(url, sizeof(url), "localAudioPlayMode", "%d", localaudio);
        append_param(url, sizeof(url), "remoteControllersBitmap", "%d", gamepad_mask);
        append_param(url, sizeof(url), "gcmap", "%d", gamepad_mask);
    }
    if (!is_gfe) {
        append_params_raw(url, sizeof(url), LiGetLaunchUrlQueryParameters());
    }

    {
        char log_url[4096];
        strncpy(log_url, url, sizeof(log_url) - 1);
        log_url[sizeof(log_url) - 1] = '\0';
        char *rikey = strstr(log_url, "rikey=");
        if (rikey != NULL) {
            char *val = rikey + 6;
            char *next = strchr(val, '&');
            if (next != NULL) {
                size_t tail = strlen(next) + 1;
                memmove(val + 8, next, tail);
            }
            memcpy(val, "REDACTED", 8);
            val[8] = '\0';
        }
        commons_log_info("GameStream", "Launch URL: %s", log_url);
    }

    ret = http_request(hnd->http, url, data);
    if (ret != GS_OK && forced_launch) {
        /* Stock Sunshine rejects launch on a live session (always 400). Fall back to resume —
         * resume on stock Sunshine still sends hdrMode and calls configure_display, so the
         * display mode switch still happens without needing a virtual-display re-prepare. */
        commons_log_info("GameStream", "Forced launch rejected (code %d); falling back to resume", ret);
        http_data_free(data);
        data = http_data_alloc();
        reconnect_same_app = true;
        action = "resume";
        construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "resume",
                      "appid=%d", appId);
        append_launch_mode_param(url, sizeof(url), config->width, config->height, fps,
                                 config->clientRefreshRateX100, is_gfe);
        if (!is_gfe && config->clientRefreshRateX100 > 0) {
            append_param(url, sizeof(url), "clientRefreshRateX100", "%d", config->clientRefreshRateX100);
            append_param(url, sizeof(url), "displayRefreshRateMillihertz", "%d", config->clientRefreshRateX100 * 10);
        }
        append_param(url, sizeof(url), "additionalStates", "1");
        append_param(url, sizeof(url), "sops", "%d", sops);
        append_param(url, sizeof(url), "rikey", "%s", rikey_hex);
        append_param(url, sizeof(url), "rikeyid", "%d", rikeyid);
        append_param(url, sizeof(url), "surroundAudioInfo", "%d", surround_info);
        if (surround_params) {
            append_param(url, sizeof(url), "surroundParams", surround_params);
        }
        append_param(url, sizeof(url), "continuousAudio", "1");
        /* Resume on non-GFE hosts always sends HDR params (!reconnect_same_app || !is_gfe = true). */
        gs_append_hdr_launch_params(url, sizeof(url), config->supportedVideoFormats, hdr);
        append_param(url, sizeof(url), "localAudioPlayMode", "%d", localaudio);
        append_param(url, sizeof(url), "remoteControllersBitmap", "%d", gamepad_mask);
        append_param(url, sizeof(url), "gcmap", "%d", gamepad_mask);
        append_params_raw(url, sizeof(url), LiGetLaunchUrlQueryParameters());
        ret = http_request(hnd->http, url, data);
    }
    if (ret != GS_OK) {
        goto cleanup;
    }
    server->currentGame = appId;

    if ((ret = xml_status(data->memory, data->size)) != GS_OK) {
        if (data->memory != NULL && data->size > 0) {
            size_t snippet_len = data->size < 512 ? data->size : 512;
            commons_log_error("GameStream", "Launch failed, XML response (first %zu bytes): %.*s", snippet_len,
                              (int) snippet_len, data->memory);
        }
        goto cleanup;
    }
    if ((ret = xml_search_ex(data->memory, data->size, "gamesession", true, &result)) != GS_OK &&
        (ret = xml_search_ex(data->memory, data->size, "resume", true, &result)) != GS_OK) {
        goto cleanup;
    }

    if (strcmp(result, "0") == 0) {
        ret = gs_set_error(GS_FAILED, "App start request failed");
        goto cleanup;
    }

    if (xml_search_ex(data->memory, data->size, "sessionUrl0", true, &result) == GS_OK) {
        server->serverInfo.rtspSessionUrl = result;
        result = NULL;
    }

    cleanup:
    if (result != NULL) {
        free(result);
    }

    if (data != NULL) {
        http_data_free(data);
    }

    mbedtls_ctr_drbg_free(&ctr_drbg);
    return ret;
}

int gs_quit_app(GS_CLIENT hnd, PSERVER_DATA server) {
    int ret = GS_OK;
    char url[4096];
    char *result = NULL;
    HTTP_DATA *data = http_data_alloc();
    if (data == NULL) {
        return gs_set_error(GS_OUT_OF_MEMORY, "Out of memory");
    }

    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "cancel", NULL);
    if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
        goto cleanup;
    }

    if ((ret = xml_status(data->memory, data->size)) != GS_OK) {
        goto cleanup;
    }
    if ((ret = xml_search(data->memory, data->size, "cancel", &result)) != GS_OK) {
        goto cleanup;
    }

    assert(result != NULL);
    if (strcmp(result, "0") == 0) {
        ret = gs_set_error(GS_FAILED, "App quit request failed");
        goto cleanup;
    }
    if (ret == GS_OK) {
        server->currentGame = 0;
    }

    cleanup:
    if (result != NULL) {
        free(result);
    }

    http_data_free(data);
    return ret;
}

int gs_get_current_game(GS_CLIENT hnd, const SERVER_DATA *server, int *current_game) {
    int ret = GS_OK;
    char url[4096];
    char *game = NULL;
    char *state = NULL;
    HTTP_DATA *data = http_data_alloc();
    if (data == NULL) {
        return gs_set_error(GS_OUT_OF_MEMORY, "Out of memory");
    }

    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "serverinfo",
                  NULL);
    if ((ret = http_request(hnd->http, url, data)) != GS_OK ||
        (ret = xml_status(data->memory, data->size)) != GS_OK ||
        (ret = xml_search(data->memory, data->size, "currentgame", &game)) != GS_OK ||
        (ret = xml_search(data->memory, data->size, "state", &state)) != GS_OK) {
        goto cleanup;
    }
    if (game == NULL || game[0] == '\0' || state == NULL || state[0] == '\0') {
        ret = gs_set_error(GS_INVALID, "The host did not say which app is running");
        goto cleanup;
    }
    /* As load_server_status does: some hosts keep the last app here after it has closed. */
    *current_game = strstr(state, "_SERVER_BUSY") != NULL ? (int) strtol(game, NULL, 0) : 0;

    cleanup:
    free(game);
    free(state);
    http_data_free(data);
    return ret;
}

int gs_download_cover(GS_CLIENT hnd, const SERVER_DATA *server, int appid, const char *path) {
    int ret = GS_OK;
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (data == NULL) {
        return GS_OUT_OF_MEMORY;
    }

    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "appasset",
                  "appid=%d&AssetType=2&AssetIdx=0", appid);
    ret = http_request(hnd->http, url, data);
    if (ret != GS_OK) {
        goto cleanup;
    }

    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        ret = gs_set_error(GS_IO_ERROR, "Failed to download cover");
        goto cleanup;
    }

    fwrite(data->memory, data->size, 1, f);
    fflush(f);
    fclose(f);

    cleanup:
    http_data_free(data);
    return ret;
}

GS_CLIENT gs_new(const char *keydir) {
    struct GS_CLIENT_T *hnd = malloc(sizeof(struct GS_CLIENT_T));
    memset(hnd, 0, sizeof(struct GS_CLIENT_T));
    if (gs_conf_load(hnd, keydir) != GS_OK) {
        free(hnd);
        return NULL;
    }

    HTTP *http = http_create(keydir);
    if (http == NULL) {
        free(hnd);
        return NULL;
    }
    hnd->http = http;
    gs_set_timeout(hnd, 5);
    gs_set_device_name(hnd, NULL);
    return hnd;
}

void gs_destroy(GS_CLIENT hnd) {
    mbedtls_pk_free(&hnd->pk);
    mbedtls_x509_crt_free(&hnd->cert);
    http_destroy(hnd->http);
    free((void *) hnd);
}

void gs_set_device_name(GS_CLIENT hnd, const char *name) {
    if (name == NULL || name[0] == '\0') {
        name = DEVICE_NAME_DEFAULT;
    }
    size_t len = strlen(name);
    if (len > DEVICE_NAME_MAX_BYTES) {
        // Cut on a UTF-8 character boundary
        len = DEVICE_NAME_MAX_BYTES;
        while (len > 0 && (name[len] & 0xC0) == 0x80) {
            len--;
        }
        if (len == 0) {
            name = DEVICE_NAME_DEFAULT;
            len = strlen(name);
        }
    }
    char *escaped = curl_easy_escape(NULL, name, (int) len);
    if (escaped == NULL) {
        strncpy(hnd->device_name, DEVICE_NAME_DEFAULT, sizeof(hnd->device_name) - 1);
        return;
    }
    strncpy(hnd->device_name, escaped, sizeof(hnd->device_name) - 1);
    hnd->device_name[sizeof(hnd->device_name) - 1] = '\0';
    curl_free(escaped);
}

void gs_set_timeout(GS_CLIENT hnd, int timeout_secs) {
    http_set_timeout(hnd->http, timeout_secs);
}

void gs_set_total_timeout(GS_CLIENT hnd, int timeout_secs) {
    http_set_total_timeout(hnd->http, timeout_secs);
}

void gs_set_user_agent(GS_CLIENT hnd, const char *user_agent) {
    http_set_user_agent(hnd->http, user_agent);
}

int gs_get_status(GS_CLIENT hnd, PSERVER_DATA server, const char *address, uint16_t port, bool unsupported) {
    LiInitializeServerInformation(&server->serverInfo);
    server->serverInfo.address = address;
    server->extPort = port;
    server->unsupported = unsupported;
    return load_server_status(hnd, server);
}

static int load_server_status(GS_CLIENT hnd, PSERVER_DATA server) {
    int ret = GS_OK;
    if (server->extPort != 0 && server->httpsPort == 0) {
        ret = resolve_ports(hnd, server->serverInfo.address, server->extPort, &server->httpsPort);
    }
    if (ret != GS_OK) {
        return ret;
    }

    char url[4096];
    int i = 0;
    do {
        char *pairedText = NULL;
        char *currentGameText = NULL;
        char *stateText = NULL;
        char *serverCodecModeSupportText = NULL;
        char *httpsPortText = NULL;
        char *externalPortText = NULL;
        char *bandwidthProbeText = NULL;
        char *nativeApiText = NULL;
        char *rustHostText = NULL;
        char *lastFailureText = NULL;

        ret = GS_INVALID;

        // Modern GFE versions don't allow serverinfo to be fetched over HTTPS if the client
        // is not already paired. Since we can't pair without knowing the server version, we
        // make another request over HTTP if the HTTPS request fails. We can't just use HTTP
        // for everything because it doesn't accurately tell us if we're paired.
        bool secure = i == 0;
        construct_url(hnd, url, sizeof(url), secure, server->serverInfo.address, server_port(server, secure),
                      "serverinfo", NULL);

        HTTP_DATA *data = http_data_alloc();
        if (data == NULL) {
            ret = GS_OUT_OF_MEMORY;
            goto cleanup;
        }
        if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
            if (i == 0 && ret == GS_FAILED) {
                ret = GS_ERROR;
            } else {
                ret = GS_IO_ERROR;
            }
            goto cleanup;
        }

        if (xml_status(data->memory, data->size) == GS_ERROR) {
            ret = GS_ERROR;
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "uniqueid", (char **) &server->uuid) != GS_OK) {
            goto cleanup;
        }
        if (xml_search(data->memory, data->size, "mac", (char **) &server->mac) != GS_OK) {
            goto cleanup;
        }
        if (xml_search(data->memory, data->size, "hostname", (char **) &server->hostname) != GS_OK) {
            server->hostname = strdup(server->serverInfo.address);
        }

        if (xml_search(data->memory, data->size, "currentgame", &currentGameText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "PairStatus", &pairedText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "appversion", (char **) &server->serverInfo.serverInfoAppVersion) !=
            GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "state", &stateText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "ServerCodecModeSupport", &serverCodecModeSupportText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "gputype", (char **) &server->gpuType) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "GsVersion", (char **) &server->gsVersion) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "GfeVersion", (char **) &server->serverInfo.serverInfoGfeVersion) !=
            GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "HttpsPort", &httpsPortText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "ExternalPort", &externalPortText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "RustHostLastFailure", &lastFailureText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "BandwidthProbeVersion", &bandwidthProbeText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "NativeApiVersion", &nativeApiText) != GS_OK) {
            goto cleanup;
        }

        if (xml_search(data->memory, data->size, "RustHostVersion", &rustHostText) != GS_OK) {
            goto cleanup;
        }

        if (xml_modelist(data->memory, data->size, &server->modes) != GS_OK) {
            goto cleanup;
        }

        // These fields are present on all version of GFE that this client supports
        if (!strlen(currentGameText) || !strlen(pairedText) || !strlen(server->serverInfo.serverInfoAppVersion) ||
            !strlen(stateText)) {
            goto cleanup;
        }

        int serverCodecModeSupport = serverCodecModeSupportText == NULL ? 0 :
                                     (int) strtol(serverCodecModeSupportText, NULL, 0);

        server->paired = pairedText != NULL && strcmp(pairedText, "1") == 0;
        server->currentGame = currentGameText == NULL ? 0 : (int) strtol(currentGameText, NULL, 0);
        server->supports4K = serverCodecModeSupport != 0;
        server->supportsHdr = serverCodecModeSupport & 0x200;
        server->serverMajorVersion = (int) strtol(server->serverInfo.serverInfoAppVersion, NULL, 0);
        // Real Nvidia host software (GeForce Experience and RTX Experience) both use the 'Mjolnir'
        // codename in the state field and no version of Sunshine does. We can use this to bypass
        // some assumptions about Nvidia hardware that don't apply to Sunshine hosts.
        server->isGfe = strstr(stateText, "MJOLNIR") != NULL;
        server->httpsPort = httpsPortText == NULL ? 0 : (int) strtol(httpsPortText, NULL, 0);
        server->extPort = externalPortText == NULL ? 0 : (int) strtol(externalPortText, NULL, 0);
        server->bandwidthProbeVersion = bandwidthProbeText == NULL ? 0 : (int) strtol(bandwidthProbeText, NULL, 10);
        server->nativeApiVersion = nativeApiText == NULL ? 0 : (int) strtol(nativeApiText, NULL, 10);
        server->isRubylight = rustHostText != NULL && rustHostText[0] != '\0';
        free(server->lastFailure);
        server->lastFailure = lastFailureText != NULL && lastFailureText[0] != 0 ? lastFailureText : NULL;
        if (server->lastFailure == NULL) {
            free(lastFailureText);
        }
        lastFailureText = NULL;

        if (strstr(stateText, "_SERVER_BUSY") == NULL) {
            // After GFE 2.8, current game remains set even after streaming
            // has ended. We emulate the old behavior by forcing it to zero
            // if streaming is not active.
            server->currentGame = 0;
        }
        ret = GS_OK;

        cleanup:
        if (data != NULL) {
            http_data_free(data);
        }

        if (pairedText != NULL) {
            free(pairedText);
        }

        if (currentGameText != NULL) {
            free(currentGameText);
        }

        if (stateText != NULL) {
            free(stateText);
        }

        if (serverCodecModeSupportText != NULL) {
            free(serverCodecModeSupportText);
        }

        if (rustHostText != NULL) {
            free(rustHostText);
        }
        free(lastFailureText);

        if (bandwidthProbeText != NULL) {
            free(bandwidthProbeText);
        }

        if (nativeApiText != NULL) {
            free(nativeApiText);
        }

        i++;
    } while (ret == GS_ERROR && i < 2);

    if (ret == GS_OK && !server->unsupported) {
        if (server->serverMajorVersion > MAX_SUPPORTED_GFE_VERSION) {
            ret = gs_set_error(GS_UNSUPPORTED_VERSION, "Ensure you're running the latest version of Moonlight "
                                                       "or downgrade GeForce Experience and try again");
        } else if (server->serverMajorVersion < MIN_SUPPORTED_GFE_VERSION) {
            ret = gs_set_error(GS_UNSUPPORTED_VERSION, "Moonlight requires a newer version of GeForce Experience. "
                                                       "Please upgrade GFE on your PC and try again.");
        }
    }

    return ret;
}

static int resolve_ports(GS_CLIENT hnd, const char *address, uint16_t port, uint16_t *https_port) {
    int ret = GS_OK;
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (data == NULL) {
        return GS_OUT_OF_MEMORY;
    }

    construct_url(hnd, url, sizeof(url), false, address, port, "serverinfo", NULL);
    if ((ret = http_request(hnd->http, url, data)) != GS_OK) {
        goto cleanup;
    }

    if (xml_status(data->memory, data->size) == GS_ERROR) {
        ret = GS_ERROR;
        goto cleanup;
    }

    char *httpsPortText = NULL;
    if (xml_search(data->memory, data->size, "HttpsPort", &httpsPortText) != GS_OK) {
        ret = GS_INVALID;
        goto cleanup;
    }

    *https_port = (uint16_t) strtol(httpsPortText, NULL, 0);

    cleanup:
    http_data_free(data);
    return ret;
}

/* scheme://host:port, with an IPv6 host in brackets and GameStream's default port for 0. */
static size_t base_url(char *url, size_t ulen, bool secure, const char *address, uint16_t port) {
    if (port == 0) {
        port = secure ? 47984 : 47989;
    }
    return (size_t) snprintf(url, ulen, strchr(address, ':') != NULL ? "%s://[%s]:%u" : "%s://%s:%u",
                             secure ? "https" : "http", address, port);
}

static bool construct_url(GS_CLIENT hnd, char *url, size_t ulen, bool secure, const char *address, uint16_t port,
                          const char *action, const char *fmt, ...) {
    uuidstr_t uuid;
    if (!uuidstr_random(&uuid)) {
        return false;
    }
    size_t w_len = base_url(url, ulen, secure, address, port);
    w_len += snprintf(url + w_len, ulen - w_len, "/%s?uniqueid=%s&uuid=%.*s", action, hnd->unique_id, 36,
                      uuid.data);
    if (fmt) {
        char params[4096];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(params, 4096, fmt, ap);
        va_end(ap);
        snprintf(url + w_len, ulen - w_len, "&%s", params);
    }
    return true;
}

static bool append_param(char *url, size_t ulen, const char *param, const char *value_fmt, ...) {
    char value[256];
    va_list ap;
    va_start(ap, value_fmt);
    vsnprintf(value, 256, value_fmt, ap);
    va_end(ap);

    size_t plen = strlen(param);
    size_t vlen = strlen(value);
    char *p = url + strlen(url);
    size_t append_len = plen + vlen + 3 /* "&param=value\0" */;
    if ((p - url) + append_len > ulen) {
        return false;
    }
    *p++ = '&';
    p = stpncpy(p, param, plen);
    *p++ = '=';
    p = stpncpy(p, value, vlen);
    *p = '\0';
    return true;
}

static bool append_params_raw(char *url, size_t ulen, const char *params) {
    char *p = url + strlen(url);
    if (params[0] == '&') {
        params++;
    }
    size_t plen = strlen(params);
    size_t append_len = plen + 2 /* "&params\0" */;
    if ((p - url) + append_len > ulen) {
        return false;
    }
    *p++ = '&';
    p = stpncpy(p, params, plen);
    *p = '\0';
    return true;
}

static uint16_t server_port(const SERVER_DATA *server, bool secure) {
    return secure ? server->httpsPort : server->extPort;
}

#define WAKE_METHOD_WOL 0
#define WAKE_METHOD_HTTP 1

static bool json_bool_field(const char *json, const char *field) {
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\":true", field);
    return strstr(json, pattern) != NULL;
}

static int json_int_field(const char *json, const char *field, int fallback) {
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\":", field);
    const char *pos = strstr(json, pattern);
    if (!pos) {
        return fallback;
    }
    pos += strlen(pattern);
    return (int) strtol(pos, NULL, 10);
}

int gs_set_bitrate(GS_CLIENT hnd, const SERVER_DATA *server, int bitrate_kbps) {
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (!data) {
        return GS_OUT_OF_MEMORY;
    }
    char args[64];
    snprintf(args, sizeof(args), "bitrate=%d", bitrate_kbps);
    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "bitrate", args);
    int ret = http_request(hnd->http, url, data);
    /* Vibepollo answers HTTP 200 and says no in the body. A body that is not XML says nothing. */
    if (ret == GS_OK && data->memory != NULL && xml_status(data->memory, data->size) == GS_ERROR) {
        ret = GS_FAILED;
    }
    http_data_free(data);
    return ret;
}

int gs_get_abr_capabilities(GS_CLIENT hnd, const SERVER_DATA *server, GS_ABR_CAPABILITIES *caps) {
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (!data || !caps) {
        http_data_free(data);
        return GS_INVALID;
    }
    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true),
                  "api/abr/capabilities", NULL);
    int ret = http_request(hnd->http, url, data);
    if (ret == GS_OK && data->memory) {
        caps->supported = json_bool_field(data->memory, "supported");
        caps->version = json_int_field(data->memory, "version", 0);
    } else {
        caps->supported = false;
        caps->version = 0;
    }
    http_data_free(data);
    return ret;
}

int gs_set_abr_mode(GS_CLIENT hnd, const SERVER_DATA *server, const GS_ABR_CONFIG *config) {
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (!data || !config) {
        http_data_free(data);
        return GS_INVALID;
    }
    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true), "api/abr", NULL);
    char payload[256];
    snprintf(payload, sizeof(payload),
             "{\"enabled\":%s,\"minBitrate\":%d,\"maxBitrate\":%d,\"mode\":\"%s\"}",
             config->enabled ? "true" : "false", config->min_bitrate, config->max_bitrate,
             config->mode ? config->mode : "balanced");
    int ret = http_post_json(hnd->http, url, payload, data);
    http_data_free(data);
    return ret;
}

int gs_report_abr_feedback(GS_CLIENT hnd, const SERVER_DATA *server, const GS_ABR_FEEDBACK *feedback,
                           GS_ABR_ACTION *action) {
    char url[4096];
    HTTP_DATA *data = http_data_alloc();
    if (!data || !feedback || !action) {
        http_data_free(data);
        return GS_INVALID;
    }
    memset(action, 0, sizeof(*action));
    construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true),
                  "api/abr/feedback", NULL);
    char payload[256];
    snprintf(payload, sizeof(payload),
             "{\"packetLoss\":%.2f,\"rttMs\":%d,\"decodeFps\":%.1f,\"droppedFrames\":%d,\"currentBitrate\":%d}",
             feedback->packet_loss, feedback->rtt_ms, feedback->decode_fps, feedback->dropped_frames,
             feedback->current_bitrate);
    int ret = http_post_json(hnd->http, url, payload, data);
    if (ret == GS_OK && data->memory) {
        int new_bitrate = json_int_field(data->memory, "newBitrate", -1);
        if (new_bitrate > 0) {
            action->has_new_bitrate = true;
            action->new_bitrate = new_bitrate;
        }
    }
    http_data_free(data);
    return ret;
}

int gs_http_wake(GS_CLIENT hnd, const char *url) {
    if (!hnd || !url || !url[0]) {
        return GS_INVALID;
    }
    HTTP_DATA *data = http_data_alloc();
    if (!data) {
        return GS_OUT_OF_MEMORY;
    }
    http_set_timeout(hnd->http, 10);
    int ret = http_request(hnd->http, (char *) url, data);
    http_data_free(data);
    return ret;
}

int gs_probe_bandwidth(GS_CLIENT hnd, const SERVER_DATA *server, GS_BANDWIDTH_PROBE *probe) {
    if (!hnd || !server || !probe) {
        return GS_INVALID;
    }
    memset(probe, 0, sizeof(*probe));
    char url[4096];
    if (!construct_url(hnd, url, sizeof(url), true, server->serverInfo.address, server_port(server, true),
                       "bandwidth-probe", "bytes=%d", GS_BANDWIDTH_PROBE_BYTES)) {
        return GS_FAILED;
    }
    HTTP_PROBE result;
    int ret = http_probe_download(hnd->http, url, GS_BANDWIDTH_PROBE_BYTES, 10, &result);
    if (ret == GS_OK) {
        probe->mbps = (double) result.bytes * 8.0 / result.seconds / 1e6;
        commons_log_info("GameStream", "Bandwidth probe: %zu bytes in %.3f s, %.1f Mbit/s", result.bytes,
                         result.seconds, probe->mbps);
    } else if (result.http_status != 0 && result.http_status != 200) {
        probe->refused_status = (int) result.http_status;
        probe->retry_after_secs = result.retry_after;
    }
    return ret;
}

static int native_request(GS_CLIENT hnd, const SERVER_DATA *server, const char *path, const char *json_body,
                          HTTP_DATA *data, GS_NATIVE_STATUS *status) {
    memset(status, 0, sizeof(*status));
    char url[1024];
    size_t w_len = base_url(url, sizeof(url), true, server->serverInfo.address, server_port(server, true));
    snprintf(url + w_len, sizeof(url) - w_len, "/api/native/v1/%s", path);
    long http_status = 0;
    int ret = http_request_keep_body(hnd->http, url, json_body, 10, data, &http_status);
    if (ret != GS_OK) {
        return ret;
    }
    status->http_status = (int) http_status;
    if (http_status >= 200 && http_status < 300) {
        return GS_OK;
    }
    char *code = gs_json_string(data->memory, data->size, "error.code");
    char *message = gs_json_string(data->memory, data->size, "error.message");
    snprintf(status->code, sizeof(status->code), "%s", code != NULL ? code : "");
    snprintf(status->message, sizeof(status->message), "%s", message != NULL ? message : "");
    free(code);
    free(message);
    commons_log_warn("GameStream", "Native %s answered HTTP %ld %s: %s", path, http_status, status->code,
                     status->message);
    if (status->message[0] != '\0') {
        return gs_set_error(GS_FAILED, "%s", status->message);
    }
    return gs_set_error(GS_FAILED, "Host answered HTTP %ld", http_status);
}

int gs_get_host_power(GS_CLIENT hnd, const SERVER_DATA *server, GS_HOST_POWER *power, GS_NATIVE_STATUS *status) {
    if (!hnd || !server || !power || !status) {
        return GS_INVALID;
    }
    memset(power, 0, sizeof(*power));
    HTTP_DATA *data = http_data_alloc();
    int ret = native_request(hnd, server, "power", NULL, data, status);
    if (ret == GS_OK && !gs_host_power_parse(data->memory, data->size, power)) {
        ret = gs_set_error(GS_INVALID, "Host answered no power state");
    }
    http_data_free(data);
    return ret;
}

bool gs_host_power_parse(const char *json, size_t len, GS_HOST_POWER *power) {
    memset(power, 0, sizeof(*power));
    if (!gs_json_bool(json, len, "restart.available", &power->restart.available) ||
        !gs_json_bool(json, len, "shutdown.available", &power->shutdown.available)) {
        return false;
    }
    power->restart.reason = gs_json_string(json, len, "restart.reason");
    power->shutdown.reason = gs_json_string(json, len, "shutdown.reason");
    power->token = gs_json_string(json, len, "token");
    gs_json_bool(json, len, "wake_from_off", &power->wake_from_off);
    power->last_refusal = gs_json_string(json, len, "last_refusal");
    return true;
}

const GS_POWER_ACTION *gs_host_power_get_action(const GS_HOST_POWER *power, GS_POWER_KIND kind) {
    return kind == GS_POWER_RESTART ? &power->restart : &power->shutdown;
}

int gs_host_power_action(GS_CLIENT hnd, const SERVER_DATA *server, GS_POWER_KIND kind, const char *token,
                         GS_NATIVE_STATUS *status) {
    if (!hnd || !server || !status || token == NULL || token[0] == '\0' ||
        strspn(token, "0123456789abcdefABCDEF") != strlen(token) || strlen(token) > 128) {
        return gs_set_error(GS_INVALID, "No power token");
    }
    char body[160];
    snprintf(body, sizeof(body), "{\"token\":\"%s\"}", token);
    const char *path = kind == GS_POWER_RESTART ? "power/restart" : "power/shutdown";
    HTTP_DATA *data = http_data_alloc();
    int ret = native_request(hnd, server, path, body, data, status);
    http_data_free(data);
    if (ret == GS_OK) {
        commons_log_info("GameStream", "Host accepted %s (HTTP %d)", path, status->http_status);
    }
    return ret;
}

void gs_host_power_clear(GS_HOST_POWER *power) {
    if (power == NULL) {
        return;
    }
    free(power->restart.reason);
    free(power->shutdown.reason);
    free(power->token);
    free(power->last_refusal);
    memset(power, 0, sizeof(*power));
}
