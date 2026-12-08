/*
 * The keys of the Galaxy S9 (starlte, Exynos 9810) -- power, volume up, volume down, Bixby -- as a source of
 * button records for /dev/hakios-touch (sys/hakios.input.h). Only with boot-arg exynos_keys=1: every address
 * below belongs to this phone.
 *
 * All four are pins of the SoC's ALIVE GPIO block (pinctrl@14050000 in Samsung's device tree), each pulled up
 * on the board and pulled to ground by its key, so a pin reads 0 while its key is held:
 *   volume up    gpa0 pin 3     DAT 0x14050024 bit 3
 *   volume down  gpa0 pin 4     DAT 0x14050024 bit 4
 *   Bixby        gpa0 pin 6     DAT 0x14050024 bit 6
 *   power        gpa2 pin 4     DAT 0x14050064 bit 4
 * A bank of that block is CON (+0x00, a nibble per pin: 0 input, 0xF its wakeup interrupt), DAT (+0x04, a bit
 * per pin), PUD (+0x08), DRV (+0x0C), banks 0x20 apart, gpa0 at 0x20 and gpa2 at 0x60. DAT says the pin's level
 * whether the pin is an input or an interrupt (Android's own driver reads it with the pins set to 0xF).
 * Sources: the phone's device tree (gpio_keys, gpa0/gpa2 under pinctrl@14050000, the key-* pin settings),
 * Linux's drivers/pinctrl/samsung/pinctrl-exynos.c (the ALIVE banks of the Exynos 9810) and Project Silicium's
 * starlte UEFI, which reads the same four bits the same way (KeypadDeviceLib.c) and sets nothing up first.
 *
 * THIS DRIVER ONLY READS. The firmware has left the pins as Android wants them; a pin found set to anything but
 * an input or its interrupt is not taken for a key, and said so.
 *
 * What a press is: a thread reads the two DAT registers 100 times a second, and a key has changed when two looks
 * in a row say so (Android debounces for 5 ms). A key that reads as held before it has ever been seen released
 * is not believed until it has been.
 *
 * The mapping: the iPhone X, whose user space runs here, has a side button and two volume keys. Power is the
 * side button (HAKIOS_BUTTON_LOCK); Bixby, where the iPhone has nothing, is the home button (HAKIOS_BUTTON_HOME),
 * which is a way home while there is no touch screen.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);

/* (every line to the loader's log as well, as the other drivers do: see hakios.buttons.c) */
extern void loader_log_line(const char *line);

static int say(const char *format, ...) __printflike(1, 2);

static int
say(const char *format, ...)
{
	char line[300];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	loader_log_line(line);
	return printf("%s", line);
}

#define ALIVE_PA_9810   0x14050000UL    /* Exynos 9810 pinctrl@14050000 */
#define ALIVE_PA_8895   0x164B0000UL    /* Exynos 8895 pinctrl@164B0000 */
#define ALIVE_SIZE      0x1000
static unsigned long alive_pa = ALIVE_PA_9810;
#define BANK_GPA0       0x020
#define BANK_GPA2       0x060
#define BANK_CON        0x00
#define BANK_DAT        0x04

#define POLL_MS         10
#define MINUTE_TICKS    (60 * 1000 / POLL_MS)

static struct key {
	const char *name;
	uint32_t bank, pin;
	uint32_t button;                /* HAKIOS_BUTTON_* */
	bool usable;                    /* the pin is an input or its interrupt */
	bool live;                      /* seen released: what it says is believed */
	bool held;                      /* as last reported */
	bool last;                      /* the previous look */
	uint32_t presses;
} keys[] = {
	{ "power", BANK_GPA2, 4, HAKIOS_BUTTON_LOCK },
	{ "volume-up", BANK_GPA0, 3, HAKIOS_BUTTON_VOLUME_UP },
	{ "volume-down", BANK_GPA0, 4, HAKIOS_BUTTON_VOLUME_DOWN },
	{ "bixby", BANK_GPA0, 6, HAKIOS_BUTTON_HOME },
};
#define NKEYS (sizeof(keys) / sizeof(keys[0]))

static vm_offset_t alive;

static inline uint32_t
rd(uint32_t off)
{
	return *(volatile uint32_t *)(alive + off);
}

/* held: the pin at 0 */
static bool
key_held(const struct key *k, uint32_t gpa0, uint32_t gpa2)
{
	return (((k->bank == BANK_GPA0 ? gpa0 : gpa2) >> k->pin) & 1) == 0;
}

/*
 * The way out by the keys (step 107): Bixby and volume-down held together for three seconds end the run as the five
 * fingers do (hakios.input.c: the data volume synced, then the loader), so that the log is kept. Twice (steps 104, 106)
 * the screen stayed black after the Apple logo with the touch screen dead -- no five fingers -- and only the forced
 * restart (volume-down and power) was left, which loses the log. Power is not part of it: that chord is the forced
 * restart's. Read straight from the pins here, whatever iOS does with the presses.
 */
