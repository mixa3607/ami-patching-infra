#include <stddef.h>
#include <stdint.h>

enum rmedia_type {
	RMEDIA_CD = 1,
	RMEDIA_FD = 2,
	RMEDIA_HD = 4,
};

struct rmedia_config {
	char name[256];
	char image[256];
	char ipaddr[63];
	char username[256];
	char password_clear[32];
	char sharetype[6];
	char domain[256];
	uint32_t start;
	uint32_t success;
	uint32_t errorcode;
} __attribute__((packed));

extern uint32_t GetRMediaCfg(struct rmedia_config records[3]);
extern int SetRMediaCfg(struct rmedia_config records[3]);
extern int RMediaStartAndStop(unsigned type, unsigned start);
extern int socket(int domain, int type, int protocol);
extern int connect(int fd, const void *address, unsigned length);
extern int read(int fd, void *buffer, unsigned length);
extern int write(int fd, const void *buffer, unsigned length);
extern int close(int fd);

_Static_assert(sizeof(struct rmedia_config) == 1137, "unexpected RMedia config ABI");

/* libvmedia imports these application-owned feature caches from AMI daemons. */
char g_coremacros[300];
char g_corefeatures[872];

#define WEB_USER_FILE "/conf/native-kvm.users"
#define WEB_RESPONSE_MAX 8192
static int web_error;
static int web_errno;

struct sockaddr_in6 {
	uint16_t family;
	uint16_t port;
	uint32_t flowinfo;
	uint8_t address[16];
	uint32_t scope_id;
};

