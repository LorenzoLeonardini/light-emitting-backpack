#include "sip.h"

// TODO: handle cancel
// TODO: cleanup stale sessions to prevent memory leaks

#include "FreeRTOSConfig.h"
#include "debug_led.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"
#include "freertos/projdefs.h"
#include "http.h"
#include "leds.h"
#include "nvs.h"
#include "portmacro.h"
#include "rtp.h"
#include "sdp.h"
#include "utils.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_md5.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "picohttpparser.h"
#include "sdkconfig.h"
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/types.h>

#define TAG "SIP"
#define SERVER CONFIG_ESP_SIP_SERVER
#define PORT CONFIG_ESP_SIP_SERVER_PORT
#define USERNAME CONFIG_ESP_SIP_USER
#define PASSWORD CONFIG_ESP_SIP_PASSWORD

#define ADMIN_EXTENSION CONFIG_ESP_SIP_ADMIN_EXTENSION
#define REGISTRATION_EXPIRATION CONFIG_ESP_SIP_REGISTRATION_EXPIRATION
#define RATE_LIMIT CONFIG_ESP_SIP_RATE_LIMIT

#define HASH_FORMAT "%016llx%016llx"
#define HASH_BUF(x)                            \
	__builtin_bswap64(((uint64_t *)x)[0]), \
		__builtin_bswap64(((uint64_t *)x)[1])

#define MIN(x, y) (x < y ? x : y)

#define HDRCMP(x, y) (x##_len == strlen(y) && strncmp(x, y, strlen(y)) == 0)

#define BUF_SIZE 2048

static bool s_connected = false;

static nvs_handle_t s_nvs_handle;
static uint32_t s_call_count;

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
	if (HDRCMP(name, "realm")) {
		out->realm_len = MIN(value_len, sizeof(out->realm));
		strncpy(out->realm, value, out->realm_len);
	} else if (HDRCMP(name, "nonce")) {
		out->nonce_len = MIN(value_len, sizeof(out->nonce));
		strncpy(out->nonce, value, out->nonce_len);
	} else if (HDRCMP(name, "algorithm")) {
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
	esp_timer_handle_t retx_timer;
} udp_msg_t;

static char s_client_ip[16];
static int s_sip_sock;
static QueueHandle_t s_tx_queue;

static int s_led_session_offset = 0;

// there is only one task reading and deleting, and only one task creating and
// inserting. one global lock should be fine, but keep in mind that there is
// no guarantee of the validity of saved session pointers
static SemaphoreHandle_t s_lock;
static sip_session_list_t *s_sip_session_list = NULL;
static _Atomic uint s_cseq = 1;

static esp_timer_handle_t s_rtp_timer_handle;

void rtp_tx_loop(void *arg)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);

	sip_session_list_t *cur = s_sip_session_list;
	while (cur != NULL) {
		if (cur->status == IN_CALL &&
		    cur->session_data->remote_ip != -1 &&
		    cur->session_data->remote_port != (uint16_t)-1) {
			rtp_send_stream(s_sip_sock, cur);
		}
		cur = cur->next;
	}

	xSemaphoreGive(s_lock);
}

static uint cseq()
{
	return atomic_fetch_add(&s_cseq, 1);
}

static size_t gen_register_request(char *client_ip, char *call_id, uint cseq_id,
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
		"Expires: %d\r\n"
		"User-Agent: LEB\r\n",
		SERVER, PORT, /* REGISTER */
		client_ip, RNG_BUF(branch), /* Via */
		USERNAME, SERVER, PORT, RNG_BUF(tag), /* From */
		USERNAME, SERVER, PORT, /* To */
		USERNAME, client_ip, /* Contact */ /* Max-Forwards */
		call_id, /* Call-ID */
		REGISTRATION_EXPIRATION /* Expiration */
	);

	if (www_authenticate == NULL) {
		return offset + snprintf(msg + offset, msg_len - offset,
					 "CSeq: %u REGISTER\r\n"
					 "\r\n",
					 cseq_id);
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
		       cseq_id, //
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
		s_sip_session_list = session->next;
		goto cleanup;
	}

	sip_session_list_t *cur = s_sip_session_list;
	while (cur && cur->next != session) {
		cur = cur->next;
	}
	// session doesn't seem to be inside the list
	if (cur == NULL) {
		xSemaphoreGive(s_lock);
		return;
	}
	cur->next = session->next;

