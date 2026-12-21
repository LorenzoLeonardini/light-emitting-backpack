#include "sip.h"

#include "FreeRTOSConfig.h"
#include "debug_led.h"
#include "freertos/idf_additions.h"
#include "freertos/projdefs.h"
#include "portmacro.h"
#include "utils.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_md5.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "picohttpparser.h"
#include "sdkconfig.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/errno.h>

#define TAG "SIP"
#define SERVER CONFIG_ESP_SIP_SERVER
#define PORT CONFIG_ESP_SIP_SERVER_PORT
#define USERNAME CONFIG_ESP_SIP_USER
#define PASSWORD CONFIG_ESP_SIP_PASSWORD

#define RNG_FORMAT "%02x%02x%02x%02x%02x%02x"
#define RNG_BUF(x) x[0], x[1], x[2], x[3], x[4], x[5]

#define HASH_FORMAT "%016llx%016llx"
#define HASH_BUF(x)                            \
	__builtin_bswap64(((uint64_t *)x)[0]), \
		__builtin_bswap64(((uint64_t *)x)[1])

#define MIN(x, y) (x < y ? x : y)

#define BUF_SIZE 2048

static bool s_connected = false;

static void lowercase(char *buf, size_t buf_len)
{
	for (int i = 0; i < buf_len; i++) {
		if (buf[i] >= 'A' && buf[i] <= 'Z') {
			buf[i] = buf[i] - 'A' + 'a';
		}
	}
}

typedef struct {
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

typedef struct {
	struct sockaddr_in dest;
	size_t len;
	uint8_t *data;
} udp_msg_t;

static char s_client_ip[16];
static int s_sip_sock;
static QueueHandle_t s_tx_queue;

typedef enum {
	NONE = 0,
	REGISTRATION,
} sip_session_status_t;

typedef struct sip_session_list_t {
	char call_id[256];
	// TODO tags & co, don't remember what i need
	sip_session_status_t status;
	struct sip_session_list_t *next;
} sip_session_list_t;

// there is only one task reading and deleting, and only one task creating and
// inserting. one global lock should be fine, but keep in mind that there is
// no guarantee of the validity of saved session pointers
static SemaphoreHandle_t s_lock;
static sip_session_list_t *s_sip_session_list = NULL;
static uint s_cseq = 1;

static uint cseq()
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	uint ret = s_cseq++;
	xSemaphoreGive(s_lock);
	return ret;
}

static size_t gen_register_request(char *client_ip, char *call_id,
				   www_authenticate_t *www_authenticate,
				   char *msg, size_t msg_len)
{
	char tag[6], branch[6];
	esp_fill_random(tag, sizeof(tag));
	esp_fill_random(branch, sizeof(branch));

	size_t offset = snprintf(
		msg, msg_len,
		"REGISTER sip:%s:%d SIP/2.0\r\n"
		"Via: SIP/2.0/UDP %s:31337;branch=z9hG4bK-" RNG_FORMAT "\r\n"
		"From: <sip:%s@%s:%d>;tag=" RNG_FORMAT "\r\n"
		"To: <sip:%s@%s:%d>\r\n"
		"Contact: <sip:%s@%s:31337;transport=udp>\r\n"
		"Max-Forwards: 70\r\n"
		"Call-ID: %s\r\n"
		"Expires: 60\r\n"
		"User-Agent: LEB\r\n",
		SERVER, PORT, /* REGISTER */
		client_ip, RNG_BUF(branch), /* Via */
		USERNAME, SERVER, PORT, RNG_BUF(tag), /* From */
		USERNAME, SERVER, PORT, /* To */
		USERNAME, client_ip, /* Contact */ /* Max-Forwards */
		call_id /* Call-ID */
	);

	if (www_authenticate == NULL) {
		return offset + snprintf(msg + offset, msg_len - offset,
					 "CSeq: %u REGISTER\r\n"
					 "\r\n",
					 cseq());
	}

	uint8_t digest[16];
	authenticate(www_authenticate, "REGISTER", digest);

	return offset +
	       snprintf(
		       msg + offset, msg_len - offset,
		       "CSeq: %u REGISTER\r\n"
		       "Authorization: Digest username=\"%s\", realm=\"%.*s\", nonce=\"%.*s\", uri=\"sip:%s:%d\", response=\"" HASH_FORMAT
		       "\", algorithm=MD5\r\n"
		       "\r\n",
		       cseq(), //
		       USERNAME, www_authenticate->realm_len,
		       www_authenticate->realm, www_authenticate->nonce_len,
		       www_authenticate->nonce, SERVER, PORT,
		       HASH_BUF(digest) // Authorization
	       );
}

