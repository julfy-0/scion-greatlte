/*
 * An Exynos HSI2C -- the I2C master of a USI block of the Exynos 9810 -- as the Galaxy S9's drivers use it: the
 * touch screen (hakios.s6sy761.c, USI03 of PERIC0) and the battery's fuel gauge and charger (hakios.max77705.c,
 * USI03 of CMGP). sys/hakios.exynos_hsi2c.h says how a driver describes its bus.
 *
 * What it takes before the first transfer, none of which the UEFI does: the block's clock gates forced on and its
 * Q-channel enabled (in its CMU), the USI block made an I2C (its mode word: 4), its two pins set to function 2.
 * Then the controller: reset, its USI_CON cleared (its reset value holds the block in reset), its timing for the bus
 * speed from its input clock, master, auto mode. A message is then: the FIFO's triggers, master with the receive or
 * transmit channel on, the target's address, the length (and read, and STOP) in AUTO_CONF and RUN set; the bytes
 * pushed into or pulled out of the FIFO as there is room or data; done when INT_STAT says so (and the transmit FIFO is
 * empty) or the bytes are all in; abort, no acknowledgement, no device and time-out (INT_STAT 8-11) reset the bus.
 *   CTL 0x00, FIFO_CTL 0x04, TRAILING 0x08, INT_EN 0x20, INT_STAT 0x24, FIFO_STAT 0x30, TX 0x34, RX 0x38, CONF 0x40,
 *   AUTO_CONF 0x44, TIMEOUT 0x48, TRANS_STATUS 0x50, TIMING_FS1-3 0x60-0x68, ADDR 0x70, USI_CON 0xC4
 * Sources: Linux's drivers/i2c/busses/i2c-exynos5.c and drivers/soc/samsung/usi_v2.c of the S9's kernel, and the
 * Exynos 9810's CMU tables (GPL: read for these facts, not copied); the WoA port's HSI2C driver for the S9+
 * (github.com/ntdevlabs/exynos9810-woa), which does the same and runs on the hardware.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <sys/hakios.exynos_hsi2c.h>

/* A controller can be described by two drivers (the Note8's S2MPB02 is both the camera's PMIC and the
 * flashlight). They use separate bus structs and virtual mappings of the same registers, so the transfers
 * and the controller's setup must be serialised on one lock. lck_mtx is recursive, so a driver that holds
 * it and calls reset() (which also locks) is fine. */
static LCK_GRP_DECLARE(hsi2c_share_grp, "hakios-hsi2c");
static LCK_MTX_DECLARE(hsi2c_share_lock, &hsi2c_share_grp);

void *
hakios_hsi2c_shared_lock(void)
{
	return &hsi2c_share_lock;
}

static inline void
bus_lock(struct hakios_hsi2c *bus)
{
	if (bus->lock != NULL) {
		lck_mtx_lock((lck_mtx_t *)bus->lock);
	}
}

static inline void
bus_unlock(struct hakios_hsi2c *bus)
{
	if (bus->lock != NULL) {
		lck_mtx_unlock((lck_mtx_t *)bus->lock);
	}
}

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void delay(int usec);

#define CTL                     0x00
#define  CTL_CS_ENB             (1u << 0)
#define  CTL_MASTER             (1u << 3)
#define  CTL_RXCHON             (1u << 6)
#define  CTL_TXCHON             (1u << 7)
#define  CTL_SW_RST             (1u << 31)
#define FIFO_CTL                0x04
#define TRAILING                0x08
#define INT_EN                  0x20
#define INT_STAT                0x24
#define  INT_DONE               (1u << 7)
#define  INT_ERRORS             (0xfu << 8)
#define FIFO_STAT               0x30
#define  TX_FULL                (1u << 7)
#define  TX_EMPTY               (1u << 8)
#define  RX_EMPTY               (1u << 24)
#define TX_DATA                 0x34
#define RX_DATA                 0x38
#define CONF                    0x40
#define  CONF_AUTO              (1u << 31)
#define AUTO_CONF               0x44
#define  AUTO_READ              (1u << 16)
#define  AUTO_STOP              (1u << 17)
#define  AUTO_RUN               (1u << 31)
#define TIMEOUT                 0x48
#define TRANS_STATUS            0x50
#define  MASTER_BUSY            (1u << 17)
#define TIMING_FS1              0x60
#define TIMING_FS2              0x64
#define TIMING_FS3              0x68
#define TIMING_SLA              0x6C
#define ADDR                    0x70
#define USI_CON                 0xC4