cleanup:
	if (session->session_data != NULL) {
		free(session->session_data);
	}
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

static sip_session_list_t *find_sip_session_from_port(uint16_t port)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	sip_session_list_t *cur = s_sip_session_list;

	while (cur != NULL) {
		if (cur->session_data->remote_port == port) {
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

#define RETX_IGNORE_LEN 512
static _Atomic int retx_req_ignore[RETX_IGNORE_LEN];
static _Atomic int retx_res_ignore[RETX_IGNORE_LEN];

typedef struct {
	esp_timer_handle_t timer;

	uint retx_id;
	bool is_req;

	struct sockaddr_in dest;
	uint8_t *data;
	size_t len;

	int t1;
	int t2;
	int rep;
} retx_ctx_t;

void sip_retx_callback(void *arg)
{
	retx_ctx_t *ctx = (retx_ctx_t *)arg;
	int ignore;
	if (ctx->is_req) {
		ignore = atomic_load(
			&retx_req_ignore[ctx->retx_id % RETX_IGNORE_LEN]);
	} else {
		ignore = atomic_load(
			&retx_res_ignore[ctx->retx_id % RETX_IGNORE_LEN]);
	}

	// this has been handled and doesn't need retransmission
	if (ignore) {
cleanup_timer:
		esp_timer_delete(ctx->timer);
		free(ctx->data);
		free(ctx);
		return;
	}

	if (ctx->t1 == ctx->t2) {
		ctx->rep++;
		if (ctx->rep == 5) {
			ESP_LOGW(
				TAG,
				"UDP datagram has already been retransmitted plenty of times, deleting it.");
			// i know, a goto, criminal
			goto cleanup_timer;
		}
	} else {
		ctx->t1 *= 2;
		if (ctx->t1 > ctx->t2) {
			ctx->t1 = ctx->t2;
		}
	}

	if (esp_timer_start_once(ctx->timer, (uint64_t)ctx->t1 * 1000) !=
	    ESP_OK) {
		ESP_LOGE(TAG, "Cannot start retransmission timer");
		// i know, a goto, criminal
		goto cleanup_timer;
	} else {
		udp_msg_t msg = {
			.dest = ctx->dest,
			.len = ctx->len,
			.data = ctx->data,
			.retx_timer = ctx->timer,
		};

		ESP_LOGW(TAG, "UDP datagram retransmission (id %d)",
			 ctx->retx_id);

		if (xQueueSend(s_tx_queue, &msg, 0) == errQUEUE_FULL) {
			esp_timer_stop(ctx->timer);
			goto cleanup_timer;
		}
	}
}

static bool udp_send(const struct sockaddr_in *dest, const void *data,
		     size_t len, bool is_req, uint retx_id, int t1, int t2)
{
	uint8_t *buffer = malloc(len);
	memcpy(buffer, data, len);
	udp_msg_t msg = {
		.dest = *dest,
		.len = len,
		.data = buffer,
		.retx_timer = NULL,
	};

	retx_ctx_t *ctx = NULL;
	if (t1) {
		ctx = calloc(1, sizeof(retx_ctx_t));
		ctx->retx_id = retx_id;
		ctx->is_req = is_req;
		ctx->dest = *dest;
		ctx->data = buffer;
		ctx->len = len;
		ctx->t1 = t1;
		ctx->t2 = t2;
		if (is_req) {
			atomic_store(
				&retx_req_ignore[retx_id % RETX_IGNORE_LEN], 0);
		} else {
			atomic_store(
				&retx_res_ignore[retx_id % RETX_IGNORE_LEN], 0);
		}
		const esp_timer_create_args_t args = {
			.callback = &sip_retx_callback,
			.arg = ctx,
			.name = "once",
		};

		if (esp_timer_create(&args, &ctx->timer) != ESP_OK) {
			ESP_LOGE(TAG, "Cannot create retransmission timer");
			free(ctx);
		} else if (esp_timer_start_once(
				   ctx->timer, (uint64_t)t1 * 1000) != ESP_OK) {
			ESP_LOGE(TAG, "Cannot start retransmission timer");
			esp_timer_delete(ctx->timer);
			free(ctx);
		} else {
			// Let's create the retx stuff
			msg.retx_timer = ctx->timer;
		}
	}

	if (xQueueSend(s_tx_queue, &msg, 0) == errQUEUE_FULL) {
		if (msg.retx_timer) {
			esp_timer_stop(msg.retx_timer);
			esp_timer_delete(msg.retx_timer);
		}
		if (ctx != NULL) {
			free(ctx);
		}
		free(msg.data);
		return false;
	}

	return true;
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
		// this prevents leaking memory when a timer fails to start
		if (msg.retx_timer == NULL) {
			free(msg.data);
		}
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
		https_with_url(REGISTRATION_EXPIRATION, s_call_count);

		remove_sip_session(session);
		return;
	}

	assert(status == 401);

	www_authenticate_t www_authenticate = { 0 };

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "www-authenticate")) {
			parse_www_authenticate(headers[i].value,
					       headers[i].value_len,
					       &www_authenticate);
		}
	}

	uint cseq_id = cseq();
	size_t msg_len = gen_register_request(s_client_ip, session->call_id,
					      cseq_id, &www_authenticate,
					      s_rx_tmp_buf, BUF_SIZE);
	udp_send(source, s_rx_tmp_buf, msg_len, true, cseq_id, 500, 4000);
}

