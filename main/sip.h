#pragma once

#include <stdint.h>
#include <sys/types.h>

typedef enum {
	NONE = 0,
	REGISTRATION,
	DECLINING,
	ANSWERING,
	IN_CALL,
} sip_session_status_t;

typedef struct {
	uint offset;
	uint16_t seq;
	uint32_t ts;
	uint32_t ssrc;
	int64_t last_ts;
} rtp_ctx_t;

typedef struct {
	uint8_t len;
	uint8_t led_offset;
	char data[255];
	uint32_t remote_ip;
	uint16_t remote_port;
	rtp_ctx_t rtp;
} sip_session_data_t;

typedef struct sip_session_list_t {
	char call_id[256];
	// TODO tags & co, don't remember what i need
	sip_session_status_t status;
	sip_session_data_t *session_data;

	struct sip_session_list_t *next;
} sip_session_list_t;

void sip_client(char client_ip[16]);