#define CMU_GATE_MANUAL         (1u << 20)
#define CMU_GATE_ON             (1u << 21)
#define USI_MODE_I2C            0x4

/* a moment `us` microseconds from now, by the clock: a loop bounded by it spins, where delay() would sleep a tick */
static uint64_t
deadline_us(uint64_t us)
{
	uint64_t interval;

	nanoseconds_to_absolutetime(us * NSEC_PER_USEC, &interval);
	return mach_absolute_time() + interval;
}

static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}

/* a register of its own page, wherever in it */
static vm_offset_t
map_word(uint64_t pa)
{
	vm_offset_t page = ml_io_map(pa & ~0xfffULL, 0x1000);

	return page ? page + (pa & 0xfff) : 0;
}

bool
hakios_hsi2c_map(struct hakios_hsi2c *bus, int (*say)(const char *, ...))
{
	bus->regs = ml_io_map(bus->regs_pa, 0x1000);
	bus->usi = bus->usi_mode_pa ? map_word(bus->usi_mode_pa) : 0;
	bus->cmu = bus->cmu_pa ? ml_io_map(bus->cmu_pa, bus->cmu_size) : 0;
	bus->pins = bus->pins_pa ? map_word(bus->pins_pa) : 0;
	if (!bus->regs || (bus->usi_mode_pa && !bus->usi) || (bus->cmu_pa && !bus->cmu) || (bus->pins_pa && !bus->pins)) {
		say("%s: a block of the bus could not be mapped\n", bus->name);
		return false;
	}
	if (bus->cmu) {
		uint32_t div = bus->div ? rd(bus->cmu, bus->div) : 0;

		say("%s: USI mode %x (4 is I2C), CMU mux %x, divider %x (400 MHz / %u = %u MHz if the mux takes the 400 MHz "
		    "branch; assumed %u), gates %x %x %x %x, Q-channel %x\n", bus->name,
		    bus->usi ? *(volatile uint32_t *)bus->usi : 0,
		    bus->mux ? rd(bus->cmu, bus->mux) : 0, div, (div & 0xf) + 1, 400 / ((div & 0xf) + 1), bus->ipclk_mhz,
		    bus->ngates > 0 ? rd(bus->cmu, bus->gates[0]) : 0, bus->ngates > 1 ? rd(bus->cmu, bus->gates[1]) : 0,
		    bus->ngates > 2 ? rd(bus->cmu, bus->gates[2]) : 0, bus->ngates > 3 ? rd(bus->cmu, bus->gates[3]) : 0,
		    bus->qch ? rd(bus->cmu, bus->qch) : 0);
	}
	if (bus->pins) {
		say("%s: the pins' CON %x (function 2 is I2C)\n", bus->name, *(volatile uint32_t *)bus->pins);
	}
	return true;
}

void
hakios_hsi2c_power(struct hakios_hsi2c *bus)
{
	bus_lock(bus);
	for (uint32_t i = 0; bus->cmu && i < bus->ngates; i++) {
		wr(bus->cmu, bus->gates[i], rd(bus->cmu, bus->gates[i]) | CMU_GATE_MANUAL | CMU_GATE_ON);
	}
	if (bus->cmu && bus->qch) {
		wr(bus->cmu, bus->qch, rd(bus->cmu, bus->qch) | 3);
	}
	if (bus->usi_mode) {
		if (bus->cmu && bus->mux && bus->ipclk_mhz == 26) {
			wr(bus->cmu, bus->mux, rd(bus->cmu, bus->mux) & ~(1u << 4));
		}
		if (bus->usi) {
			*(volatile uint32_t *)bus->usi = (*(volatile uint32_t *)bus->usi & ~0xfu) | bus->usi_mode;
		}
	} else if (bus->usi) {
		*(volatile uint32_t *)bus->usi = USI_MODE_I2C;
	}
	if (bus->pins) {
		static volatile uint32_t hsi2c_pin_lock;
		while (__atomic_test_and_set(&hsi2c_pin_lock, __ATOMIC_ACQUIRE)) {
		}
		uint32_t con = *(volatile uint32_t *)bus->pins;

		if ((con & bus->pins_mask) != bus->pins_want) {
			*(volatile uint32_t *)bus->pins = (con & ~bus->pins_mask) | bus->pins_want;
		}
		/* no pull on the two pins (PUD at +8, the same 4-bit fields as CON): the device tree's pin-pud = <0> */
		*(volatile uint32_t *)(bus->pins + 8) &= ~bus->pins_mask;
		__atomic_clear(&hsi2c_pin_lock, __ATOMIC_RELEASE);
	}
	bus_unlock(bus);
}

