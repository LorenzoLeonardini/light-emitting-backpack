#include "sdp.h"

#include "utils.h"
#include "esp_log.h"
#include "esp_random.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/types.h>

#define TAG "SDP"
#define USERNAME CONFIG_ESP_SIP_USER

#define HDRCMP(x, y) (x##_len == strlen(y) && strncmp(x, y, strlen(y)) == 0)

static size_t next_line(const char *buf, int buflen, size_t *nextline)
{
	if (buflen <= 0) {
		return -1;
	}
	for (const char *c = buf; c - buf < buflen; c++) {
		if (*c == '\n') {
			size_t len = c - buf;
			if (c[-1] == '\r') {
				len -= 1;
			}
			*nextline = c - buf + 1;
			return len;
		}
	}
	return buflen;
}

#define SDPTOK(name, buf, buflen)                         \
	do {                                              \
		name = buf;                               \
		name##_len = 0;                           \
		while (buflen-- > 0 && *(buf++) != ' ') { \
			name##_len++;                     \
		}                                         \
	} while (0)

size_t sdp_negotiation(const char *body, int bodylen, const char *client_ip,
		       char *outbuf, size_t outbuf_len, uint32_t *remote_ip,
		       uint16_t *remote_port)
{
	// time to parse sdp
	char session_id[6];
	esp_fill_random(session_id, sizeof(session_id));
	size_t res_body_len = snprintf(outbuf, outbuf_len,
				       "v=0\r\n"
				       "o=" USERNAME " " RNG_FORMAT
				       " 1 IN IP4 %s\r\n"
				       "s=SIP Call\r\n"
				       "c=IN IP4 %s\r\n"
				       "b=RS:0\r\n"
				       "b=RR:0\r\n"
				       "t=0 0\r\n",
				       RNG_BUF(session_id), client_ip, // o
				       client_ip // c
	);

	*remote_port = -1;
	*remote_ip = -1;
	// interesting_c marks if we are inside the media description we are
	// interested in and so we want to parse its connection address
	bool interesting_c = false;

	size_t nextline, linelen;
	while ((linelen = next_line(body, bodylen, &nextline)) != -1) {
		ESP_LOGE(TAG, "%.*s", linelen, body);

		if (body[0] == 'm') {
			interesting_c = false;
			// skip m=
			const char *buf = body + 2;
			linelen -= 2;
			const char *media, *port, *transport;
			int media_len, port_len, transport_len;

			SDPTOK(media, buf, linelen);
			SDPTOK(port, buf, linelen);
			SDPTOK(transport, buf, linelen);

			if (!(HDRCMP(media, "audio")) ||
			    !(HDRCMP(transport, "RTP/AVP"))) {
				res_body_len += snprintf(
					outbuf + res_body_len,
					outbuf_len - res_body_len,
					"m=%.*s 0 %.*s\r\n", media_len, media,
					transport_len, transport);
				goto next;
			}

			interesting_c = true;
			*remote_port = atoi(port);

			res_body_len += snprintf(outbuf + res_body_len,
						 outbuf_len - res_body_len,
						 "m=audio 31338 RTP/AVP 0\r\n"
						 "a=rtpmap:0 PCMU/8000\r\n"
						 "a=ptime:20\r\n"
						 "a=sendonly\r\n");
		} else if (body[0] == 'c') {
			if (*remote_ip != -1 && !interesting_c) {
				goto next;
			}
			// skip c=
			const char *buf = body + 2;
			linelen -= 2;
			const char *nettype, *addrtype, *addr;
			int nettype_len, addrtype_len, addr_len;

			SDPTOK(nettype, buf, linelen);
			SDPTOK(addrtype, buf, linelen);
			SDPTOK(addr, buf, linelen);

			if (!(HDRCMP(nettype, "IN")) ||
			    !(HDRCMP(addrtype, "IP4"))) {
				goto next;
			}

			if (inet_pton(AF_INET, addr, remote_ip) <= 0) {
				ESP_LOGE(TAG, "Invalid address");
				*remote_ip = -1;
			}
		}

next:
		body += nextline;
		bodylen -= nextline;
	}

	return res_body_len;
}
