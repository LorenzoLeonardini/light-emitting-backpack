#include "udp.h"

#include "utils.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_md5.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "picohttpparser.h"
#include "sdkconfig.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define TAG "UDP client"
#define SERVER CONFIG_ESP_SIP_SERVER
#define PORT CONFIG_ESP_SIP_SERVER_PORT
#define USERNAME CONFIG_ESP_SIP_USER
#define PASSWORD CONFIG_ESP_SIP_PASSWORD

#define RNG_FORMAT "%02x%02x%02x%02x%02x%02x"
#define RNG_BUF(x) x[0], x[1], x[2], x[3], x[4], x[5]

#define HASH_FORMAT \
	"%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x"
#define HASH_BUF(x) UUID2PRINT(x)

#define MIN(x, y) (x < y ? x : y)

static void lowercase(char *buf, size_t buf_len)
{
	for (int i = 0; i < buf_len; i++) {
		if (buf[i] >= 'A' && buf[i] <= 'Z') {
			buf[i] = buf[i] - 'A' + 'a';
		}
	}
}

typedef struct www_authenticate_t {
	char realm[64];
	size_t realm_len;
	char nonce[64];
	size_t nonce_len;
	char algorithm[16];
	size_t algorithm_len;
} www_authenticate_t;

static void save_www_authenticate_value(www_authenticate_t *out,
					const char *name, size_t name_len,
					const char *value, size_t value_len)
{
	if (name_len == 5 && strncmp(name, "realm", 5) == 0) {
		out->realm_len = MIN(value_len, sizeof(out->realm));
		strncpy(out->realm, value, out->realm_len);
	} else if (name_len == 5 && strncmp(name, "nonce", 5) == 0) {
		out->nonce_len = MIN(value_len, sizeof(out->nonce));
		strncpy(out->nonce, value, out->nonce_len);
	} else if (name_len == 9 && strncmp(name, "algorithm", 9) == 0) {
		out->algorithm_len = MIN(value_len, sizeof(out->algorithm));
		strncpy(out->algorithm, value, out->algorithm_len);
	}
}

static void parse_www_authenticate(const char *buf, size_t buf_len,
				   www_authenticate_t *out)
{
	memset(out, 0, sizeof(www_authenticate_t));

	if (buf_len < 7 || strncmp(buf, "Digest ", 7) != 0)
		return;

	buf += 7;
	buf_len -= 7;
	const char *name = buf;
	size_t name_len = 0;
	const char *value = NULL;
	size_t value_len = 0;

	for (int i = 0; i < buf_len; i++) {
		if (name_len == 0 && buf[i] == '=') {
			name_len = buf + i - name;
			value = buf + i + 1;
			continue;
		}

		if (value == buf + i && buf[i] == '"') {
			// remove leading quote
			value++;
			continue;
		}

		if (value != NULL && buf[i] == ',') {
			value_len = buf + i - value;
			// remove trailing quote
			if (buf[i - 1] == '"')
				value_len--;

			save_www_authenticate_value(out, name, name_len, value,
						    value_len);

			// remove spaces
			while (++i < buf_len && buf[i] == ' ')
				;
			i--;

			name = buf + i + 1;
			name_len = 0;
			value = NULL;
			value_len = 0;
		}
	}

	value_len = buf + buf_len - value;
	// remove trailing quote
	if (buf[buf_len - 1] == '"')
		value_len--;

	save_www_authenticate_value(out, name, name_len, value, value_len);
}

