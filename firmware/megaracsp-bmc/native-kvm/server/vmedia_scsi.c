#define _GNU_SOURCE
#include "vmedia_scsi.h"
#include "util.h"

#include <string.h>

static uint32_t read_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFFU);
	p[1] = (uint8_t)((v >> 8) & 0xFFU);
	p[2] = (uint8_t)((v >> 16) & 0xFFU);
	p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

uint8_t iusb_compute_header_checksum(const uint8_t header[IUSB_HEADER_SIZE])
{
	uint8_t sum = 0;
	for (size_t i = 0; i < IUSB_HEADER_SIZE; ++i) {
		if (i == 11U)
			continue;
		sum = (uint8_t)(sum + header[i]);
	}
	return (uint8_t)(0U - sum);
}

void iusb_finalize_header(uint8_t *packet, uint32_t data_pkt_len, uint8_t direction, uint8_t instance)
{
	put_le32(packet + 12, data_pkt_len);
	packet[19] = direction;
	packet[23] = instance;
	packet[11] = iusb_compute_header_checksum(packet);
}

void iusb_build_local_auth(uint8_t out[IUSB_AUTH_PACKET_SIZE])
{
	memset(out, 0, IUSB_AUTH_PACKET_SIZE);
	memcpy(out, IUSB_SIGNATURE, 8);
	put_le32(out + 12, IUSB_AUTH_PACKET_SIZE - IUSB_HEADER_SIZE);
	out[22] = 0x80U;
	out[23] = 0U;
	out[41] = IUSB_CMD_LOCAL_AUTH;
	out[11] = iusb_compute_header_checksum(out);
}

int iusb_parse_auth_ack(const uint8_t *packet, size_t packet_len,
	uint8_t *out_status, uint8_t *out_instance)
{
	uint32_t data_pkt_len;
	if (packet_len < 63U || memcmp(packet, IUSB_SIGNATURE, 8) != 0)
		return -1;
	data_pkt_len = read_le32(packet + 12);
	if (IUSB_HEADER_SIZE + (size_t)data_pkt_len > packet_len)
		return -1;
	if (packet[41] != IUSB_CMD_AUTH_ACK)
		return -1;
	if (out_status != NULL)
		*out_status = packet[62];
	if (out_instance != NULL)
		*out_instance = packet[23];
	return 0;
}

static void set_sense(uint8_t *resp, uint8_t overall, uint8_t key, uint8_t asc, uint8_t ascq)
{
	resp[53] = overall;
	resp[54] = key;
	resp[55] = asc;
	resp[56] = ascq;
}

static size_t build_cd_toc(uint32_t total_sectors, uint8_t cdb1, uint8_t start_track,
	uint16_t alloc_len, uint8_t *out)
{
	uint8_t toc[24];
	size_t len;
	size_t leadout_off;
	bool msf = (cdb1 & 0x02U) != 0;
	uint32_t leadout_lba = total_sectors;

	if (start_track > 1U && start_track != 0xAAU)
		return 0;

	memset(toc, 0, sizeof(toc));
	toc[2] = 1; /* first track */
	toc[3] = 1; /* last track */

	if (start_track <= 1U) {
		toc[5] = 0x14; /* data track */
		toc[6] = 1;    /* track 1 */
		if (msf)
			toc[10] = 2; /* 00:02:00 */
		leadout_off = 12;
		len = 20;
	} else {
		leadout_off = 4;
		len = 12;
	}

	toc[leadout_off + 1] = 0x16; /* lead-out ADR/Ctrl */
	toc[leadout_off + 2] = 0xAA; /* lead-out track */
	if (msf) {
		uint32_t frames = leadout_lba + 150U;
		toc[leadout_off + 5] = (uint8_t)(frames / (60U * 75U));
		toc[leadout_off + 6] = (uint8_t)((frames / 75U) % 60U);
		toc[leadout_off + 7] = (uint8_t)(frames % 75U);
	} else {
		kvm_put_be32(toc + leadout_off + 4, leadout_lba);
	}

	if ((size_t)alloc_len < len)
		len = alloc_len;
	if (len >= 2U) {
		toc[0] = (uint8_t)((len - 2U) >> 8);
		toc[1] = (uint8_t)((len - 2U) & 0xFFU);
	}
	memcpy(out, toc, len);
	return len;
}