static void handle_response(int status, struct phr_header *headers,
			    size_t num_headers, const char *body,
			    struct sockaddr_in *source)
{
	const char *call_id_buf = NULL;
	size_t call_id_buf_len = 0;
	uint cseq_id;

	for (int i = 0; i < num_headers; i++) {
		lowercase((char *)headers[i].name, headers[i].name_len);
	}

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "call-id")) {
			call_id_buf = headers[i].value;
			call_id_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "cseq")) {
			sscanf(headers[i].value, "%u", &cseq_id);
		}
	}

	atomic_store(&retx_req_ignore[cseq_id % RETX_IGNORE_LEN], 1);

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

static void decline_call(struct phr_header *headers, size_t num_headers,
			 struct sockaddr_in *source)
{
	char tag[6];
	esp_fill_random(tag, sizeof(tag));
	uint cseq_id;

	const char *via_buf = NULL, *from_buf = NULL, *to_buf = NULL,
		   *call_id_buf = NULL, *cseq_buf = NULL;
	size_t via_buf_len = 0, from_buf_len = 0, to_buf_len = 0,
	       call_id_buf_len = 0, cseq_buf_len = 0;

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "via")) {
			via_buf = headers[i].value;
			via_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "from")) {
			from_buf = headers[i].value;
			from_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "to")) {
			to_buf = headers[i].value;
			to_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "call-id")) {
			call_id_buf = headers[i].value;
			call_id_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "cseq")) {
			cseq_buf = headers[i].value;
			cseq_buf_len = headers[i].value_len;
			sscanf(headers[i].value, "%u", &cseq_id);
		}
	}

	size_t len = snprintf(s_rx_tmp_buf, BUF_SIZE,
			      "SIP/2.0 603 Decline\r\n"
			      "Via: %.*s\r\n"
			      "From: %.*s\r\n"
			      "To: %.*s;tag=" RNG_FORMAT "\r\n"
			      "Contact: <sip:%s@%s:31337;transport=udp>\r\n"
			      "Call-ID: %.*s\r\n"
			      "CSeq: %.*s\r\n"
			      "User-Agent: LEB\r\n\r\n",
			      via_buf_len, via_buf, /* Via */
			      from_buf_len, from_buf, /* From */
			      to_buf_len, to_buf, RNG_BUF(tag), /* To */
			      USERNAME, s_client_ip, /* Contact */
			      call_id_buf_len, call_id_buf, /* Call-ID */
			      cseq_buf_len, cseq_buf // Cseq
	);

	udp_send(source, s_rx_tmp_buf, len, false, cseq_id, 500, 4000);
}

static void send_ok_response(struct phr_header *headers, size_t num_headers,
			     struct sockaddr_in *source, bool retx)
{
	uint cseq_id;

