#include "rtp.h"

#include "esp_log.h"
#include "lwip/sockets.h"
#include "sip.h"
#include <machine/endian.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/types.h>

#define TAG "RTP"

#define MIN(x, y) (x < y ? x : y)

extern const uint8_t
	press_a_number_start[] asm("_binary_press_a_number_ulaw_start");
extern const uint8_t
	press_a_number_end[] asm("_binary_press_a_number_ulaw_end");

typedef struct {
	uint8_t hdr1;
	uint8_t hdr2;
	uint16_t seq;
	uint32_t ts;
	uint32_t ssrc;
} rtp_hdr_t;

void rtp_send_stream(int socket, sip_session_list_t *session)
{
	rtp_ctx_t *ctx = &session->session_data->rtp;

	size_t total = press_a_number_end - press_a_number_start;
	if (ctx->offset >= total) {
		return;
	}

	char data[172];
	memset(data + 12, 0xFF, 160);

	// construct header
	((rtp_hdr_t *)data)->hdr1 = 0x80;
	((rtp_hdr_t *)data)->hdr2 = ctx->offset == 0 ? 0x80 : 0;
	((rtp_hdr_t *)data)->seq = htons(ctx->seq);
	((rtp_hdr_t *)data)->ts = htonl(ctx->ts);
	((rtp_hdr_t *)data)->ssrc = htonl(ctx->ssrc);

	// copy data
	size_t n = total - ctx->offset;
	memcpy(data + 12, press_a_number_start + ctx->offset, MIN(160, n));

	struct sockaddr_in dest = {
		.sin_family = AF_INET,
		.sin_port = htons(session->session_data->remote_port),
		.sin_addr.s_addr = session->session_data->remote_ip,
	};

	if (sendto(socket, data, 172, 0, (struct sockaddr *)&dest,
		   sizeof(dest)) < 0) {
		ESP_LOGE(TAG, "sendto failed: errno %d, %s", errno,
			 strerror(errno));
	}

	ctx->seq += 1;
	ctx->ts += 160;
	ctx->offset += 160;
}

int parse_rtp_tel_event(char *buf, size_t buflen, sip_session_list_t *session)
{
	if (buflen < 12 || (buf[0] >> 6) != 2) {
		return -1;
	}
	if ((buf[1] & 0x7f) != 101) {
		return -1;
	}

	if (session == NULL) {
		ESP_LOGE(TAG,
			 "We received RTP packet for non-existing session");
		return -1;
	}

	int off = 12 + 4 * (buf[0] & 0x0F); // skip CSRCs
	if (buf[0] & 0x10) { // skip extension
		if (buflen < off + 4)
			return -1;
		off += 4 + 4 * ((buf[off + 2] << 8) | buf[off + 3]);
	}
	if (buflen < off + 4 || buf[off] > 15)
		return -1;

	uint32_t ts = ((uint32_t)buf[4] << 24) | ((uint32_t)buf[5] << 16) |
		      ((uint32_t)buf[6] << 8) | buf[7];

	if (session->session_data->rtp.last_ts == ts) {
		return -1;
	}
	session->session_data->rtp.last_ts = ts;

	return buf[off];
}
