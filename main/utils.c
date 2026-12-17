#include "utils.h"
#include "esp_random.h"

void uuid_create(uuid_t uuid)
{
	esp_fill_random(uuid, sizeof(uint8_t) * 16);
	uuid[6] = ((uuid[6] & 0xF) | 0x40);
	uuid[8] = ((uuid[8] & 0b00111111) | 0b10000000);
}