static void authenticate(const www_authenticate_t *www_authenticate,
			 const char *method, uint8_t out[16])
{
	char port[6];
	itoa(PORT, port, 10);

	uint8_t ha1[16], ha2[16];
	char ha1s[33], ha2s[33];
	md5_context_t context = { 0 };

	esp_rom_md5_init(&context);
	esp_rom_md5_update(&context, (void *)USERNAME, strlen(USERNAME));
	esp_rom_md5_update(&context, ":", 1);
	esp_rom_md5_update(&context, (void *)www_authenticate->realm,
			   www_authenticate->realm_len);
	esp_rom_md5_update(&context, ":", 1);
	esp_rom_md5_update(&context, (void *)PASSWORD, strlen(PASSWORD));
	esp_rom_md5_final(ha1, &context);
	snprintf(ha1s, 33, HASH_FORMAT, HASH_BUF(ha1));

	esp_rom_md5_init(&context);
	esp_rom_md5_update(&context, (void *)method, strlen(method));
	esp_rom_md5_update(&context, ":sip:", 5);
	esp_rom_md5_update(&context, (void *)SERVER, strlen(SERVER));
	esp_rom_md5_update(&context, ":", 1);
	esp_rom_md5_update(&context, (void *)port, strlen(port));
	esp_rom_md5_final(ha2, &context);
	snprintf(ha2s, 33, HASH_FORMAT, HASH_BUF(ha2));

	esp_rom_md5_init(&context);
	esp_rom_md5_update(&context, (void *)ha1s, 32);
	esp_rom_md5_update(&context, ":", 1);
	esp_rom_md5_update(&context, (void *)www_authenticate->nonce,
			   www_authenticate->nonce_len);
	esp_rom_md5_update(&context, ":", 1);
	esp_rom_md5_update(&context, (void *)ha2s, 32);
	esp_rom_md5_final(out, &context);
}

