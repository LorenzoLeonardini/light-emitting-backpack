#pragma once

#include <stdint.h>

size_t sdp_negotiation(const char *body, int bodylen, const char *client_ip,
		       char *outbuf, size_t outbuf_len, uint32_t *remote_ip,
		       uint16_t *remote_port);
