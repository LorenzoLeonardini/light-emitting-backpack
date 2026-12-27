#pragma once

#include "sip.h"
#include <sys/types.h>

void rtp_send_stream(int socket, sip_session_list_t *session);
int parse_rtp_tel_event(char *buf, size_t buflen, sip_session_list_t *session);
