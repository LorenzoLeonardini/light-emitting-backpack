#include "utils.h"
#include "esp_random.h"

uuid_t uuid_create()
{
	uuid_t uuid = { 0 };
	esp_fill_random(&uuid, sizeof(uuid_t));
	uuid.d1 = (uuid.d1 & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
	uuid.d2 = (uuid.d2 & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
	return uuid;
}