static void remove_sip_session(sip_session_list_t *session)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	if (session == s_sip_session_list) {
		s_sip_session_list = NULL;
		free(session);
		xSemaphoreGive(s_lock);
		return;
	}

	sip_session_list_t *cur = s_sip_session_list;
	while (cur->next != session) {
		cur = cur->next;
	}
	cur->next = session->next;
	free(session);
	xSemaphoreGive(s_lock);
}

static sip_session_list_t *find_sip_session(const char *call_id,
					    size_t call_id_len)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	sip_session_list_t *cur = s_sip_session_list;

	while (cur != NULL) {
		if (strncmp(call_id, cur->call_id, call_id_len) == 0) {
			xSemaphoreGive(s_lock);
			return cur;
		}
		cur = cur->next;
	}

	xSemaphoreGive(s_lock);
	return NULL;
}

static sip_session_list_t *add_sip_session(const char *fmt, ...)
{
	sip_session_list_t *session = calloc(1, sizeof(sip_session_list_t));
	if (session == NULL) {
		// TODO: calloc can fail
		ESP_LOGE(TAG, "calloc failed??");
		return NULL;
	}
	va_list args;
	va_start(args, fmt);
	vsnprintf(session->call_id, sizeof(session->call_id), fmt, args);
	va_end(args);

	xSemaphoreTake(s_lock, portMAX_DELAY);
	if (s_sip_session_list == NULL) {
		s_sip_session_list = session;
		xSemaphoreGive(s_lock);
		return session;
	}

	sip_session_list_t *cur = s_sip_session_list;
	while (cur->next != NULL) {
		cur = cur->next;
	}
	cur->next = session;

	xSemaphoreGive(s_lock);
	return session;
}

static bool udp_send(const struct sockaddr_in *dest, const void *data,
		     size_t len)
{
	udp_msg_t msg = {
		.dest = *dest,
		.len = len,
		.data = malloc(len),
	};
	memcpy(msg.data, data, len);
	return xQueueSend(s_tx_queue, &msg, 0) == pdTRUE;
}

static void udp_tx_task(void *arg)
{
	udp_msg_t msg;
	while (1) {
		xQueueReceive(s_tx_queue, &msg, portMAX_DELAY);
		ESP_LOGI(TAG, "Sending >>>>>>>>>>>>>>>>>>>>>>>>>>>>\n%.*s",
			 msg.len, msg.data);
		if (sendto(s_sip_sock, msg.data, msg.len, 0,
			   (struct sockaddr *)&msg.dest,
			   sizeof(msg.dest)) < 0) {
			ESP_LOGE(TAG, "sendto failed: errno %d, %s", errno,
				 strerror(errno));
		}
		free(msg.data);
	}
}

static char *s_rx_tmp_buf;

static void handle_registration_response(sip_session_list_t *session,
					 int status, struct phr_header *headers,
					 size_t num_headers,
					 struct sockaddr_in *source)
{
	if (status == 200) {
		if (!s_connected) {
			s_connected = true;
			debug_off();
		}
		ESP_LOGI(TAG, "Registration refreshed successfully!");

		remove_sip_session(session);
		return;
	}

	assert(status == 401);

	www_authenticate_t www_authenticate = { 0 };

	for (int i = 0; i < num_headers; i++) {
		if (headers[i].name_len == 16 &&
		    strncmp(headers[i].name, "www-authenticate", 16) == 0) {
			parse_www_authenticate(headers[i].value,
					       headers[i].value_len,
					       &www_authenticate);
		}
	}

	size_t msg_len = gen_register_request(s_client_ip, session->call_id,
					      &www_authenticate, s_rx_tmp_buf,
					      BUF_SIZE);
	udp_send(source, s_rx_tmp_buf, msg_len);
}

static void handle_response(int status, struct phr_header *headers,
			    size_t num_headers, struct sockaddr_in *source)
{
	const char *call_id_buf = NULL;
	size_t call_id_buf_len = 0;

	for (int i = 0; i < num_headers; i++) {
		lowercase((char *)headers[i].name, headers[i].name_len);
	}

	for (int i = 0; i < num_headers; i++) {
		if (headers[i].name_len == 7 &&
		    strncmp(headers[i].name, "call-id", 7) == 0) {
			call_id_buf = headers[i].value;
			call_id_buf_len = headers[i].value_len;
		}
	}

	if (call_id_buf == NULL) {
		ESP_LOGE(TAG, "Received SIP response with no Call-ID header");
		return;
	}

	sip_session_list_t *session =
		find_sip_session(call_id_buf, call_id_buf_len);

	if (session == NULL) {
		ESP_LOGE(TAG,
			 "Received SIP response for a non-existing Call-ID");
		return;
	}

	if (session->status == REGISTRATION) {
		handle_registration_response(session, status, headers,
					     num_headers, source);
	} else {
		// TODO
		ESP_LOGE(TAG, "YAY RESPONSE");
	}
}