static size_t build_hd_mode_sense10_page5(uint32_t total_sectors, uint32_t block_size,
	bool readonly, uint8_t *out)
{
	uint8_t heads = 255;
	uint8_t spt = 63;
	uint32_t cyls = total_sectors / ((uint32_t)heads * spt);
	if (cyls == 0)
		cyls = 1;
	if (cyls > 0xFFFFU)
		cyls = 0xFFFFU;

	memset(out, 0, 40);
	out[0] = 0;
	out[1] = 38; /* mode data length */
	out[2] = 0;  /* medium type */
	out[3] = readonly ? 0x80U : 0x00U;
	/* Flexible Disk Page (0x05) at offset 8 */
	out[8] = 0x05;
	out[9] = 0x1E;
	out[10] = 0xF0;
	out[11] = 0x00;
	out[12] = heads;
	out[13] = spt;
	kvm_put_be16(out + 14, (uint16_t)block_size);
	kvm_put_be16(out + 16, (uint16_t)cyls);
	return 40;
}

enum vmedia_scsi_action vmedia_handle_scsi_packet(struct vmedia_block_device *dev,
	uint8_t instance, const uint8_t *req, size_t req_len,
	uint8_t *resp, size_t resp_cap, size_t *resp_len)
{
	uint8_t opcode;
	uint32_t data_len = 0;
	uint64_t total_blocks;
	uint32_t block_size;
	enum vmedia_scsi_action action = VMEDIA_SCSI_RESPOND;

	*resp_len = 0;
	if (req_len < IUSB_SCSI_HDR_SIZE || resp_cap < IUSB_SCSI_HDR_SIZE + IUSB_MAX_DATA_LEN)
		return VMEDIA_SCSI_DISCONNECT;

	opcode = req[41];
	if (opcode == IUSB_CMD_DISCONNECT_1 || opcode == IUSB_CMD_DISCONNECT_2)
		return VMEDIA_SCSI_DISCONNECT;

	/* Heartbeat echo (62 bytes, DataPktLen = 30, cmd = 0xF3) */
	if (opcode == IUSB_CMD_HEARTBEAT) {
		size_t hb_len = req_len >= IUSB_HB_PACKET_SIZE ? IUSB_HB_PACKET_SIZE : IUSB_SCSI_HDR_SIZE;
		memset(resp, 0, hb_len);
		memcpy(resp, req, hb_len);
		iusb_finalize_header(resp, (uint32_t)(hb_len - IUSB_HEADER_SIZE), 0x80U, instance);
		*resp_len = hb_len;
		return VMEDIA_SCSI_RESPOND;
	}

	memcpy(resp, req, IUSB_SCSI_HDR_SIZE);
	set_sense(resp, 0, 0, 0, 0);
	if (!dev->is_cdrom)
		resp[22] = 0x80U;

	block_size = dev->block_size != 0 ? dev->block_size : (dev->is_cdrom ? 2048U : 512U);
	total_blocks = dev->total_bytes == 0 ? 0 : (dev->total_bytes + block_size - 1ULL) / block_size;

	if (dev->media_changed && (opcode == 0x00U || opcode == 0x25U || !dev->is_cdrom)) {
		dev->media_changed = false;
		/* UNIT ATTENTION: Not ready to ready change, medium may have changed */
		set_sense(resp, 1, 0x06, 0x28, 0x00);
		goto done;
	}

	switch (opcode) {
	case 0x00: /* TEST UNIT READY */
	case 0x04: /* FORMAT UNIT */
	case 0x1E: /* PREVENT ALLOW MEDIUM REMOVAL */
	case 0x35: /* SYNCHRONIZE CACHE(10) */
		break;

	case 0x1B: /* START STOP UNIT */
		if (req[45] == 0x02U) /* LoEj=1, Start=0 -> host ejected disc */
			action = VMEDIA_SCSI_EJECTED;
		break;

	case 0x1A: /* MODE SENSE(6) */
		if (!dev->is_cdrom) {
			resp[61] = 3; /* mode data length */
			resp[62] = 0; /* medium type */
			resp[63] = dev->readonly ? 0x80U : 0x00U;
			resp[64] = 0; /* block descriptor length */
			data_len = 4;
		} else {
			set_sense(resp, 1, 0x05, 0x20, 0x00);
		}
		break;

	case 0x5A: /* MODE SENSE(10) */
		if (!dev->is_cdrom && (req[43] & 0x3FU) == 0x05U) {
			uint32_t sectors32 = total_blocks > 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)total_blocks;
			data_len = (uint32_t)build_hd_mode_sense10_page5(
				sectors32, block_size, dev->readonly, resp + 61);
		} else if (!dev->is_cdrom) {
			memset(resp + 61, 0, 8);
			resp[62] = 6;
			resp[64] = dev->readonly ? 0x80U : 0x00U;
			data_len = 8;
		} else {
			set_sense(resp, 1, 0x05, 0x20, 0x00);
		}
		break;

	case 0x23: /* READ FORMAT CAPACITIES */
		if (!dev->is_cdrom) {
			uint32_t sectors32 = total_blocks > 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)total_blocks;
			memset(resp + 61, 0, 12);
			resp[64] = 8; /* capacity list length */
			kvm_put_be32(resp + 65, sectors32);
			kvm_put_be32(resp + 69, (2U << 24) | (block_size & 0x00FFFFFFU));
			data_len = 12;
		} else {
			set_sense(resp, 1, 0x05, 0x20, 0x00);
		}
		break;

	case 0x25: { /* READ CAPACITY(10) */
		uint32_t last_lba = 0;
		if (total_blocks == 0) {
			set_sense(resp, 1, 0x02, 0x3A, 0x00); /* medium not present */
			break;
		}
		last_lba = (total_blocks - 1ULL) > 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)(total_blocks - 1ULL);
		kvm_put_be32(resp + 61, last_lba);
		kvm_put_be32(resp + 65, block_size);
		data_len = 8;
		break;
	}

	case 0x43: { /* READ TOC (CD-ROM) */
		uint32_t sectors32 = total_blocks > 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)total_blocks;
		uint16_t alloc_len = kvm_read_be16(req + 48);
		if (!dev->is_cdrom) {
			set_sense(resp, 1, 0x05, 0x20, 0x00);
			break;
		}
		data_len = (uint32_t)build_cd_toc(sectors32, req[42], req[47], alloc_len, resp + 61);
		break;
	}

	case 0x28:   /* READ(10) */
	case 0xA8: { /* READ(12) */
		uint32_t lba = kvm_read_be32(req + 43);
		uint32_t count = opcode == 0x28U ? (uint32_t)kvm_read_be16(req + 48) : kvm_read_be32(req + 47);
		uint64_t byte_offset;
		uint64_t byte_len;

		if (count == 0)
			break;
		byte_len = (uint64_t)count * block_size;
		if (byte_len > IUSB_MAX_DATA_LEN) {
			set_sense(resp, 1, 0x05, 0x26, 0x00); /* invalid field in parameter list */
			break;
		}
		if ((uint64_t)lba >= total_blocks || (uint64_t)count > total_blocks - (uint64_t)lba) {
			set_sense(resp, 1, 0x05, 0x21, 0x00); /* LBA out of range */
			break;
		}
		byte_offset = (uint64_t)lba * block_size;
		if (dev->read_at == NULL || dev->read_at(dev->ctx, byte_offset, resp + 61, (size_t)byte_len) < 0) {
			set_sense(resp, 1, 0x03, 0x11, 0x00); /* unrecovered read error */
			break;
		}
		dev->bytes_read += byte_len;
		data_len = (uint32_t)byte_len;
		break;
	}

	case 0x2A:   /* WRITE(10) */
	case 0xAA: { /* WRITE(12) */
		uint32_t lba = kvm_read_be32(req + 43);
		uint32_t count = opcode == 0x2AU ? (uint32_t)kvm_read_be16(req + 48) : kvm_read_be32(req + 47);
		uint64_t byte_offset;
		uint64_t byte_len;

		if (dev->is_cdrom || dev->readonly || dev->write_at == NULL) {
			set_sense(resp, 1, 0x07, 0x27, 0x00); /* write protected */
			break;
		}
		if (count == 0)
			break;
		byte_len = (uint64_t)count * block_size;
		if (byte_len > IUSB_MAX_DATA_LEN || req_len < IUSB_SCSI_HDR_SIZE + (size_t)byte_len) {
			set_sense(resp, 1, 0x05, 0x26, 0x00);
			break;
		}
		if ((uint64_t)lba >= total_blocks || (uint64_t)count > total_blocks - (uint64_t)lba) {
			set_sense(resp, 1, 0x05, 0x21, 0x00);
			break;
		}
		byte_offset = (uint64_t)lba * block_size;
		if (dev->write_at(dev->ctx, byte_offset, req + 61, (size_t)byte_len) < 0) {
			set_sense(resp, 1, 0x03, 0x0C, 0x00); /* write error */
			break;
		}
		dev->bytes_written += byte_len;
		break;
	}

	default:
		/* ILLEGAL REQUEST: Invalid command operation code */
		set_sense(resp, 1, 0x05, 0x20, 0x00);
		break;
	}

done:
	put_le32(resp + 57, data_len);
	iusb_finalize_header(resp, (IUSB_SCSI_HDR_SIZE - IUSB_HEADER_SIZE) + data_len, 0x80U, instance);
	*resp_len = IUSB_SCSI_HDR_SIZE + (size_t)data_len;
	return action;
}
