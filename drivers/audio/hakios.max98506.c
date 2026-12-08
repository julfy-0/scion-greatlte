/*
 * Galaxy Note8 (greatlte, Exynos 8895) speaker amplifier: Maxim MAX98506 at I2C 0x31 on hsi2c_11@104A0000
 * (USI03 of PERIC0, gpd3-0 SDA / gpd3-1 SCL), fed over I2S (48 kHz, 2 x 16-bit, slave) by ABOX UAIF4.
 *
 * Boot-args:
 *   max98506=N        1 look (bus + REV_ID 0xFF), 2 configure slave I2S 48 kHz 16-bit (muted), 3 register with ABOX
 *   max98506_gain=G   speaker gain register [4:0], 0..0x14 (default 0x10; stock DTS maxim,spk-gain = 0x14)
 *   max98506_boost=B  boost voltage bits [7:4] of 0x37 (default 0xF0 = 6.5V; 0x00 = 8.5V)
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_abox.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.max98506.h>
#include <sys/systm.h>

#include "hakios.drivers.h"

extern kern_return_t thread_terminate(thread_t thread);
extern void loader_log_line(const char *line);
extern void hakios_keep(const char *format, ...) __printflike(1, 2);

static int say(const char *format, ...) __printflike(1, 2);
static char max_diag[1400];
static size_t max_diag_len;

static int
say(const char *format, ...)
{
	char line[300];
	va_list list;
	int n;

	va_start(list, format);
	n = vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (n > 0) {
		size_t add = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
		if (max_diag_len + add < sizeof(max_diag)) {
			memcpy(max_diag + max_diag_len, line, add);
			max_diag_len += add;
			max_diag[max_diag_len] = 0;
		}
	}
	loader_log_line(line);
	return printf("%s", line);
}

#define AMP_ADDR                0x31

#define REG_LIVE_STATUS0        0x02
#define REG_LIVE_STATUS1        0x03
#define REG_LIVE_STATUS2        0x04
#define REG_DAI_CLK_MODE1       0x1A
#define REG_DAI_CLK_MODE2       0x1B
#define REG_FORMAT              0x20
#define REG_TDM_SLOT            0x21
#define REG_DOUT_HIZ1           0x27
#define REG_DOUT_HIZ2           0x28
#define REG_DOUT_HIZ3           0x29
#define REG_DOUT_HIZ4           0x2A
#define REG_FILTERS             0x2C
#define REG_GAIN                0x2D
#define REG_GAIN_RAMPING        0x2E
#define REG_SPK_AMP             0x2F
#define REG_ALC_CONFIG          0x34
#define REG_BOOST_CONV          0x35
#define REG_BLOCK_ENABLE        0x36
#define REG_CONFIGURATION       0x37
#define REG_GLOBAL_ENABLE       0x38
#define REG_BOOST_LIMITER       0x3A
#define REG_REV_ID              0xFF

#define TRIES                   3
#define RAMP_US                 16000u

static struct hakios_hsi2c bus = {
	.name = "max98506",
	.regs_pa = 0x104A0000,                  /* hsi2c_11@104A0000: USI03 of PERIC0 */
	.usi_mode_pa = 0x1042100C,              /* usi_3@1042100C ("hsi2c0_hsi2c1") */
	.usi_mode = 3,
	.cmu_pa = 0x10400000, .cmu_size = 0x4000,       /* CMU_PERIC0 */
	.gates = { 0x2058, 0x205C }, .ngates = 2,       /* USI03 PCLK + SCLK */
	.qch = 0x302C,                          /* QCH_CON_USI03_QCH */
	.div = 0,
	.mux = 0x01A0,                          /* MUX_CLKCMU_PERIC0_USI03_USER (0: 26 MHz OSCCLK) */
	.pins_pa = 0x104D0060,                  /* PERIC0 GPIO, bank gpd3: pins 0 (SDA) & 1 (SCL) */
	.pins_mask = 0xffu, .pins_want = 0x22u,
	.ipclk_mhz = 26, .bus_hz = 400000,
};

static LCK_GRP_DECLARE(max98506_lock_group, "max98506");
static LCK_MTX_DECLARE(bus_lock, &max98506_lock_group);
static LCK_MTX_DECLARE(amp_lock, &max98506_lock_group);

static uint8_t rev_id;
static uint8_t spk_gain = 0x14;
static uint8_t spk_boost = 0x00;        /* 8.5 V probe default */
static bool playing;
static bool configured;

static uint64_t
deadline_us(uint64_t us)
{
	uint64_t interval;

	nanoseconds_to_absolutetime(us * NSEC_PER_USEC, &interval);
	return mach_absolute_time() + interval;
}

static uint32_t
raw_read(uint8_t reg, uint8_t *val)
{
	uint32_t err = 1;

	for (int i = 0; i < TRIES && err != 0; i++) {
		lck_mtx_lock(&bus_lock);
		err = hakios_hsi2c_message(&bus, AMP_ADDR, false, &reg, 1, false);
		if (err == 0) {
			err = hakios_hsi2c_message(&bus, AMP_ADDR, true, val, 1, true);
		}
		lck_mtx_unlock(&bus_lock);
	}
	return err;
}