	const char *via_buf = NULL, *from_buf = NULL, *to_buf = NULL,
		   *call_id_buf = NULL, *cseq_buf = NULL;
	size_t via_buf_len = 0, from_buf_len = 0, to_buf_len = 0,
	       call_id_buf_len = 0, cseq_buf_len = 0;

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "via")) {
			via_buf = headers[i].value;
			via_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "from")) {
			from_buf = headers[i].value;
			from_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "to")) {
			to_buf = headers[i].value;
			to_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "call-id")) {
			call_id_buf = headers[i].value;
			call_id_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "cseq")) {
			cseq_buf = headers[i].value;
			cseq_buf_len = headers[i].value_len;
			sscanf(headers[i].value, "%u", &cseq_id);
		}
	}

	size_t len = snprintf(s_rx_tmp_buf, BUF_SIZE,
			      "SIP/2.0 200 Ok\r\n"
			      "Via: %.*s\r\n"
			      "From: %.*s\r\n"
			      "To: %.*s\r\n"
			      "Contact: <sip:%s@%s:31337;transport=udp>\r\n"
			      "Call-ID: %.*s\r\n"
			      "CSeq: %.*s\r\n"
			      "User-Agent: LEB\r\n\r\n",
			      via_buf_len, via_buf, /* Via */
			      from_buf_len, from_buf, /* From */
			      to_buf_len, to_buf, /* To */
			      USERNAME, s_client_ip, /* Contact */
			      call_id_buf_len, call_id_buf, /* Call-ID */
			      cseq_buf_len, cseq_buf // Cseq
	);

	udp_send(source, s_rx_tmp_buf, len, false, cseq_id, retx ? 500 : 0,
		 4000);
}

typedef struct {
	int64_t number;
	uint64_t ts;
} rate_limit_elem_t;

#define RATE_LIMIT_SZ 512
static rate_limit_elem_t s_rate_limit[RATE_LIMIT_SZ];
static uint16_t s_rate_limit_size = 0;

static bool check_rate_limit(int64_t number)
{
	if (number == ADMIN_EXTENSION) {
		return true;
	}

	uint64_t current_time = (uint64_t)(esp_timer_get_time() / 1000000ULL);
	for (int i = 0; i < s_rate_limit_size; i++) {
		if (s_rate_limit[i].number == number) {
			if (current_time < s_rate_limit[i].ts + RATE_LIMIT) {
				return false;
			}
			s_rate_limit[i].ts = current_time;
			return true;
		}

		if (current_time >= s_rate_limit[i].ts + RATE_LIMIT) {
			// delete this element
			s_rate_limit[i] = s_rate_limit[--s_rate_limit_size];
			// re-check at next iteration
			i--;
		}
	}

	if (s_rate_limit_size >= RATE_LIMIT_SZ) {
		return true;
	}

	s_rate_limit[s_rate_limit_size].number = number;
	s_rate_limit[s_rate_limit_size].ts = current_time;
	s_rate_limit_size++;
	return true;
}

static void handle_invite(struct phr_header *headers, size_t num_headers,
			  const char *body, int bodylen,
			  struct sockaddr_in *source, const char *call_id,
			  size_t call_id_len)
{
	// let's look at the current session state, in case we are getting a
	// retransmission
	sip_session_list_t *session = find_sip_session(call_id, call_id_len);
	if (session) {
		if (session->status == DECLINING) {
			decline_call(headers, num_headers, source);
			return;
		} else if (session->status == ANSWERING) {
			goto send_response;
		} else {
			ESP_LOGE(TAG, "We are in an inconsistent invite state");
			remove_sip_session(session);
		}
	}

	session = add_sip_session("%.*s", call_id_len, call_id);

	const char *sip_number;
	int64_t caller = -1;

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "from")) {
			// parse caller
			sip_number = strnstr(headers[i].value,
					     "sip:", headers[i].value_len);
			if (sip_number) {
				sscanf(sip_number, "sip:%lld", &caller);
			}
			break;
		}
	}

	if (caller < 0) {
		ESP_LOGE(TAG, "Cannot parse caller number");
		session->status = DECLINING;
		decline_call(headers, num_headers, source);
		return;
	}

	ESP_LOGW(TAG, "Receiving call from %lld (this is the %dth call)",
		 caller, s_call_count);

	if (!check_rate_limit(caller)) {
		ESP_LOGW(TAG, "%d is being rate limited", caller);
		session->status = DECLINING;
		decline_call(headers, num_headers, source);
		return;
	}

	if (caller != ADMIN_EXTENSION) {
		s_call_count++;
		nvs_set_u32(s_nvs_handle, "call_count", s_call_count);
		nvs_commit(s_nvs_handle);
	}

	session->status = ANSWERING;
	session->session_data = calloc(1, sizeof(sip_session_data_t));

	session->session_data->led_offset = s_led_session_offset++;
	s_led_session_offset %= 5;

	session->session_data->len =
		snprintf(session->session_data->data,
			 sizeof(session->session_data->data), "%lld", caller);

	set_leds(session->session_data->data, session->session_data->len,
		 session->session_data->led_offset);

