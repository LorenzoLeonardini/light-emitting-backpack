#pragma once

#include <stdint.h>

void init_rtp(char client_ip[16]);
void start_rtp_session(uint32_t remote_ip, uint16_t remote_port);