static size_t text_length(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static int text_equal(const char *left, const char *right)
{
	while (*left == *right && *left != '\0') {
		left++;
		right++;
	}
	return *left == *right;
}

static const char *find_text(const char *text, const char *needle)
{
	size_t needle_size = text_length(needle);
	if (needle_size == 0)
		return text;
	for (; *text != '\0'; text++) {
		size_t index = 0;
		while (index < needle_size && text[index] == needle[index]) index++;
		if (index == needle_size) return text;
	}
	return NULL;
}

static int copy_text(char *destination, size_t destination_size, const char *source)
{
	size_t length = text_length(source);
	if (length >= destination_size)
		return -1;
	for (size_t index = 0; index <= length; index++)
		destination[index] = source[index];
	return 0;
}

static int base64_encode(char *destination, size_t destination_size, const char *source)
{
	static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t input = text_length(source);
	size_t output = ((input + 2) / 3) * 4;
	size_t written = 0;
	if (output >= destination_size)
		return -1;
	for (size_t offset = 0; offset < input; offset += 3) {
		uint32_t value = (uint32_t)(uint8_t)source[offset] << 16;
		if (offset + 1 < input) value |= (uint32_t)(uint8_t)source[offset + 1] << 8;
		if (offset + 2 < input) value |= (uint8_t)source[offset + 2];
		destination[written++] = alphabet[(value >> 18) & 63];
		destination[written++] = alphabet[(value >> 12) & 63];
		destination[written++] = offset + 1 < input ? alphabet[(value >> 6) & 63] : '=';
		destination[written++] = offset + 2 < input ? alphabet[value & 63] : '=';
	}
	destination[written] = '\0';
	return 0;
}

static void zero(void *destination, size_t length)
{
	uint8_t *bytes = destination;
	while (length != 0) {
		*bytes++ = 0;
		length--;
	}
}

static void write_stdout(const char *text)
{
	register long r0 __asm__("r0") = 1;
	register const char *r1 __asm__("r1") = text;
	register size_t r2 __asm__("r2") = text_length(text);
	register long r7 __asm__("r7") = 4;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
}

static int open_readonly(const char *path)
{
	register const char *r0 __asm__("r0") = path;
	register long r1 __asm__("r1") = 0;
	register long r2 __asm__("r2") = 0;
	register long r7 __asm__("r7") = 5;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return (int)(intptr_t)r0;
}

static int read_file(int fd, char *buffer, size_t size)
{
	register long r0 __asm__("r0") = fd;
	register char *r1 __asm__("r1") = buffer;
	register size_t r2 __asm__("r2") = size;
	register long r7 __asm__("r7") = 3;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return (int)r0;
}

static void close_file(int fd)
{
	register long r0 __asm__("r0") = fd;
	register long r7 __asm__("r7") = 6;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory");
}

static int socket_stream(void)
{
	return socket(10, 1, 6);
}

static int connect_bmc(int fd)
{
	struct sockaddr_in6 address;
	zero(&address, sizeof(address));
	address.family = 10;
	address.port = 0x5000; /* port 80 in network byte order */
	address.address[10] = 0xff;
	address.address[11] = 0xff;
	address.address[12] = 192;
	address.address[13] = 168;
	address.address[14] = 1;
	address.address[15] = 146;
	return connect(fd, &address, sizeof(address));
}

static int write_all(int fd, const char *text, size_t length)
{
	while (length != 0) {
		register long r0 __asm__("r0") = fd;
		register const char *r1 __asm__("r1") = text;
		register size_t r2 __asm__("r2") = length;
		register long r7 __asm__("r7") = 4;
		__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
		if (r0 <= 0)
			return -1;
		text += r0;
		length -= (size_t)r0;
	}
	return 0;
}

static int read_response(int fd, char response[WEB_RESPONSE_MAX])
{
	size_t used = 0;
	while (used + 1 < WEB_RESPONSE_MAX) {
		register long r0 __asm__("r0") = fd;
		register char *r1 __asm__("r1") = response + used;
		register size_t r2 __asm__("r2") = WEB_RESPONSE_MAX - used - 1;
		register long r7 __asm__("r7") = 3;
		__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
		if (r0 < 0)
			return -1;
		if (r0 == 0)
			break;
		used += (size_t)r0;
	}
	response[used] = '\0';
	return used != 0 && find_text(response, "HTTP/1.1 200") != NULL ? 0 : -1;
}

static int append_text(char **output, size_t *remaining, const char *text)
{
	while (*text != '\0') {
		if (*remaining <= 1)
			return -1;
		*(*output)++ = *text++;
		(*remaining)--;
	}
	**output = '\0';
	return 0;
}

static int append_unsigned(char **output, size_t *remaining, unsigned value)
{
	static const unsigned divisors[] = {1000000000U, 100000000U, 10000000U, 1000000U,
		100000U, 10000U, 1000U, 100U, 10U, 1U};
	int started = 0;
	for (size_t index = 0; index < sizeof(divisors) / sizeof(divisors[0]); index++) {
		unsigned digit = 0;
		while (value >= divisors[index]) { value -= divisors[index]; digit++; }
		if (digit != 0 || started) {
			char text[2] = {(char)('0' + digit), '\0'};
			if (append_text(output, remaining, text) < 0) return -1;
			started = 1;
		}
	}
	if (!started && append_text(output, remaining, "0") < 0) return -1;
	return 0;
}

static int read_credentials(char username[64], char password[64])
{
	char input[128];
	int fd = open_readonly(WEB_USER_FILE);
	int count;
	size_t split = 0;
	if (fd < 0)
		return -1;
	count = read_file(fd, input, sizeof(input) - 1);
	close_file(fd);
	if (count <= 0)
		return -1;
	input[count] = '\0';
	while (split < (size_t)count && input[split] != ':' && input[split] != '\n' && input[split] != '\r')
		split++;
	if (split == 0 || split == (size_t)count || input[split] != ':' || split >= 64)
		return -1;
	for (size_t i = 0; i < split; i++) username[i] = input[i];
	username[split] = '\0';
	for (size_t i = 0; split + 1 + i < (size_t)count && input[split + 1 + i] != '\n' &&
		input[split + 1 + i] != '\r'; i++) {
		if (i >= 63) return -1;
		password[i] = input[split + 1 + i];
		password[i + 1] = '\0';
	}
	return password[0] == '\0' ? -1 : 0;
}

static int json_value(const char *text, const char *name, char *value, size_t value_size)
{
	char key[96];
	const char *match;
	size_t name_size = text_length(name);
	if (name_size + 3 > sizeof(key))
		return -1;
	key[0] = '\'';
	for (size_t i = 0; i < name_size; i++) key[i + 1] = name[i];
	key[name_size + 1] = '\'';
	key[name_size + 2] = '\0';
	if ((match = find_text(text, key)) == NULL)
		return -1;
	match += name_size + 2;
	while (*match == ' ' || *match == '\t' || *match == ':') match++;
	if (*match != '\'') return -1;
	match++;
	for (size_t i = 0; match[i] != '\0' && match[i] != '\''; i++) {
		if (i + 1 >= value_size) return -1;
		value[i] = match[i];
		value[i + 1] = '\0';
	}
	return *match == '\'' ? 0 : -1;
}

struct web_session {
	char cookie[128];
	char id[128];
	char csrf[128];
};

static int append_form(char **output, size_t *remaining, const char *text)
{
	static const char hex[] = "0123456789ABCDEF";
	while (*text != '\0') {
		unsigned char character = (unsigned char)*text++;
		if ((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
		    (character >= '0' && character <= '9') || character == '-' || character == '_' || character == '.') {
			char value[2] = {(char)character, '\0'};
			if (append_text(output, remaining, value) < 0) return -1;
		} else if (character == ' ') {
			if (append_text(output, remaining, "+") < 0) return -1;
		} else {
			char value[] = {'%', hex[character >> 4], hex[character & 15], '\0'};
			if (append_text(output, remaining, value) < 0) return -1;
		}
	}
	return 0;
}

static int hapi_success(const char *response)
{
	const char *status = find_text(response, "\"HAPI_STATUS\"");
	if (status == NULL) return -1;
	while (*status != '\0' && *status != ':') status++;
	if (*status++ != ':') return -1;
	while (*status == ' ' || *status == '\t') status++;
	return status[0] == '0' && (status[1] == ',' || status[1] == '}' || status[1] == ' ' || status[1] == '\r' || status[1] == '\n') ? 0 : -1;
}

static int web_post(const char *path, const char *body, const struct web_session *session,
	char response[WEB_RESPONSE_MAX])
{
	char request[1024];
	char *output = request;
	size_t remaining = sizeof(request);
	int fd;
	if (append_text(&output, &remaining, "POST ") < 0 || append_text(&output, &remaining, path) < 0 ||
	    append_text(&output, &remaining, " HTTP/1.1\r\nHost: 192.168.1.146\r\nConnection: close\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: ") < 0 ||
	    append_unsigned(&output, &remaining, (unsigned)text_length(body)) < 0)
		return -1;
	if (session != NULL && (append_text(&output, &remaining, "\r\nCookie: SessionCookie=") < 0 ||
		append_text(&output, &remaining, session->cookie) < 0 || append_text(&output, &remaining, "; SESSION_ID=") < 0 ||
		append_text(&output, &remaining, session->id) < 0 || append_text(&output, &remaining, "\r\nCSRFTOKEN: ") < 0 ||
		append_text(&output, &remaining, session->csrf) < 0))
		return -1;
	if (append_text(&output, &remaining, "\r\n\r\n") < 0 || append_text(&output, &remaining, body) < 0)
		return -1;
	fd = socket_stream();
	if (fd < 0) { web_error = 1; return -1; }
	{ int result = connect_bmc(fd); if (result < 0) { web_error = 2; web_errno = -result; close_file(fd); return -1; } }
	if (write_all(fd, request, text_length(request)) < 0) {
		web_error = 3;
		if (fd >= 0) close_file(fd);
		return -1;
	}
	if (read_response(fd, response) < 0) {
		web_error = 4;
		close_file(fd);
		return -1;
	}
	close_file(fd);
	if (hapi_success(response) < 0) { web_error = 5; return -1; }
	return 0;
}

static int create_web_session(struct web_session *session, char response[WEB_RESPONSE_MAX])
{
	char username[64], password[64], body[256];
	char *output = body;
	size_t remaining = sizeof(body);
	zero(username, sizeof(username));
	zero(password, sizeof(password));
	if (read_credentials(username, password) < 0 || append_text(&output, &remaining, "WEBVAR_USERNAME=") < 0 ||
		append_form(&output, &remaining, username) < 0 ||
	    append_text(&output, &remaining, "&WEBVAR_PASSWORD=") < 0 || append_form(&output, &remaining, password) < 0 ||
	    web_post("/rpc/WEBSES/create.asp", body, NULL, response) < 0)
		return -1;
	if (json_value(response, "SESSION_COOKIE", session->cookie, sizeof(session->cookie)) ||
		json_value(response, "SESSION_ID", session->id, sizeof(session->id)) ||
		json_value(response, "CSRFTOKEN", session->csrf, sizeof(session->csrf))) { web_error = 6; return -1; }
	return 0;
}

static void write_unsigned(uint32_t value)
{
	static const uint32_t divisors[] = {
		1000000000U, 100000000U, 10000000U, 1000000U, 100000U,
		10000U, 1000U, 100U, 10U, 1U,
	};
	int started = 0;
	if (value == 0) {
		write_stdout("0");
		return;
	}
	for (size_t index = 0; index < sizeof(divisors) / sizeof(divisors[0]); index++) {
		uint32_t digit = 0;
		while (value >= divisors[index]) {
			value -= divisors[index];
			digit++;
		}
		if (digit != 0 || started) {
			char output[2] = {(char)('0' + digit), '\0'};
			write_stdout(output);
			started = 1;
		}
	}
}

static void write_signed(int32_t value)
{
	if (value < 0) {
		write_stdout("-");
		write_unsigned((uint32_t)(-(value + 1)) + 1U);
	} else {
		write_unsigned((uint32_t)value);
	}
}

static void write_json_string(const uint8_t *text, size_t maximum)
{
	static const char hex[] = "0123456789abcdef";
	write_stdout("\"");
	for (size_t index = 0; index < maximum && text[index] != '\0'; index++) {
		char output[2] = {(char)text[index], '\0'};
		if (text[index] == '"' || text[index] == '\\')
			write_stdout("\\");
		if (text[index] >= 0x20) {
			write_stdout(output);
		} else {
			char escaped[] = {'\\', 'u', '0', '0', hex[text[index] >> 4], hex[text[index] & 15], '\0'};
			write_stdout(escaped);
		}
	}
	write_stdout("\"");
}

static int parse_image_index(const char *text, unsigned *index)
{
	unsigned value = 0;
	if (*text == '\0')
		return -1;
	while (*text != '\0') {
		if (*text < '0' || *text > '9' || value > 25)
			return -1;
		value = value * 10U + (unsigned)(*text++ - '0');
	}
	if (value > 255)
		return -1;
	*index = value;
	return 0;
}

static int json_number(const char *text, const char *name, unsigned *value)
{
	char key[96];
	const char *match;
	size_t name_size = text_length(name);
	unsigned result = 0;
	if (name_size + 3 > sizeof(key)) return -1;
	key[0] = '\'';
	for (size_t i = 0; i < name_size; i++) key[i + 1] = name[i];
	key[name_size + 1] = '\'';
	key[name_size + 2] = '\0';
	match = find_text(text, key);
	if (match == NULL) return -1;
	match += name_size + 2;
	while (*match == ' ' || *match == '\t' || *match == ':') match++;
	if (*match < '0' || *match > '9') return -1;
	while (*match >= '0' && *match <= '9') result = result * 10U + (unsigned)(*match++ - '0');
	*value = result;
	return 0;
}

static int image_record(const char *record, unsigned *index, char name[256], const char **next)
{
	const char *end = record;
	unsigned type;
	while (*end != '\0' && *end != '}') end++;
	if (json_number(record, "IMAGE_TYPE", &type) < 0 || type != RMEDIA_HD ||
	    json_number(record, "IMAGE_INDEX", index) < 0) return -1;
	if (json_value(record, "IMAGE_NAME", name, 256) < 0)
		copy_text(name, 256, "unnamed");
	*next = *end == '}' ? end + 1 : end;
	return 0;
}

static int get_hdd_images(char response[WEB_RESPONSE_MAX])
{
	struct web_session session;
	if (create_web_session(&session, response) < 0) return -1;
	return web_post("/rpc/getrmediaimages.asp", "", &session, response);
}

static int write_hdd_images(const char *response, unsigned wanted_index, int check_only)
{
	const char *cursor = response;
	unsigned count = 0;
	int found = 0;
	if (!check_only) write_stdout("{\"images\":[");
	while ((cursor = find_text(cursor, "'IMAGE_TYPE'")) != NULL) {
		const char *record = cursor;
		char name[256];
		unsigned index;
		zero(name, sizeof(name));
		while (record > response && record[-1] != '{') record--;
		if (image_record(record, &index, name, &cursor) < 0) { cursor++; continue; }
		if (index == wanted_index) found = 1;
		if (!check_only) {
			if (count++ != 0) write_stdout(",");
			write_stdout("{\"index\":");
			write_unsigned(index);
			write_stdout(",\"name\":");
			write_json_string((const uint8_t *)name, sizeof(name));
			write_stdout("}");
		}
	}
	if (!check_only) write_stdout("]}\n");
	return check_only && !found ? -1 : 0;
}

static int redirect_hdd(unsigned start, unsigned requested_index)
{
	char response[WEB_RESPONSE_MAX];
	struct web_session session;
	char body[96];
	char *output = body;
	size_t remaining = sizeof(body);
	if (create_web_session(&session, response) < 0 ||
		append_text(&output, &remaining, "MEDIA_TYPE=1&IMAGE_TYPE=4&IMAGE_INDEX=") < 0 ||
		append_unsigned(&output, &remaining, requested_index) < 0 ||
		append_text(&output, &remaining, start ? "&START_BIT=1" : "&START_BIT=0") < 0)
		return -1;
	return web_post("/rpc/startredirection.asp", body, &session, response);
}

static int parse_type(const char *text, unsigned *type, unsigned *index)
{
	if (text_equal(text, "cd")) { *type = RMEDIA_CD; *index = 0; return 0; }
	if (text_equal(text, "floppy")) { *type = RMEDIA_FD; *index = 1; return 0; }
	if (text_equal(text, "hd")) { *type = RMEDIA_HD; *index = 2; return 0; }
	return -1;
}

static int text_contains(const char *text, size_t text_size, const char *needle)
{
	size_t needle_size = text_length(needle);
	if (needle_size > text_size)
		return 0;
	for (size_t index = 0; index + needle_size <= text_size; index++) {
		size_t offset = 0;
		while (offset < needle_size && text[index + offset] == needle[offset])
			offset++;
		if (offset == needle_size)
			return 1;
	}
	return 0;
}

static int is_mounted(unsigned index)
{
	static const char *const targets[] = {
		" /usr/local/rmedia/cd ", " /usr/local/rmedia/fd ", " /usr/local/rmedia/hd ",
	};
	char mounts[4096];
	int fd = open_readonly("/proc/mounts");
	int count;
	if (fd < 0)
		return 0;
	count = read_file(fd, mounts, sizeof(mounts));
	close_file(fd);
	return count > 0 && text_contains(mounts, (size_t)count, targets[index]);
}

static void write_status(const struct rmedia_config records[3], uint32_t valid)
{
	static const char *const names[] = {"cd", "floppy", "hd"};
	write_stdout("{\"available\":{");
	for (unsigned index = 0; index < 3; index++) {
		if (index != 0)
			write_stdout(",");
		write_stdout("\"");
		write_stdout(names[index]);
		write_stdout("\":");
		write_unsigned((valid >> (index * 8U)) & 1U);
	}
	write_stdout("},\"media\":{");
	for (unsigned index = 0; index < 3; index++) {
		if (index != 0)
			write_stdout(",");
		write_stdout("\"");
		write_stdout(names[index]);
		write_stdout("\":{\"start\":");
		write_unsigned(records[index].start);
		write_stdout(",\"success\":");
		write_signed((int32_t)records[index].success);
		write_stdout(",\"error\":");
		write_signed((int32_t)records[index].errorcode);
		write_stdout(",\"mounted\":");
		write_unsigned((uint32_t)is_mounted(index));
		write_stdout("}");
	}
	write_stdout("}}\n");
}

int vmedia_main(int argc, char **argv)
{
	struct rmedia_config records[3];
	unsigned type;
	unsigned index;
	uint32_t valid;
	zero(records, sizeof(records));
	if (argc == 2 && text_equal(argv[1], "status")) {
		valid = GetRMediaCfg(records) & 0x00ffffffU;
		write_status(records, valid);
		return 0;
	}
	if (argc == 2 && text_equal(argv[1], "hdd-images")) {
		char response[WEB_RESPONSE_MAX];
		return get_hdd_images(response) == 0 && write_hdd_images(response, 0, 0) == 0 ? 0 : 4;
	}
	if (argc == 3 && text_equal(argv[1], "hdd-redirect") && text_equal(argv[2], "stop")) {
		if (redirect_hdd(0, 0) == 0) return 0;
		write_unsigned((uint32_t)web_error); write_stdout(":"); write_unsigned((uint32_t)web_errno); write_stdout("\n"); return 4;
	}
	if (argc == 4 && text_equal(argv[1], "hdd-redirect") && text_equal(argv[2], "start") &&
	    parse_image_index(argv[3], &index) == 0) {
		if (redirect_hdd(1, index) == 0) return 0;
		write_unsigned((uint32_t)web_error); write_stdout(":"); write_unsigned((uint32_t)web_errno); write_stdout("\n"); return 4;
	}
	if (argc == 3 && text_equal(argv[1], "unmount") && parse_type(argv[2], &type, &index) == 0)
		return RMediaStartAndStop(type, 0) == 0 ? 0 : 4;
	if (argc != 10 || !text_equal(argv[1], "mount") ||
	    parse_type(argv[2], &type, &index) < 0 ||
	    (!text_equal(argv[3], "nfs") && !text_equal(argv[3], "cifs")))
		return 2;
	valid = GetRMediaCfg(records) & 0x00ffffffU;
	if ((valid & (1U << (index * 8U))) == 0)
		return 3;
	zero(&records[index].name, sizeof(records[index].name));
	zero(&records[index].image, sizeof(records[index].image));
	zero(&records[index].ipaddr, sizeof(records[index].ipaddr));
	zero(&records[index].username, sizeof(records[index].username));
	zero(&records[index].password_clear, sizeof(records[index].password_clear));
	zero(&records[index].sharetype, sizeof(records[index].sharetype));
	zero(&records[index].domain, sizeof(records[index].domain));
	if (copy_text(records[index].name, sizeof(records[index].name), argv[6]) < 0 ||
	    base64_encode(records[index].image, sizeof(records[index].image), argv[5]) < 0 ||
	    copy_text(records[index].ipaddr, sizeof(records[index].ipaddr), argv[4]) < 0 ||
	    copy_text(records[index].username, sizeof(records[index].username), argv[7]) < 0 ||
	    copy_text(records[index].password_clear, sizeof(records[index].password_clear), argv[8]) < 0 ||
	    copy_text(records[index].domain, sizeof(records[index].domain), argv[9]) < 0 ||
	    copy_text(records[index].sharetype, sizeof(records[index].sharetype), argv[3]) < 0)
		return 2;
	if (SetRMediaCfg(records) != 0)
		return 4;
	return RMediaStartAndStop(type, 1) == 0 ? 0 : 4;
}