#define KEY_EXIT_TICKS  (3000 / POLL_MS)

extern void loader_return(void);
extern void loader_exit_wanted(bool reset);
extern void hakios_var_save_on_return(void);

extern bool hakios_panel_asleep(void);

static void
keys_exit_check(uint32_t gpa0, uint32_t step_ms)
{
	static uint32_t held_ms;
	static bool warned, done;
	uint32_t need_ms = KEY_EXIT_TICKS * POLL_MS;
	bool both = ((gpa0 >> 6) & 1) == 0 && ((gpa0 >> 4) & 1) == 0;      /* Bixby gpa0-6, volume-down gpa0-4 */

	if (done) {
		return;
	}
	if (both) {
		held_ms += step_ms;
	} else {
		held_ms = 0;
		warned = false;
	}
	if (!warned && held_ms >= need_ms / 3) {
		warned = true;
		say("exynos_keys: Bixby and volume-down held: two seconds more and back to the loader\n");
	}
	if (held_ms >= need_ms) {
		done = true;
		say("\n--- exynos_keys: Bixby and volume-down held for %u ms: back to the loader (the log kept) ---\n",
		    need_ms);
		hakios_var_save_on_return();
		if (alive_pa == ALIVE_PA_8895) {
			loader_exit_wanted(true);
		}
		loader_return();
	}
}

static void
keys_poll(uint32_t step_ms)
{
	uint32_t gpa0 = rd(BANK_GPA0 + BANK_DAT), gpa2 = rd(BANK_GPA2 + BANK_DAT);

	keys_exit_check(gpa0, step_ms);
	for (unsigned i = 0; i < NKEYS; i++) {
		struct key *k = &keys[i];
		bool now = key_held(k, gpa0, gpa2);

		if (!k->usable) {
			continue;
		}
		if (now != k->last) {
			k->last = now;          /* one look: wait for a second that agrees */
			continue;
		}
		if (!k->live) {
			if (!now) {
				k->live = true;
				say("exynos_keys: %s seen released: watching it\n", k->name);
			}
			continue;
		}
		if (now != k->held) {
			k->held = now;
			if (now) {
				k->presses++;
#ifdef HAKIOS_S6SY761
				if (k->button == HAKIOS_BUTTON_LOCK) {
					extern void hakios_s6sy761_wake(void);
					hakios_s6sy761_wake();
				}
#endif
			}
			hakios_touch_post(now ? HAKIOS_BUTTON_DOWN : HAKIOS_BUTTON_UP, k->button, 0, 0);
			say("exynos_keys: %s %s\n", k->name, now ? "down" : "up");
		}
	}
}

static void
keys_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t gpa0, gpa2;

	alive = ml_io_map(alive_pa, ALIVE_SIZE);
	if (alive == 0) {
		say("exynos_keys: cannot map the ALIVE GPIO block at 0x%lx\n", alive_pa);
		thread_terminate(current_thread());
		return;
	}
	gpa0 = rd(BANK_GPA0 + BANK_DAT);
	gpa2 = rd(BANK_GPA2 + BANK_DAT);
	for (unsigned i = 0; i < NKEYS; i++) {
		struct key *k = &keys[i];
		uint32_t con = (rd(k->bank + BANK_CON) >> (4 * k->pin)) & 0xf;

		k->usable = con == 0x0 || con == 0xf;
		k->last = key_held(k, gpa0, gpa2);
		k->live = k->usable && !k->last;
		say("exynos_keys: %s: bank 0x%x pin %u, CON %x (%s), %s\n", k->name, k->bank, k->pin, con,
		    con == 0 ? "input" : con == 0xf ? "interrupt" : "SOMETHING ELSE: not a key here, left alone",
		    k->last ? "reads as held: believed once it has been seen released" : "released");
	}
	say("exynos_keys: watching every %u ms: power is the side button, Bixby the home button\n", POLL_MS);
	uint32_t elapsed_ms = 0;
	for (;;) {
		bool asleep = hakios_panel_asleep();
		uint32_t step_ms = asleep ? 50 : POLL_MS;

		keys_poll(step_ms);
		elapsed_ms += step_ms;
		if (elapsed_ms >= 60000) {
			elapsed_ms = 0;
			if (!asleep) {
				say("exynos_keys: a minute: presses power %u, volume-up %u, volume-down %u, bixby %u\n",
				    keys[0].presses, keys[1].presses, keys[2].presses, keys[3].presses);
			}
		}
		delay_for_interval(step_ms, NSEC_PER_MSEC);
	}
}

void
hakios_exynos_keys_init(void)
{
	uint32_t enabled = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("exynos_keys", &enabled, sizeof(enabled)) || enabled == 0) {
		return;
	}
	alive_pa = (enabled == 2) ? ALIVE_PA_8895 : ALIVE_PA_9810;
	if (kernel_thread_start(keys_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