send_response:
	// time to parse sdp
	size_t res_body_len =
		sdp_negotiation(body, bodylen, s_client_ip, s_rx_tmp_buf,
				BUF_SIZE, &session->session_data->remote_ip,
				&session->session_data->remote_port);

	// answer the call

	char tag[6];
	esp_fill_random(tag, sizeof(tag));
	uint cseq_id;

	const char *via_buf = NULL, *from_buf = NULL, *to_buf = NULL,
		   *call_id_buf = NULL, *cseq_buf = NULL;
	size_t via_buf_len = 0, from_buf_len = 0, to_buf_len = 0,
	       call_id_buf_len = 0, cseq_buf_len = 0;

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "via")) {
			via_buf = headers[i].value;
			via_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "from")) {
			from_buf = headers[i].value;
			from_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "to")) {
			to_buf = headers[i].value;
			to_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "call-id")) {
			call_id_buf = headers[i].value;
			call_id_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "cseq")) {
			cseq_buf = headers[i].value;
			cseq_buf_len = headers[i].value_len;
			sscanf(headers[i].value, "%u", &cseq_id);
		}
	}

	char *body_buf = s_rx_tmp_buf + BUF_SIZE - res_body_len;
	memcpy(body_buf, s_rx_tmp_buf, res_body_len);

	size_t len = snprintf(s_rx_tmp_buf, BUF_SIZE - res_body_len,
			      "SIP/2.0 200 Ok\r\n"
			      "Via: %.*s\r\n"
			      "From: %.*s\r\n"
			      "To: %.*s;tag=" RNG_FORMAT "\r\n"
			      "Contact: <sip:%s@%s:31337;transport=udp>\r\n"
			      "Call-ID: %.*s\r\n"
			      "CSeq: %.*s\r\n"
			      "Allow: INVITE, ACK, BYE, CANCEL, INFO\r\n"
			      "User-Agent: LEB\r\n"
			      "Content-Type: application/sdp\r\n"
			      "Content-Length: %d\r\n\r\n",
			      via_buf_len, via_buf, /* Via */
			      from_buf_len, from_buf, /* From */
			      to_buf_len, to_buf, RNG_BUF(tag), /* To */
			      USERNAME, s_client_ip, /* Contact */
			      call_id_buf_len, call_id_buf, /* Call-ID */
			      cseq_buf_len, cseq_buf, // Cseq
			      res_body_len // Content-Length
	);
	memmove(s_rx_tmp_buf + len, body_buf,
		MIN(res_body_len, BUF_SIZE - len));

	udp_send(source, s_rx_tmp_buf, len + res_body_len, false, cseq_id, 500,
		 4000);
}

static void handle_bye(struct phr_header *headers, size_t num_headers,
		       struct sockaddr_in *source, const char *call_id,
		       size_t call_id_len)
{
	sip_session_list_t *session = find_sip_session(call_id, call_id_len);
	if (session) {
		remove_sip_session(session);
	}
	send_ok_response(headers, num_headers, source, false);
}

static void handle_ack(struct phr_header *headers, size_t num_headers,
		       struct sockaddr_in *source, const char *call_id,
		       size_t call_id_len)
{
	sip_session_list_t *session = find_sip_session(call_id, call_id_len);
	if (session) {
		if (session->status == DECLINING) {
			remove_sip_session(session);
		} else if (session->status == ANSWERING) {
			session->status = IN_CALL;

			// start rtp stream
			if (session->session_data->remote_ip != -1 &&
			    session->session_data->remote_port !=
				    (uint16_t)-1) {
				esp_fill_random(&session->session_data->rtp.seq,
						2);
				esp_fill_random(&session->session_data->rtp.ts,
						4);
				esp_fill_random(
					&session->session_data->rtp.ssrc, 4);
			}
		} else {
			ESP_LOGE(TAG, "Acking a call in an undefined state");
		}
	}

	uint cseq_id = 0;
	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "cseq")) {
			sscanf(headers[i].value, "%u", &cseq_id);
		}
	}

	if (cseq_id) {
		atomic_store(&retx_res_ignore[cseq_id % RETX_IGNORE_LEN], 1);
	}
}