static uint32_t
raw_write(uint8_t reg, uint8_t val)
{
	uint32_t err = 1;
	uint8_t buf[2] = { reg, val };

	for (int i = 0; i < TRIES && err != 0; i++) {
		lck_mtx_lock(&bus_lock);
		err = hakios_hsi2c_message(&bus, AMP_ADDR, false, buf, 2, true);
		lck_mtx_unlock(&bus_lock);
	}
	return err;
}

static bool
set_reg_mask(uint8_t reg, uint8_t val, uint8_t mask)
{
	uint8_t rb = 0;

	if (raw_write(reg, val) != 0 || raw_read(reg, &rb) != 0 || (rb & mask) != (val & mask)) {
		say("max98506: reg %#02x: wrote %#02x, read %#02x (mask %#02x)\n", reg, val, rb, mask);
		return false;
	}
	if (rb != val) {
		say("max98506: reg %#02x: wrote %#02x, read %#02x (ok)\n", reg, val, rb);
	}
	return true;
}

static bool
set_reg(uint8_t reg, uint8_t val)
{
	return set_reg_mask(reg, val, 0xFF);
}

static bool
configure_amp(void)
{
	/* Match Exynos 8895 ABOX UAIF4 master: 48 kHz, 2 x 16-bit I2S (32 BCLKs/frame), mono summed speaker */
	uint8_t zcd = (rev_id != 0x80) ? 0x01 : 0x00;

	if (!set_reg_mask(REG_GLOBAL_ENABLE, 0x00, 0x80)) return false;
	if (!set_reg_mask(REG_DAI_CLK_MODE1, 0x46, 0x40)) return false; /* BCLK source (bit 6); MDLL bits read 0 in BCLK mode on rev 0x80 */
	if (!set_reg(REG_DAI_CLK_MODE2, 0x80)) return false; /* SR=8 (48kHz), slave (bit 3=0), BSEL=32 (0) */
	if (!set_reg(REG_FORMAT, 0x42)) return false;        /* 16-bit (1<<6) | I2S 1-BCLK delay (1<<1) */
	if (!set_reg(0x1F, 0x00)) return false;             /* Note8 DTS maxim,registers-of-amp */
	if (!set_reg(REG_TDM_SLOT, 0xC0)) return false;     /* Note8 DTS: 0xC0 */
	if (!set_reg(REG_DOUT_HIZ1, 0xFF)) return false;
	if (!set_reg(REG_DOUT_HIZ2, 0xFF)) return false;
	if (!set_reg(REG_DOUT_HIZ3, 0xFF)) return false;
	if (!set_reg(REG_DOUT_HIZ4, 0xF0)) return false;
	if (!set_reg(REG_FILTERS, 0xD9)) return false;
	if (!set_reg_mask(REG_GAIN, (uint8_t)(0x60 | (spk_gain & 0x1F)), 0x7F)) return false; /* DIV2_SUMMED_DAI + gain */
	if (!set_reg_mask(REG_GAIN_RAMPING, (uint8_t)(0x02 | zcd), 0x03)) return false;
	if (!set_reg_mask(REG_SPK_AMP, 0x00, 0x03)) return false;
	if (!set_reg(REG_ALC_CONFIG, 0x12)) return false;
	(void)raw_write(0x0E, 0xFF); (void)raw_write(0x0F, 0xFF); (void)raw_write(0x10, 0xFF);
	if (!set_reg(REG_BOOST_CONV, 0x01)) return false; /* BST_SKIP_MODE=1 reset default */
	if (!set_reg_mask(REG_BLOCK_ENABLE, 0x90, 0xF0)) return false; /* BST_EN | SPK_EN (Linux max98506.c) */
	if (!set_reg(REG_CONFIGURATION, spk_boost)) return false;
	if (!set_reg(REG_BOOST_LIMITER, 0xF8)) return false;
	return true;
}

static int
amp_start(uint32_t rate, uint32_t slot_bits, uint32_t channels)
{
	int err = 0;

	if (rate != 48000 || slot_bits != 16 || channels != 2) {
		say("max98506: unsupported format %u Hz %u-bit %u ch\n", rate, slot_bits, channels);
		return EINVAL;
	}
	lck_mtx_lock(&amp_lock);
	if (!configured && !(configured = configure_amp())) {
		err = EIO;
	} else if (raw_write(REG_GLOBAL_ENABLE, 0x80) != 0) {
		err = EIO;
	} else {
		playing = true;
	}
	lck_mtx_unlock(&amp_lock);
	return err;
}

static void
amp_stop(void)
{
	lck_mtx_lock(&amp_lock);
	if (playing) {
		int err = EIO;
		for (int attempt = 0; attempt < 3; attempt++) {
			err = raw_write(REG_GLOBAL_ENABLE, 0x00);
			if (err == 0) {
				break;
			}
		}
		if (err != 0) {
			say("max98506: amp_stop REG_GLOBAL_ENABLE write failed (%d)\n", err);
		}
		for (uint64_t dl = deadline_us(RAMP_US); mach_absolute_time() < dl;) {
		}
		playing = false;
	}
	lck_mtx_unlock(&amp_lock);
}