/*
 * The bus speed from the input clock, the way both other drivers work it out: the divider for 15 clocks of the input
 * per bit, then the high time and the start's hold as masks of n bits (n at most 7).
 */
static void
bus_timing(struct hakios_hsi2c *bus)
{
	if (bus->usi_mode) {
		vm_offset_t r = bus->regs;
		uint32_t clkin = bus->ipclk_mhz * 1000000u;
		uint32_t ftl = (rd(r, CONF) >> 16) & 7;
		uint32_t temp = clkin / bus->bus_hz - (ftl + 3) * 2;
		uint32_t div = temp / 512;
		uint32_t cyc = (temp + ((ftl + 3) % (div + 1)) * 2) / (div + 1) - 2;
		uint32_t l = cyc * 64 / 100, h = cyc - l;

		wr(r, TIMING_FS1, l << 24 | l << 16 | l << 8);
		wr(r, TIMING_FS2, (0xFu << 16) | (l / 2) << 24 | l << 8 | h);
		wr(r, TIMING_FS3, div << 16 | cyc);
		wr(r, TIMING_SLA, l / 2);
		return;
	}
	uint32_t div = bus->ipclk_mhz * 1000000 / (bus->bus_hz * 15);
	uint32_t n = (9 * bus->ipclk_mhz) / ((div + 1) * 10);

	if (n > 7) {
		n = 7;
	}
	uint32_t scl_h = (0xFFFFFFFFu >> n << n) & 0xff;
	uint32_t m = n ? n - 1 : 0;
	uint32_t start_hd = (0xFFFFFFFFu >> m << m) & 0xff;

	wr(bus->regs, TIMING_FS3, (rd(bus->regs, TIMING_FS3) & ~(0xffu << 16)) | (div & 0xff) << 16);
	wr(bus->regs, TIMING_FS2, (rd(bus->regs, TIMING_FS2) & ~0xffu) | scl_h);
	wr(bus->regs, TIMING_FS1, (rd(bus->regs, TIMING_FS1) & ~(0xffu << 16)) | start_hd << 16);
}

void
hakios_hsi2c_reset(struct hakios_hsi2c *bus)
{
	vm_offset_t r = bus->regs;
	uint32_t ctl_master = bus->usi_mode ? (CTL_CS_ENB | CTL_MASTER) : CTL_MASTER;

	bus_lock(bus);
	if (!bus->usi_mode && bus->usi) {
		wr(r, USI_CON, 0);
	}
	wr(r, INT_STAT, rd(r, INT_STAT));
	wr(r, CTL, rd(r, CTL) | CTL_SW_RST);
	delay(10);
	wr(r, CTL, rd(r, CTL) & ~CTL_SW_RST);
	bus_timing(bus);
	wr(r, CTL, ctl_master);
	wr(r, TRAILING, bus->usi_mode ? 0xf : 0xffffff);
	wr(r, TIMEOUT, rd(r, TIMEOUT) & ~(1u << 31));
	wr(r, CONF, rd(r, CONF) | CONF_AUTO);
	bus_unlock(bus);
}

