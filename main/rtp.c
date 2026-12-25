#include "rtp.h"

#include "esp_timer.h"
#include "esp_log.h"
#include "esp_random.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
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
extern const size_t press_a_number_end asm("_binary_press_a_number_ulaw_end");

static char s_client_ip[16];
static int s_rtp_sock;

typedef struct {
	uint32_t ip;
	uint16_t port;
	uint offset;
	uint16_t seq;
	uint32_t ts;
	uint32_t ssrc;
	esp_timer_handle_t timer;
} rtp_ctx_t;

typedef struct {
	uint8_t hdr1;
	uint8_t hdr2;
	uint16_t seq;
	uint32_t ts;
	uint32_t ssrc;
} rtp_hdr_t;

static void rtp_callback(void *arg)
{
	int64_t start_time = esp_timer_get_time();
	rtp_ctx_t *ctx = (rtp_ctx_t *)arg;

	char data[172];
	memset(data + 12, 0xFF, 160);

	// construct header
	((rtp_hdr_t *)data)->hdr1 = 0x80;
	((rtp_hdr_t *)data)->hdr2 = ctx->offset == 0 ? 0x80 : 0;
	((rtp_hdr_t *)data)->seq = htons(ctx->seq);
	((rtp_hdr_t *)data)->ts = htonl(ctx->ts);
	((rtp_hdr_t *)data)->ssrc = htonl(ctx->ssrc);

	// copy data
	memcpy(data + 12, press_a_number_start + ctx->offset,
	       MIN(160, press_a_number_end - ctx->offset));

	struct sockaddr_in dest = {
		.sin_family = AF_INET,
		.sin_port = htons(ctx->port),
		.sin_addr.s_addr = ctx->ip,
	};

	if (sendto(s_rtp_sock, data, 172, 0, (struct sockaddr *)&dest,
		   sizeof(dest)) < 0) {
		ESP_LOGE(TAG, "sendto failed: errno %d, %s", errno,
			 strerror(errno));
	}

	ctx->seq += 1;
	ctx->ts += 160;
	ctx->offset += 160;
	if (ctx->offset < press_a_number_end) {
		if (esp_timer_start_once(ctx->timer, (uint64_t)20000) ==
		    ESP_OK) {
			return;
		}
	}

	esp_timer_delete(ctx->timer);
	free(ctx);
}

void start_rtp_session(uint32_t remote_ip, uint16_t remote_port)
{
	rtp_ctx_t *ctx = calloc(1, sizeof(rtp_ctx_t));
	ctx->ip = remote_ip;
	ctx->port = remote_port;

	esp_fill_random(&ctx->seq, 2);
	esp_fill_random(&ctx->ts, 4);
	esp_fill_random(&ctx->ssrc, 4);

	const esp_timer_create_args_t args = {
		.callback = &rtp_callback,
		.arg = ctx,
		.name = "once",
	};

	if (esp_timer_create(&args, &ctx->timer) != ESP_OK) {
		ESP_LOGE(TAG, "Cannot create retransmission timer");
		free(ctx);
	} else if (esp_timer_start_once(ctx->timer, (uint64_t)20000) !=
		   ESP_OK) {
		ESP_LOGE(TAG, "Cannot start retransmission timer");
		esp_timer_delete(ctx->timer);
		free(ctx);
	}
}

void init_rtp(char client_ip[16])
{
	strncpy(s_client_ip, client_ip, sizeof(s_client_ip));

	s_rtp_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
	if (s_rtp_sock < 0) {
		ESP_LOGE(TAG, "socket failed: errno %d", errno);
		return;
	}

	struct sockaddr_in local = {
		.sin_family = AF_INET,
		.sin_port = htons(31338),
		.sin_addr.s_addr = htonl(INADDR_ANY),
	};
	if (bind(s_rtp_sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		ESP_LOGE(TAG, "bind failed: errno %d, %s", errno,
			 strerror(errno));
		return;
	}
}