void udp_client(char client_ip[16])
{
	int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
	if (sock < 0) {
		ESP_LOGE(TAG, "socket failed: errno %d", errno);
		return;
	}

	struct sockaddr_in local = {
		.sin_family = AF_INET,
		.sin_port = htons(31337),
		.sin_addr.s_addr = INADDR_ANY,
	};
	if (bind(sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		ESP_LOGE(TAG, "bind failed: errno %d, %s", errno,
			 strerror(errno));
		return;
	}

	struct timeval timeout = { .tv_sec = 2 };
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

	char tag[6], branch[6];
	esp_fill_random(tag, sizeof(tag));
	esp_fill_random(branch, sizeof(branch));
	uuid_t call_id = { 0 };
	uuid_create(call_id);

	struct sockaddr_in dest = {
		.sin_family = AF_INET,
		.sin_port = htons(CONFIG_ESP_SIP_SERVER_PORT),
		.sin_addr.s_addr = inet_addr(CONFIG_ESP_SIP_SERVER)
	};

	char msg[2048];
	snprintf(msg, sizeof(msg),
		 "REGISTER sip:%s:%d SIP/2.0\r\n"
		 "Via: SIP/2.0/UDP %s:31337;branch=z9hG4bK-" RNG_FORMAT "\r\n"
		 "From: <sip:%s@%s:%d>;tag=" RNG_FORMAT "\r\n"
		 "To: <sip:%s@%s:%d>\r\n"
		 "Contact: <sip:%s@%s:31337;transport=udp>\r\n"
		 "Max-Forwards: 70\r\n"
		 "Call-ID: " UUID_FORMAT "@%s:%s:%d\r\n"
		 "Expires: 60\r\n"
		 "User-Agent: LEB\r\n"
		 "CSeq: 1 REGISTER\r\n"
		 "\r\n",
		 SERVER, PORT, // REGISTER
		 client_ip, RNG_BUF(branch), // Via
		 USERNAME, SERVER, PORT, RNG_BUF(tag), // From
		 USERNAME, SERVER, PORT, // To
		 USERNAME, client_ip, // Contact
		 // Max-Forwards
		 UUID2PRINT(call_id), USERNAME, SERVER, PORT // Call-ID
		 // ...
	);

	www_authenticate_t www_authenticate = { 0 };

	if (sendto(sock, msg, strlen(msg), 0, (struct sockaddr *)&dest,
		   sizeof(dest)) < 0) {
		ESP_LOGE(TAG, "sendto failed: errno %d, %s", errno,
			 strerror(errno));
	} else {
		int len = recvfrom(sock, msg, sizeof(msg) - 1, 0, NULL, NULL);
		if (len >= 0) {
			msg[len] = '\0';
			ESP_LOGI(TAG, "Reply: \n%s", msg);

			assert(msg[0] == 'S' && msg[1] == 'I' &&
			       msg[2] == 'P' && msg[3] == '/');
			int minor_version, status;
			size_t status_msg_len;
			const char *status_msg;
			struct phr_header headers[100];
			size_t num_headers =
				sizeof(headers) / sizeof(headers[0]);
			phr_parse_response(msg, len, &minor_version, &status,
					   &status_msg, &status_msg_len,
					   headers, &num_headers, 0);

			assert(status == 401);

			for (int i = 0; i < num_headers; i++) {
				lowercase((char *)headers[i].name,
					  headers[i].name_len);

				if (headers[i].name_len == 16 &&
				    strncmp(headers[i].name, "www-authenticate",
					    16) == 0) {
					parse_www_authenticate(
						headers[i].value,
						headers[i].value_len,
						&www_authenticate);
				}
			}
		} else {
			ESP_LOGW(TAG, "No reply: errno %d, %s", errno,
				 strerror(errno));
		}
	}

	uint8_t digest[16];
	authenticate(&www_authenticate, "REGISTER", digest);
	ESP_LOGW(TAG, "Authentication " HASH_FORMAT, HASH_BUF(digest));

	// ========================================================

	esp_fill_random(tag, sizeof(tag));
	esp_fill_random(branch, sizeof(branch));

	snprintf(
		msg, sizeof(msg),
		"REGISTER sip:%s:%d SIP/2.0\r\n"
		"Via: SIP/2.0/UDP %s:31337;branch=z9hG4bK-" RNG_FORMAT "\r\n"
		"From: <sip:%s@%s:%d>;tag=" RNG_FORMAT "\r\n"
		"To: <sip:%s@%s:%d>\r\n"
		"Contact: <sip:%s@%s:31337;transport=udp>\r\n"
		"Max-Forwards: 70\r\n"
		"Call-ID: " UUID_FORMAT "@%s:%s:%d\r\n"
		"Expires: 60\r\n"
		"User-Agent: LEB\r\n"
		"CSeq: 2 REGISTER\r\n"
		"Authorization: Digest username=\"%s\", realm=\"%.*s\", nonce=\"%.*s\", uri=\"sip:%s:%d\", response=\"" HASH_FORMAT
		"\", algorithm=MD5\r\n"
		"\r\n",
		SERVER, PORT, // REGISTER
		client_ip, RNG_BUF(branch), // Via
		USERNAME, SERVER, PORT, RNG_BUF(tag), // From
		USERNAME, SERVER, PORT, // To
		USERNAME, client_ip, // Contact
		// Max-Forwards
		UUID2PRINT(call_id), USERNAME, SERVER, PORT, // Call-ID
		// ...
		USERNAME, www_authenticate.realm_len, www_authenticate.realm,
		www_authenticate.nonce_len, www_authenticate.nonce, SERVER,
		PORT, HASH_BUF(digest) // Authorization
	);

	if (sendto(sock, msg, strlen(msg), 0, (struct sockaddr *)&dest,
		   sizeof(dest)) < 0) {
		ESP_LOGE(TAG, "sendto failed: errno %d, %s", errno,
			 strerror(errno));
	} else {
		int len = recvfrom(sock, msg, sizeof(msg) - 1, 0, NULL, NULL);
		if (len >= 0) {
			msg[len] = '\0';
			ESP_LOGI(TAG, "Reply: \n%s", msg);
		} else {
			ESP_LOGW(TAG, "No reply: errno %d, %s", errno,
				 strerror(errno));
		}
	}
}