uint32_t
hakios_hsi2c_message(struct hakios_hsi2c *bus, uint8_t addr, bool reading, uint8_t *buf, uint32_t len, bool stop)
{
	vm_offset_t r = bus->regs;
	uint32_t trigger = len < 8 ? len : 8, done = 0, status = 0;
	uint32_t ctl_master = bus->usi_mode ? (CTL_CS_ENB | CTL_MASTER) : CTL_MASTER;
	uint64_t deadline;
	bool late = false;

	bus_lock(bus);
	bus->transfers++;
	if (bus->usi_mode && (rd(r, TRANS_STATUS) & 0xfu) == 0xcu) {
		hakios_hsi2c_reset(bus);
	}
	wr(r, INT_STAT, rd(r, INT_STAT));
	wr(r, FIFO_CTL, 0x3 | trigger << 4 | trigger << 16);
	wr(r, CTL, ctl_master | (reading ? CTL_RXCHON : CTL_TXCHON));
	wr(r, ADDR, (uint32_t)addr << 10);
	wr(r, INT_EN, INT_DONE | INT_ERRORS);
	wr(r, AUTO_CONF, len | (reading ? AUTO_READ : 0) | (stop ? AUTO_STOP : 0));
	wr(r, AUTO_CONF, rd(r, AUTO_CONF) | AUTO_RUN);

	/* a second at most, by the clock */
	for (deadline = deadline_us(1000000);;) {
		uint32_t fifo = rd(r, FIFO_STAT);

		status = rd(r, INT_STAT);
		if (status & INT_ERRORS) {
			break;
		}
		if (reading) {
			while (done < len && !(fifo & RX_EMPTY)) {
				buf[done++] = (uint8_t)rd(r, RX_DATA);
				fifo = rd(r, FIFO_STAT);
			}
			if (done == len && (bus->usi_mode != 3 || (status & INT_DONE))) {
				break;
			}
		} else {
			while (done < len && !(fifo & TX_FULL)) {
				wr(r, TX_DATA, buf[done++]);
				fifo = rd(r, FIFO_STAT);
			}
			if (done == len && (status & INT_DONE) && (fifo & TX_EMPTY)) {
				break;
			}
		}
		if (mach_absolute_time() > deadline) {
			late = true;
			break;
		}
	}
	if (bus->usi_mode == 3) {
		wr(r, CTL, ctl_master);
	}
	/* after a STOP: the master no longer busy (the target may stretch the clock); without one it holds the bus.
	 * On Exynos 8895 USI_V1 (usi_mode == 3), INT_DONE already guarantees completion while TRANS_STATUS can stay
	 * 0x2000c until reset; never spin 100 ms when INT_DONE is already set. */
	uint32_t busy_mask = bus->usi_mode ? (MASTER_BUSY | 0xfu) : MASTER_BUSY;
	uint32_t stop_wait_us = (bus->usi_mode == 3 && (status & INT_DONE)) ? 10 : 100000;
	for (deadline = deadline_us(stop_wait_us);
	    stop && (rd(r, TRANS_STATUS) & busy_mask) && mach_absolute_time() < deadline;) {
	}
	if (bus->usi_mode && stop && !(status & INT_ERRORS) && !late) {
		wr(r, INT_STAT, rd(r, INT_STAT));
		if (bus->usi_mode != 3) {
			delay(50);
		}
	}
	if ((status & INT_ERRORS) || late) {
		bus->errors++;
		bus->last_error = (status & INT_ERRORS) ? (status & INT_ERRORS) : 1;
		if (bus->errors <= 3) {
			printf("%s: hsi2c failed (addr %02x %s len %u done %u late %d): CTL %08x FIFO_CTL %08x INT_EN %08x INT_STAT %08x "
			    "FIFO_STAT %08x CONF %08x AUTO_CONF %08x TIMEOUT %08x TRANS_STATUS %08x FS1 %08x FS2 %08x FS3 %08x "
			    "ADDR %08x USI_CON %08x USI_OPT %08x; pins CON %08x DAT %08x\n", bus->name, addr, reading ? "read" : "write",
			    len, done, late, rd(r, CTL), rd(r, FIFO_CTL), rd(r, INT_EN), rd(r, INT_STAT), rd(r, FIFO_STAT), rd(r, CONF),
			    rd(r, AUTO_CONF), rd(r, TIMEOUT), rd(r, TRANS_STATUS), rd(r, TIMING_FS1), rd(r, TIMING_FS2),
			    rd(r, TIMING_FS3), rd(r, ADDR), bus->usi_mode ? 0 : rd(r, USI_CON), bus->usi_mode ? 0 : rd(r, 0xC8),
			    bus->pins ? *(volatile uint32_t *)bus->pins : 0, bus->pins ? *(volatile uint32_t *)(bus->pins + 4) : 0);
		}
		hakios_hsi2c_reset(bus);
		bus_unlock(bus);
		return bus->last_error;
	}
	bus_unlock(bus);
	return 0;
}

uint32_t
hakios_hsi2c_read_reg(struct hakios_hsi2c *bus, uint8_t addr, uint8_t reg, uint8_t *buf, uint32_t len)
{
	uint32_t error = hakios_hsi2c_message(bus, addr, false, &reg, 1, false);

	return error ? error : hakios_hsi2c_message(bus, addr, true, buf, len, true);
}