static void
amp_status(const char *when)
{
	static const uint8_t regs[] = { 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A,
	                                0x1A, 0x1B, 0x20, 0x21, 0x24, 0x26, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x34, 0x35, 0x36, 0x37, 0x38, 0x3A };
	char line[220];
	size_t off = 0;

	for (unsigned i = 0; i < sizeof(regs); i++) {
		uint8_t v = 0;
		if (raw_read(regs[i], &v) == 0) {
			off += (size_t)snprintf(line + off, sizeof(line) - off, " %02x:%02x", regs[i], v);
		} else {
			off += (size_t)snprintf(line + off, sizeof(line) - off, " %02x:??", regs[i]);
		}
	}
	say("max98506: %s:%s\n", when, line);
}

void
hakios_max98506_quiesce(void)
{
	uint8_t buf[2] = { REG_GLOBAL_ENABLE, 0x00 };

	if (max_diag_len > 0) {
		loader_log_line("\n--- max98506 boot diag ---\n");
		loader_log_line(max_diag);
		loader_log_line("--- end max98506 diag ---\n");
	}
	if (!playing) {
		return;
	}
	hakios_hsi2c_reset(&bus);
	(void)hakios_hsi2c_message(&bus, AMP_ADDR, false, buf, 2, true);
	for (uint64_t dl = deadline_us(RAMP_US); mach_absolute_time() < dl;) {
	}
	playing = false;
	loader_log_line("max98506: quiesced at exit\n");
}

const char *hakios_max98506_diag(void);
const char *
hakios_max98506_diag(void)
{
	return max_diag;
}

static const struct hakios_abox_amp amp_hook = {
	.name = "max98506", .start = amp_start, .stop = amp_stop, .status = amp_status,
};

static void
amp_thread(void *arg, __unused wait_result_t result)
{
	uint32_t steps = (uint32_t)(uintptr_t)arg;

	say("max98506: 1: mapping hsi2c_11@104A0000 (USI03, gpd3-0/1)\n");
	if (!hakios_hsi2c_map(&bus, say)) {
		hakios_keep("max98506: map failed");
		goto out;
	}
	lck_mtx_lock(&bus_lock);
	hakios_hsi2c_power(&bus);
	hakios_hsi2c_reset(&bus);
	lck_mtx_unlock(&bus_lock);

	{
		uint32_t err = raw_read(REG_REV_ID, &rev_id);
		if (err != 0 || rev_id == 0 || rev_id == 0xFF) {
			say("max98506: 1: no response at 0x31 (err=%#x last=%#x rev=%#x)\n",
			    err, bus.last_error, rev_id);
			hakios_keep("max98506: probe failed err=%#x last=%#x rev=%#x", err, bus.last_error, rev_id);
			goto out;
		}
	}
	say("max98506: 1: MAX98506 rev=%#02x at 0x31\n", rev_id);
	hakios_keep("max98506: rev=%#02x at 0x31", rev_id);
	if (steps < 2) {
		goto out;
	}

	lck_mtx_lock(&amp_lock);
	configured = configure_amp();
	lck_mtx_unlock(&amp_lock);
	say("max98506: 2: configured slave 48kHz 16-bit I2S: %s\n", configured ? "ok" : "FAILED");
	hakios_keep("max98506: cfg=%d", configured);
	if (!configured || steps < 3) {
		goto out;
	}

	say("max98506: 3: registered with ABOX UAIF4 (gain=%#02x boost=%#02x)\n", spk_gain, spk_boost);
	hakios_keep("max98506: registered UAIF4 gain=%#02x boost=%#02x", spk_gain, spk_boost);
	hakios_abox_set_amp(&amp_hook);
out:
	thread_terminate(current_thread());
}

static bool
is_greatlte_dt(void)
{
	DTEntry node;
	void const *prop;
	unsigned int size;

	if (SecureDTLookupEntry(NULL, "/arm-io", &node) == kSuccess &&
	    SecureDTGetProperty(node, "device_type", &prop, &size) == kSuccess && size > 0) {
		return strncmp(prop, "greatlte", size) == 0;
	}
	return false;
}

void
hakios_max98506_init(void)
{
	uint32_t steps = 0, v = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("max98506", &steps, sizeof(steps)) || steps == 0) {
		return;
	}
	if (!is_greatlte_dt()) {
		return;
	}
	if (PE_parse_boot_argn("max98506_gain", &v, sizeof(v)) && v <= 0x14) {
		spk_gain = (uint8_t)v;
	}
	if (PE_parse_boot_argn("max98506_boost", &v, sizeof(v)) && v <= 0xFF) {
		spk_boost = (uint8_t)(v & 0xF0);
	}
	if (kernel_thread_start(amp_thread, (void *)(uintptr_t)(steps > 3 ? 3 : steps), &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
