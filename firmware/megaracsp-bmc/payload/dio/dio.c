/*
 * dio - I2C SMBus byte tool for the IMB760 Digital I/O PCA9554PW.
 *
 * Freestanding static ARM EABI executable, no libc. Talks to the PCA9554 on
 * the shared PCH SMBus (BMC i2c-0, 7-bit address 0x22).
 *
 *   dio r <bus> <addr> [reg]        read one byte register
 *   dio w <bus> <addr> <reg> <val>  write one byte register
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

typedef union { u8 byte; u16 word; u8 block[34]; } smbus_data;
typedef struct { u8 read_write; u8 command; u32 size; smbus_data *data; } smbus_ioctl_data;

_Static_assert(sizeof(smbus_ioctl_data) == 12, "unexpected ARM32 i2c_smbus_ioctl_data ABI");

#define SYS_open 5
#define SYS_close 6
#define SYS_write 4
#define SYS_ioctl 54
#define O_RDWR 2
#define I2C_SLAVE 0x0703
#define I2C_SMBUS 0x0720
#define I2C_SMBUS_READ 1
#define I2C_SMBUS_WRITE 0
#define I2C_SMBUS_BYTE_DATA 2

static long sc(long n, long a, long b, long c)
{
	register long r0 __asm__("r0") = a;
	register long r1 __asm__("r1") = b;
	register long r2 __asm__("r2") = c;
	register long r7 __asm__("r7") = n;
	__asm__ volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return r0;
}

static void put(const char *s)
{
	long n = 0;
	while (s[n]) n++;
	sc(SYS_write, 1, (long)s, n);
}

static void puthex(u32 v)
{
	char b[11];
	int i;
	b[0] = '0'; b[1] = 'x';
	for (i = 0; i < 8; i++) {
		u32 d = (v >> (28 - 4 * i)) & 0xfU;
		b[2 + i] = (char)(d < 10U ? '0' + d : 'a' + d - 10U);
	}
	b[10] = 0;
	put(b);
}

static int parse_hex(const char *s, u32 *out)
{
	u32 v = 0;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
	if (!*s) return -1;
	for (; *s; s++) {
		char c = *s;
		u32 d;
		if (c >= '0' && c <= '9') d = (u32)(c - '0');
		else if (c >= 'a' && c <= 'f') d = (u32)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') d = (u32)(c - 'A' + 10);
		else return -1;
		if (v > 0x0fffffffU) return -1;
		v = (v << 4) | d;
	}
	*out = v;
	return 0;
}

int main(int argc, char **argv)
{
	smbus_ioctl_data a;
	smbus_data d;
	u32 addr, reg = 0, val = 0;
	int fd;
	int is_read;
	if (argc < 4 || (argv[1][0] != 'r' && argv[1][0] != 'w') || argv[1][1] != '\0') {
		put("dio r <bus> <addr> [reg] | dio w <bus> <addr> <reg> <val>\n");
		return 1;
	}
	is_read = argv[1][0] == 'r';
	if (parse_hex(argv[3], &addr) < 0 || addr > 0x7fU) {
		put("bad addr\n");
		return 1;
	}
	if (is_read) {
		if (argc > 5 || (argc == 5 && (parse_hex(argv[4], &reg) < 0 || reg > 0xffU))) {
			put("bad reg\n");
			return 1;
		}
	} else {
		if (argc != 6 || parse_hex(argv[4], &reg) < 0 || reg > 0xffU ||
		    parse_hex(argv[5], &val) < 0 || val > 0xffU) {
			put("dio w <bus> <addr> <reg> <val>\n");
			return 1;
		}
	}

	fd = sc(SYS_open, (long)argv[2], O_RDWR, 0);
	if (fd < 0) { put("open fail\n"); return 1; }
	if (sc(SYS_ioctl, fd, I2C_SLAVE, (long)addr) < 0) {
		sc(SYS_close, fd, 0, 0);
		put("slave fail\n");
		return 1;
	}
	if (is_read) {
		d.byte = 0;
		a.read_write = I2C_SMBUS_READ;
		a.command = (u8)reg;
		a.size = I2C_SMBUS_BYTE_DATA;
		a.data = &d;
		if (sc(SYS_ioctl, fd, I2C_SMBUS, (long)&a) < 0) {
			sc(SYS_close, fd, 0, 0);
			put("read fail\n");
			return 1;
		}
		puthex(d.byte);
		put("\n");
	} else {
		a.read_write = I2C_SMBUS_WRITE;
		a.command = (u8)reg;
		a.size = I2C_SMBUS_BYTE_DATA;
		d.byte = (u8)val;
		a.data = &d;
		if (sc(SYS_ioctl, fd, I2C_SMBUS, (long)&a) < 0) {
			sc(SYS_close, fd, 0, 0);
			put("write fail\n");
			return 1;
		}
		put("ok\n");
	}
	sc(SYS_close, fd, 0, 0);
	return 0;
}

__attribute__((naked)) void _start(void)
{
	__asm__ volatile(
		"ldr r0, [sp]\n"
		"add r1, sp, #4\n"
		"bl main\n"
		"mov r7, #1\n"
		"svc 0\n");
}
