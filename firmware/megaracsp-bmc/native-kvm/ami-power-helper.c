#include <stddef.h>
#include <stdint.h>

typedef uint16_t ipmi_result;

/*
 * Local UDS AUTH_BYPASS mode verified against MegaRAC SP libipmi.so.3.53.0
 * (Create_IPMI20_UDS_Session: a9 == 2 calls UDSGetDeviceID and activates the
 * session with the requested privilege level without credentials).
 */
#define LIBIPMI_UDS_AUTH_BYPASS 2U
#define LIBIPMI_PRIV_ADMIN 4U
#define LIBIPMI_TIMEOUT_SEC 5U

struct ami_chassis_status {
	uint8_t power_state;
	uint8_t last_power_event;
	uint8_t identify_supported;
	uint8_t reserved;
	uint32_t identify_state;
};

_Static_assert(sizeof(struct ami_chassis_status) == 8, "unexpected ami_chassis_status size");

extern ipmi_result LIBIPMI_Create_IPMI_Local_Session(void *session, char *username,
	char *password, uint8_t *privilege, void *reserved, uint8_t authenticate, unsigned timeout);
extern ipmi_result LIBIPMI_CloseSession(void *session);
extern ipmi_result LIBIPMI_HL_GetChassisStatus(void *session, unsigned timeout, void *status);
extern ipmi_result LIBIPMI_HL_PowerOff(void *session, unsigned timeout);
extern ipmi_result LIBIPMI_HL_PowerUp(void *session, unsigned timeout);
extern ipmi_result LIBIPMI_HL_PowerCycle(void *session, unsigned timeout);
extern ipmi_result LIBIPMI_HL_HardReset(void *session, unsigned timeout);
extern ipmi_result LIBIPMI_HL_SoftOff(void *session, unsigned timeout);

static uint32_t session_storage[1024];
static char empty_string[] = "";

static size_t string_length(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static int string_equal(const char *left, const char *right)
{
	while (*left == *right && *left != '\0') {
		left++;
		right++;
	}
	return *left == *right;
}

static void write_stdout(const char *text)
{
	register long r0 __asm__("r0") = 1;
	register const char *r1 __asm__("r1") = text;
	register size_t r2 __asm__("r2") = string_length(text);
	register long r7 __asm__("r7") = 4;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
}

int power_main(int argc, char **argv)
{
	uint8_t privilege = LIBIPMI_PRIV_ADMIN;
	struct ami_chassis_status chassis_status = {0};
	ipmi_result result;
	if (argc != 2)
		return 2;
	result = LIBIPMI_Create_IPMI_Local_Session(session_storage, empty_string, empty_string,
		&privilege, NULL, LIBIPMI_UDS_AUTH_BYPASS, LIBIPMI_TIMEOUT_SEC);
	if (result != 0)
		return 3;
	if (string_equal(argv[1], "status")) {
		result = LIBIPMI_HL_GetChassisStatus(session_storage, LIBIPMI_TIMEOUT_SEC, &chassis_status);
		if (result == 0)
			write_stdout(chassis_status.power_state != 0 ? "on\n" : "off\n");
	} else if (string_equal(argv[1], "on")) {
		result = LIBIPMI_HL_PowerUp(session_storage, LIBIPMI_TIMEOUT_SEC);
	} else if (string_equal(argv[1], "off")) {
		result = LIBIPMI_HL_PowerOff(session_storage, LIBIPMI_TIMEOUT_SEC);
	} else if (string_equal(argv[1], "soft")) {
		result = LIBIPMI_HL_SoftOff(session_storage, LIBIPMI_TIMEOUT_SEC);
	} else if (string_equal(argv[1], "cycle")) {
		result = LIBIPMI_HL_PowerCycle(session_storage, LIBIPMI_TIMEOUT_SEC);
	} else if (string_equal(argv[1], "reset")) {
		result = LIBIPMI_HL_HardReset(session_storage, LIBIPMI_TIMEOUT_SEC);
	} else {
		result = 1;
	}
	LIBIPMI_CloseSession(session_storage);
	return result == 0 ? 0 : 4;
}