static void handle_info(struct phr_header *headers, size_t num_headers,
			const char *body, struct sockaddr_in *source,
			const char *call_id, size_t call_id_len)
{
	sip_session_list_t *session = find_sip_session(call_id, call_id_len);
	if (!session) {
		ESP_LOGE(TAG, "Received INFO packet for non-existing session");
		return;
	}
	if (session->status != IN_CALL) {
		ESP_LOGE(TAG, "Received INFO packet in an inconsistent state");
		return;
	}

	const char *content_type_buf = NULL;
	size_t content_type_buf_len = 0;

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "content-type")) {
			content_type_buf = headers[i].value;
			content_type_buf_len = headers[i].value_len;
			break;
		}
	}

	if (content_type_buf == NULL) {
		ESP_LOGE(TAG, "Received INFO packet with NO content-type");
		// TODO: probably should not ignore
		return;
	}

	if (!HDRCMP(content_type_buf, "application/dtmf-relay")) {
		ESP_LOGE(TAG,
			 "Received INFO packet with an unknown content-type");
		// TODO: probably should not ignore
		return;
	}

	int signal = -1;
	sscanf(body, "Signal=%d", &signal);
	if (session->session_data->len < 255) {
		session->session_data->len +=
			snprintf(session->session_data->data +
					 session->session_data->len,
				 sizeof(session->session_data->data) -
					 session->session_data->len,
				 "%d", signal);

		set_leds(session->session_data->data,
			 session->session_data->len,
			 session->session_data->led_offset);
	}

	send_ok_response(headers, num_headers, source, false);
}

static void handle_request(const char *method, size_t method_len,
			   struct phr_header *headers, size_t num_headers,
			   const char *body, int bodylen,
			   struct sockaddr_in *source)
{
	const char *call_id_buf = NULL;
	size_t call_id_buf_len = 0;
	uint cseq_id;

	for (int i = 0; i < num_headers; i++) {
		lowercase((char *)headers[i].name, headers[i].name_len);
	}

	for (int i = 0; i < num_headers; i++) {
		if (HDRCMP(headers[i].name, "call-id")) {
			call_id_buf = headers[i].value;
			call_id_buf_len = headers[i].value_len;
		} else if (HDRCMP(headers[i].name, "cseq")) {
			sscanf(headers[i].value, "%u", &cseq_id);
		}
	}

	if (call_id_buf == NULL) {
		ESP_LOGE(TAG, "Received SIP request with no Call-ID header");
		return;
	}

	if (HDRCMP(method, "ACK")) {
		handle_ack(headers, num_headers, source, call_id_buf,
			   call_id_buf_len);
		return;
	}

	if (HDRCMP(method, "INVITE")) {
		handle_invite(headers, num_headers, body, bodylen, source,
			      call_id_buf, call_id_buf_len);
		return;
	} else if (HDRCMP(method, "BYE")) {
		handle_bye(headers, num_headers, source, call_id_buf,
			   call_id_buf_len);
		return;
	} else if (HDRCMP(method, "INFO")) {
		handle_info(headers, num_headers, body, source, call_id_buf,
			    call_id_buf_len);
	}

	sip_session_list_t *session =
		find_sip_session(call_id_buf, call_id_buf_len);

	if (session == NULL) {
		ESP_LOGE(TAG,
			 "Received SIP request for a non-existing Call-ID");
		return;
	}
}

