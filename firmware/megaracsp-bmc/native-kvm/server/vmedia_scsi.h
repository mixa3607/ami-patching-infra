#ifndef KVM_VMEDIA_SCSI_H
#define KVM_VMEDIA_SCSI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IUSB_SIGNATURE "IUSB    "
#define IUSB_HEADER_SIZE 32U
#define IUSB_SCSI_HDR_SIZE 61U
#define IUSB_AUTH_PACKET_SIZE 192U
#define IUSB_HB_PACKET_SIZE 62U
#define IUSB_MAX_DATA_LEN 131072U
#define IUSB_MAX_PACKET_SIZE (IUSB_SCSI_HDR_SIZE + IUSB_MAX_DATA_LEN + 64U)

#define IUSB_CMD_AUTH_ACK 0xF1U
#define IUSB_CMD_LOCAL_AUTH 0xF3U
#define IUSB_CMD_HEARTBEAT 0xF3U
#define IUSB_CMD_DISCONNECT_1 0xF5U
#define IUSB_CMD_DISCONNECT_2 0xF6U

#define IUSB_AUTH_ACCEPTED 1U

enum vmedia_scsi_action {
	VMEDIA_SCSI_RESPOND = 0,
	VMEDIA_SCSI_DISCONNECT = 1,
	VMEDIA_SCSI_EJECTED = 2,
};

struct vmedia_block_device {
	void *ctx;
	uint64_t total_bytes;
	uint32_t block_size;
	bool is_cdrom;
	bool readonly;
	bool media_changed;
	uint64_t bytes_read;
	uint64_t bytes_written;
	int (*read_at)(void *ctx, uint64_t offset, uint8_t *buf, size_t len);
	int (*write_at)(void *ctx, uint64_t offset, const uint8_t *buf, size_t len);
};

uint8_t iusb_compute_header_checksum(const uint8_t header[IUSB_HEADER_SIZE]);
void iusb_finalize_header(uint8_t *packet, uint32_t data_pkt_len, uint8_t direction, uint8_t instance);

void iusb_build_local_auth(uint8_t out[IUSB_AUTH_PACKET_SIZE]);
int iusb_parse_auth_ack(const uint8_t *packet, size_t packet_len,
	uint8_t *out_status, uint8_t *out_instance);

enum vmedia_scsi_action vmedia_handle_scsi_packet(struct vmedia_block_device *dev,
	uint8_t instance, const uint8_t *req, size_t req_len,
	uint8_t *resp, size_t resp_cap, size_t *resp_len);

#endif
