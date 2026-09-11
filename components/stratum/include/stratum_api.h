#ifndef STRATUM_API_H
#define STRATUM_API_H

#include <stdint.h>
#include <stdbool.h>
#include <sys/time.h>
#include <esp_transport.h>
#include "miner_job.h"
#include "stratum_rx_stream.h"

#define MAX_REQUEST_IDS 1024
#define MAX_POOL_MESSAGE_LEN 256
#define STRATUM_V1_MAX_JSON_LINE_SIZE 16384

typedef enum {
    STRATUM_V1_RX_OK = 0,
    STRATUM_V1_RX_PARSE_ERROR,
    STRATUM_V1_RX_TRANSPORT_ERROR,
} stratum_v1_rx_status_t;

typedef enum
{
    METHOD_UNKNOWN,
    MINING_NOTIFY,
    MINING_SET_DIFFICULTY,
    MINING_SET_VERSION_MASK,
    MINING_SET_EXTRANONCE,
    MINING_PING,
    STRATUM_RESULT,
    STRATUM_RESULT_SUBSCRIBE,
    STRATUM_RESULT_CONFIGURE,
    CLIENT_RECONNECT,
    CLIENT_SHOW_MESSAGE,
    CLIENT_GET_VERSION,
} stratum_method;

typedef enum {
    STRATUM_PROTOCOL_UNKNOWN = 0,
    STRATUM_PROTOCOL_V1 = 1,
    STRATUM_PROTOCOL_V2 = 2,
} stratum_protocol_t;

#define STRATUM_V1 "SV1"
#define STRATUM_V2 "SV2"

stratum_protocol_t stratum_protocol_from_string(const char *s);
const char *stratum_protocol_to_string(stratum_protocol_t p);

typedef enum
{
    DISABLED = 0,
    BUNDLED_CRT = 1,
    CUSTOM_CRT = 2,
} tls_mode;

typedef struct StratumApiV1Message
{
    char *extranonce_str;
    int extranonce_2_len;

    int message_id;
    // Indicates the type of request the message represents.
    stratum_method method;

    // Pointer to miner_job_t destination for mining.notify (zero-copy)
    miner_job_t *job;
    // mining.set_difficulty
    double new_difficulty;
    // mining.set_version_mask
    uint32_t version_mask;
    // result
    bool response_success;
    char *error_str;
    char *show_message;
    char *version_string;
} StratumApiV1Message;

#define SV1_MAX_ACTIVE_JOB_IDS 16

typedef struct sv1_conn {
    esp_transport_handle_t transport;
    stratum_rx_stream_t rx_stream;
    int send_uid;
    char user[256];
    uint8_t pool_target[32];
    uint32_t version_mask;
    uint8_t extranonce1[32];
    uint8_t extranonce1_len;
    uint8_t extranonce2_len;
    char active_job_ids[SV1_MAX_ACTIVE_JOB_IDS][MAX_JOB_ID_LEN];
    int active_job_ids_count;
} sv1_conn_t;


esp_transport_handle_t STRATUM_V1_transport_init(tls_mode tls, const char * cert);

// A complete line must arrive within timeout_ms; timeout/error discards partial data.
stratum_v1_rx_status_t STRATUM_V1_receive_message(esp_transport_handle_t transport,
                                                  stratum_rx_stream_t *stream,
                                                  int timeout_ms,
                                                  StratumApiV1Message *message,
                                                  miner_job_t *job,
                                                  int64_t *receive_time_us);

int STRATUM_V1_subscribe(esp_transport_handle_t transport, int send_uid, const char * model);

bool STRATUM_V1_parse(StratumApiV1Message *message, const char *stratum_json, miner_job_t *job);

void STRATUM_V1_reset_message(StratumApiV1Message *message);

int STRATUM_V1_authorize(esp_transport_handle_t transport, int send_uid, const char *username, const char *pass);

int STRATUM_V1_configure_version_rolling(esp_transport_handle_t transport, int send_uid, uint32_t * version_mask);

int STRATUM_V1_pong(esp_transport_handle_t transport, int message_id);

int STRATUM_V1_send_version(esp_transport_handle_t transport, int message_id);

int STRATUM_V1_suggest_difficulty(esp_transport_handle_t transport, int send_uid, uint32_t difficulty);

int STRATUM_V1_extranonce_subscribe(esp_transport_handle_t transport, int send_uid);

int STRATUM_V1_submit_share(esp_transport_handle_t transport, int send_uid, const char *username, const char *job_id,
                            const char *extranonce_2, const uint32_t ntime, const uint32_t nonce,
                            const uint32_t version_bits, uint64_t *out_sent_time_us);

#endif // STRATUM_API_H