static void udp_rx_task(void *arg)
{
	char *buf = malloc(BUF_SIZE);
	s_rx_tmp_buf = malloc(BUF_SIZE);
	ssize_t buflen;
	size_t status_msg_len = 0;

	const char *method, *path, *status_msg;
	int ret, minor_version, status;
	struct phr_header headers[100];
	size_t method_len, path_len, num_headers;

	while (1) {
		struct sockaddr_in source;
		socklen_t slen = sizeof(source);

		while ((buflen = recvfrom(s_sip_sock, buf, BUF_SIZE, 0,
					  (struct sockaddr *)&source, &slen)) ==
			       -1 &&
		       errno == EINTR)
			;
		if (buflen <= 0) {
			ESP_LOGE(TAG, "recvfrom failed: errno %d, %s", errno,
				 strerror(errno));
			vTaskDelay(pdMS_TO_TICKS(100));
			continue;
		}

		if (buf[0] >> 7) {
			// RTP

			sip_session_list_t *session =
				find_sip_session_from_port(
					htons(source.sin_port));

			int code = parse_rtp_tel_event(buf, buflen, session);
			if (code < 0) {
				continue;
			}

			if (session->session_data->len < 255) {
				session->session_data
					->data[session->session_data->len++] =
					"0123456789*#ABCD"[code];

				set_leds(session->session_data->data,
					 session->session_data->len,
					 session->session_data->led_offset);
			}

			continue;
		}

		ESP_LOGI(TAG, "Received <<<<<<<<<<<<<<<<<<<<<<<<<<<<\n%.*s",
			 buflen, buf);

		// not enough bytes
		if (buflen < 4)
			continue;

		num_headers = sizeof(headers) / sizeof(headers[0]);

		// packet starts with "SIP/" -> it's a response
		if (buflen > 4 && buf[0] == 'S' && buf[1] == 'I' &&
		    buf[2] == 'P' && buf[3] == '/') {
			ret = phr_parse_response(buf, buflen, &minor_version,
						 &status, &status_msg,
						 &status_msg_len, headers,
						 &num_headers, 0);

			if (ret == -2) {
				ESP_LOGE(
					TAG,
					"SIP response is too long and doesn't fit into the buffer. Ignoring it.");
				continue;
			}
			if (ret < 0) {
				ESP_LOGE(TAG, "SIP response parse error");
				continue;
			}

			handle_response(status, headers, num_headers, buf + ret,
					&source);
		} else {
			ret = phr_parse_request(buf, buflen, &method,
						&method_len, &path, &path_len,
						&minor_version, headers,
						&num_headers, 0);

			if (ret == -2) {
				ESP_LOGE(
					TAG,
					"SIP request is too long and doesn't fit into the buffer. Ignoring it.");
				continue;
			}
			if (ret < 0) {
				ESP_LOGE(TAG, "SIP request parse error");
				continue;
			}

			handle_request(method, method_len, headers, num_headers,
				       buf + ret, buflen - ret, &source);
		}
	}

	free(buf);
}

void sip_client(char client_ip[16])
{
	s_connected = false;
	debug_orange();

	// TODO check err and early return with red led
	if (nvs_open("led_strip", NVS_READWRITE, &s_nvs_handle) == ESP_OK) {
		if (nvs_get_u32(s_nvs_handle, "call_count", &s_call_count) !=
		    ESP_OK) {
			s_call_count = 0;
			nvs_set_u32(s_nvs_handle, "call_count", s_call_count);
			nvs_commit(s_nvs_handle);
		}
	}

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
	s_tx_queue = xQueueCreate(32, sizeof(udp_msg_t));
	configASSERT(s_tx_queue);
	configASSERT(xTaskCreate(udp_rx_task, "udp_rx", 8192, NULL, 5, NULL));
	configASSERT(xTaskCreate(udp_tx_task, "udp_tx", 4096, NULL, 5, NULL));

	uuid_t call_id = uuid_create();

	struct sockaddr_in dest = {
		.sin_family = AF_INET,
		.sin_port = htons(CONFIG_ESP_SIP_SERVER_PORT),
		.sin_addr.s_addr = inet_addr(CONFIG_ESP_SIP_SERVER)
	};

	const esp_timer_create_args_t args = {
		.callback = &rtp_tx_loop,
		.name = "rtp",
	};

	if (esp_timer_create(&args, &s_rtp_timer_handle) != ESP_OK) {
		ESP_LOGE(TAG, "Cannot create retransmission timer");
		// TODO
	} else if (esp_timer_start_periodic(s_rtp_timer_handle,
					    (uint64_t)20000) != ESP_OK) {
		ESP_LOGE(TAG, "Cannot start retransmission timer");
		esp_timer_delete(s_rtp_timer_handle);
		// TODO
	}

	static char msg[2048];
	while (1) {
		sip_session_list_t *session =
			add_sip_session(UUIDSTR "@%s:%s:%d", UUID2STR(call_id),
					USERNAME, SERVER, PORT);
		session->status = REGISTRATION;

		uint cseq_id = cseq();
		size_t msg_len = gen_register_request(client_ip,
						      session->call_id, cseq_id,
						      NULL, msg, sizeof(msg));

		udp_send(&dest, msg, msg_len, true, cseq_id, 500, 4000);

		vTaskDelay(
			pdMS_TO_TICKS(REGISTRATION_EXPIRATION / 5 * 4 * 1000));
	}
}