static void udp_rx_task(void *arg)
{
	char *buf = malloc(BUF_SIZE);
	s_rx_tmp_buf = malloc(BUF_SIZE);
	ssize_t rret;
	size_t buflen = 0, prevbuflen = 0, status_msg_len = 0;

	const char *method, *path, *status_msg;
	int pret, minor_version, status;
	struct phr_header headers[100];
	size_t method_len, path_len, num_headers;

	while (1) {
		struct sockaddr_in source;
		socklen_t slen = sizeof(source);

		while ((rret = recvfrom(
				s_sip_sock, buf + buflen, BUF_SIZE - buflen, 0,
				(struct sockaddr *)&source, &slen)) == -1 &&
		       errno == EINTR)
			;
		if (rret <= 0) {
			ESP_LOGE(TAG, "recvfrom failed: errno %d, %s", errno,
				 strerror(errno));
			vTaskDelay(pdMS_TO_TICKS(100));
			continue;
		}

		ESP_LOGI(TAG, "Received <<<<<<<<<<<<<<<<<<<<<<<<<<<<\n%.*s",
			 rret, buf);
		prevbuflen = buflen;
		buflen += rret;

		// not enough bytes
		if (buflen < 4)
			continue;

		num_headers = sizeof(headers) / sizeof(headers[0]);

		// TODO: handle stuff that doesn't fit in the buffer

		// packet starts with "SIP/" -> it's a response
		if (buflen > 4 && buf[0] == 'S' && buf[1] == 'I' &&
		    buf[2] == 'P' && buf[3] == '/') {
			pret = phr_parse_response(buf, buflen, &minor_version,
						  &status, &status_msg,
						  &status_msg_len, headers,
						  &num_headers, prevbuflen);

			if (pret > 0) {
				handle_response(status, headers, num_headers,
						&source);
				goto cleanup;
			} else if (pret == -1) {
				ESP_LOGE(TAG, "SIP response parse error");
				goto cleanup;
			}

			/* response is incomplete, continue the loop */
			assert(pret == -2);
			if (buflen == BUF_SIZE)
				ESP_LOGE(
					TAG,
					"SIP response is too long and doesn't fit into the buffer");
		} else {
			pret = phr_parse_request(buf, buflen, &method,
						 &method_len, &path, &path_len,
						 &minor_version, headers,
						 &num_headers, prevbuflen);
			if (pret > 0) {
				goto cleanup;
			} else if (pret == -1) {
				ESP_LOGE(TAG, "SIP request parse error");
				goto cleanup;
			}

			/* request is incomplete, continue the loop */
			assert(pret == -2);
			if (buflen == BUF_SIZE)
				ESP_LOGE(
					TAG,
					"SIP request is too long and doesn't fit into the buffer");
		}

		continue;

cleanup:
		buflen = 0;
		prevbuflen = 0;
		status_msg_len = 0;
	}

	free(buf);
}

void sip_client(char client_ip[16])
{
	s_connected = false;
	debug_orange();

	strncpy(s_client_ip, client_ip, sizeof(s_client_ip));

	s_sip_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
	if (s_sip_sock < 0) {
		ESP_LOGE(TAG, "socket failed: errno %d", errno);
		return;
	}

	struct sockaddr_in local = {
		.sin_family = AF_INET,
		.sin_port = htons(31337),
		.sin_addr.s_addr = htonl(INADDR_ANY),
	};
	if (bind(s_sip_sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		ESP_LOGE(TAG, "bind failed: errno %d, %s", errno,
			 strerror(errno));
		return;
	}

	s_lock = xSemaphoreCreateMutex();
	s_tx_queue = xQueueCreate(8, sizeof(udp_msg_t));
	configASSERT(s_tx_queue);
	configASSERT(xTaskCreate(udp_rx_task, "udp_rx", 4096, NULL, 5, NULL));
	configASSERT(xTaskCreate(udp_tx_task, "udp_tx", 4096, NULL, 5, NULL));

	uuid_t call_id = uuid_create();

	struct sockaddr_in dest = {
		.sin_family = AF_INET,
		.sin_port = htons(CONFIG_ESP_SIP_SERVER_PORT),
		.sin_addr.s_addr = inet_addr(CONFIG_ESP_SIP_SERVER)
	};

	char msg[2048];
	while (1) {
		sip_session_list_t *session =
			add_sip_session(UUIDSTR "@%s:%s:%d", UUID2STR(call_id),
					USERNAME, SERVER, PORT);
		session->status = REGISTRATION;

		size_t msg_len = gen_register_request(
			client_ip, session->call_id, NULL, msg, sizeof(msg));

		udp_send(&dest, msg, msg_len);

		vTaskDelay(pdMS_TO_TICKS(55000));
	}
}
