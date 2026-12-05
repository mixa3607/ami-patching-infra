#include <stddef.h>
#include <stdint.h>

/*
 * Link-time stub matching the 8 LIBIPMI_* exports of MegaRAC SP's
 * /usr/local/lib/libipmi.so.3.53.0 (SONAME libipmi.so.3). Used so
 * ami-power-helper links reproducibly without extracting 50_root.cramfs.
 */
typedef uint16_t ipmi_result;

ipmi_result LIBIPMI_Create_IPMI_Local_Session(void *session, char *username,
	char *password, uint8_t *privilege, void *reserved, uint8_t authenticate, unsigned timeout)
{
	(void)session; (void)username; (void)password; (void)privilege;
	(void)reserved; (void)authenticate; (void)timeout;
	return 0;
}

ipmi_result LIBIPMI_CloseSession(void *session) { (void)session; return 0; }
ipmi_result LIBIPMI_HL_GetChassisStatus(void *session, unsigned timeout, void *status)
{
	(void)session; (void)timeout; (void)status; return 0;
}
ipmi_result LIBIPMI_HL_PowerOff(void *session, unsigned timeout) { (void)session; (void)timeout; return 0; }
ipmi_result LIBIPMI_HL_PowerUp(void *session, unsigned timeout) { (void)session; (void)timeout; return 0; }
ipmi_result LIBIPMI_HL_PowerCycle(void *session, unsigned timeout) { (void)session; (void)timeout; return 0; }
ipmi_result LIBIPMI_HL_HardReset(void *session, unsigned timeout) { (void)session; (void)timeout; return 0; }
ipmi_result LIBIPMI_HL_SoftOff(void *session, unsigned timeout) { (void)session; (void)timeout; return 0; }
