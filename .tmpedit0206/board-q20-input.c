// SPDX-License-Identifier: GPL-2.0-only
/* Copyright The bb2droid Authors */
/*
 * BlackBerry Classic (Q20): keyboard, touch screen and trackpad on what BB10
 * left switched on (CONFIG_Q20_INPUT).
 *
 * Linux is entered from a running BB10 system.  The input hardware is
 * powered and configured by BB10 and this file changes as little of that as
 * it can: no regulator is touched, no pin function is rewritten, no chip is
 * reset unless the command line asks for it.  Every part first reads and
 * logs what it found ("as found") and stops with a message when that is not
 * what it can work on.  All three parts are off by default; when off nothing
 * of the part is read or written.
 *
 * 1. Keyboard: the PM8922 keypad scanner (SSBI 0x148-0x14C), 8 sense
 *    columns, the keys of BB10's key matrix for this keyboard.
 *    BB10 leaves the scanner enabled (KEYP_CTRL 0xf6, KEYP_SCAN 0x2e; read on
 *    the device).  pm8921-core is not used on this board (nothing may probe
 *    the charger, the regulators or the PMIC interrupts), so the scanner is
 *    polled every 20 ms over the SSBI bus board-q20-tft.c registered.
 *
 *    KEYP_RECENT_DATA is one register: every read of it returns the next
 *    row and the scanner starts again at row 0 only when the key state
 *    changes.  On this board the rows come round after 7 reads (seen on the
 *    device: a byte read 8 times showed the first row again in the
 *    eighth place, and a held key moved up one row with every poll of 8
 *    reads, which typed a different letter every 20 ms).  So a poll reads a
 *    whole number of rounds, two of them, and takes the sample only when
 *    both rounds are equal.  q20_kbd_cycle=<5..18> sets the length of a
 *    round (default 7), /sys/devices/platform/q20-keypad/cycle at run time.
 *
 *    Column 7 is not a key of the matrix: it reads 0 in every row (or in a
 *    few neighbouring rows) while one key outside the keyboard is held, and
 *    the stock table has one entry for it, "end (power when held)".  It is
 *    the End key (seen on the device) and is reported as the special
 *    key end, whatever rows show it.  The power key on top is the PMIC's
 *    power key bit and is read in q20_kbd=full only.
 *
 *      q20_kbd=off   (default) nothing
 *      q20_kbd=ro    KEYP_RECENT_DATA is read and nothing in the PMIC is
 *                    written.  The scanner documents no read without the
 *                    read-state handshake, so this may return stale or
 *                    misaligned rows; two equal samples are required.
 *      q20_kbd=on    the read protocol of pmic8xxx-keypad.c: bit 0 of
 *                    KEYP_SCAN (0x149) is set, the rows are read, the bit
 *                    is cleared again.  That bit is the only PMIC write.
 *      q20_kbd=full  as on, plus the power key and the three side keys from
 *                    the PMIC interrupt real-time status (block select
 *                    register 0x1C0 is written, 0x1C3 read; blocks 6, 25,
 *                    26, 28).  A key found active at boot is left out.
 *                    The blocks, bits and polarities come from pm8921.h and
 *                    BB10's drivers, not from measurement, so in this
 *                    mode every interrupt block of the PMIC is read in turn
 *                    as well (one every 40 ms) and, with CONFIG_Q20_INPUT_LOG,
 *                    each bit that changes is logged and traced with its
 *                    block, bit and PM GPIO number: hold a side key for
 *                    three seconds and the log says where it is.
 *
 *    Two keys can be held back (not sent; with CONFIG_Q20_INPUT_LOG they
 *    are logged and traced instead):
 *
 *      q20_keys=end    the End key (column 7) is reported with the action
 *                      chosen for the special key end.
 *      q20_keys=power  the power key sends KEY_POWER on pmic8xxx_pwrkey:
 *                      the PMIC's power key bit, in q20_kbd=full.
 *      q20_keys=end,power  both (default);  q20_keys=none  neither
 *
 *    The mode can be changed at run time:
 *    /sys/devices/platform/q20-keypad/mode, and .../raw reads the scanner
 *    once in the current mode, .../stats counts, .../keys is q20_keys=.
 *    With CONFIG_Q20_INPUT_LOG the first raw row changes, key transitions
 *    and side key transitions are logged (a fixed number of lines each).
 *
 * 2. Touch screen: Synaptics S2716 (RMI4) at 0x67 on GSBI11 (QUP
 *    0x12460000, TLMM 40/41), attention TLMM 67 (BB10's direct-connect slot
 *    4 = GIC 40), reset TLMM 89, supplies PM8922 L8 and LVS2.
 *
 *      q20_touch=off     (default) nothing
 *      q20_touch=on      the bus is brought up on the clock setting BB10
 *                        left (24 MHz from PLL8), the page description table
 *                        is read and logged, F01 and F11 or F12 are used.
 *                        The interrupt is the direct-connect line when the
 *                        slot still routes TLMM 67 to the apps processor,
 *                        the pin is polled otherwise.
 *      further words after a comma: poll (never use the interrupt), debug
 *      (log the first contacts; CONFIG_Q20_INPUT_LOG only), flipx, flipy,
 *      swap, reset (pulse TLMM 89 low for 20 ms when the chip does not
 *      answer or sits in reset), rawz
 *      (pressure as the chip gives it; the default sends 1 at least for a
 *      contact, because Android takes pressure 0 for hovering), nopressure
 *      (the pressure axis is not declared).
 *
 * 3. Trackpad: CrucialTec optical joystick at 0x3b on GSBI2 (QUP
 *    0x16180000, TLMM 12/13), motion TLMM 7 (slot 8 = GIC 44), reset TLMM
 *    18, shutdown TLMM 11.  Its click is a key of the keypad matrix.
 *
 *      q20_tpad=off   (default) nothing
 *      q20_tpad=on    used only when found awake (shutdown low, reset high)
 *      q20_tpad=wake  when found shut down, the stock power-up is run first:
 *                     the output latches of TLMM 11 and 18 are written, then
 *                     soft reset and shutter limit over I2C.
 *      further words: poll, debug (CONFIG_Q20_INPUT_LOG only), and for the
 *      axes swap, invx, invy.  The default is x = second delta,
 *      y = -(first delta): with both signs the other way the pointer
 *      moves the wrong way on the device.
 *      swap exchanges the two deltas, invx and invy turn a
 *      sign round; /sys/devices/platform/q20-trackpad/axes takes the same
 *      words at run time ("none" for the default).
 *
 * The I2C buses use drivers/i2c/busses/i2c-qup.c with two clocks of this
 * file per bus (the QUP clock at the 24 MHz BB10 programmed, the AHB
 * branch).  q20_i2c_hz= sets the bus speed (default 100000; BB10 is thought
 * to run 400000).  The pins are not reconfigured; a bus whose pins are not
 * on function 1, whose AHB branch does not start or whose GSBI protocol is
 * neither unset nor I2C is not registered.
 *
 * /proc/q20_input_trace (root only) holds the last 512 things the three
 * parts saw or sent: raw keypad rows when they change, keys, side key status,
 * touch interrupt status and objects, trackpad motion.  It is there so that a
 * boot that loses its shell still leaves a record, and so that the test
 * shell can show events without blocking on an event device.
 *
 * The trace and the event lines of the kernel log are built only with
 * CONFIG_Q20_INPUT_LOG, a test aid: what was typed and where the screen was
 * touched can be read back from them, and the kernel log also goes to the RAM
 * console, which survives into BB10.  Without it the counters of event lines
 * start at 0, q20_in_trace() is empty and the proc file is not made; lines
 * about the state as found and about faults stay.
 *
 * An attention line that stays asserted after it was served, or fires more
 * than 1000 times in a second, is given up for 10 ms polling: the interrupt
 * threads run at real-time priority and would starve the one CPU.
 *
 * Nothing here writes a PMIC regulator, 0x129/0x12A, IMEM or SDCC1.
 * Hidden while the q20_defconfig initramfs is built in.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/device.h>
#include <linux/platform_device.h>
#include <linux/delay.h>
#include <linux/clkdev.h>
#include <linux/io.h>
#include <linux/err.h>
#include <linux/ioport.h>
#include <linux/string.h>
#include <linux/ctype.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/bitops.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/leds.h>
#include <linux/msm_ssbi.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/sched.h>
#include <asm/div64.h>

#include <asm/mach-types.h>
#include <mach/board.h>
#include <mach/irqs.h>
#include <mach/msm_iomap.h>
#include <mach/clk-provider.h>
#include <mach/q20_screenoff.h>
#include "clock-local.h"

#define Q20_IN_SSBI_BUS_NAME	"msm_ssbi.0"	/* board-q20-tft.c */

/* TLMM, as drivers/gpio/gpio-msm-v2.c */
#define Q20_IN_GPIO_CFG(n)	(MSM_TLMM_BASE + 0x1000 + 0x10 * (n))
#define Q20_IN_GPIO_IO(n)	(MSM_TLMM_BASE + 0x1004 + 0x10 * (n))
#define Q20_IN_DIR_CONN(slot)	(MSM_TLMM_BASE + 0x0700 + 0x04 * (slot))
#define Q20_IN_CFG_FUNC(cfg)	(((cfg) >> 2) & 0xf)
#define Q20_IN_CFG_OE		BIT(9)

static struct workqueue_struct *q20_in_wq;

/*
 * Lines of the kernel log about input events: Q20_IN_LOG(n) is the number a
 * counter of such lines starts at, n with CONFIG_Q20_INPUT_LOG, 0 without.
 */
#ifdef CONFIG_Q20_INPUT_LOG
#define Q20_IN_LOG(n)		(n)
#else
#define Q20_IN_LOG(n)		0
#endif

#ifdef CONFIG_Q20_INPUT_LOG
/*
 * The last Q20_IN_TRACE_N things seen or sent, as text: /proc/q20_input_trace.
 * Each line: sequence number, time as in the kernel log, text.
 */
#define Q20_IN_TRACE_N		512
#define Q20_IN_TRACE_LEN	80
static char q20_in_trace_buf[Q20_IN_TRACE_N][Q20_IN_TRACE_LEN];
static unsigned long q20_in_trace_seq;
static DEFINE_SPINLOCK(q20_in_trace_lock);

static void q20_in_trace(const char *fmt, ...)
{
	unsigned long flags, ns;
	u64 t = local_clock();
	va_list ap;
	char *e;
	int n;

	ns = do_div(t, 1000000000);
	spin_lock_irqsave(&q20_in_trace_lock, flags);
	e = q20_in_trace_buf[q20_in_trace_seq % Q20_IN_TRACE_N];
	n = scnprintf(e, Q20_IN_TRACE_LEN, "%lu %lu.%03lu ", q20_in_trace_seq,
		      (unsigned long)t, ns / 1000000);
	va_start(ap, fmt);
	vscnprintf(e + n, Q20_IN_TRACE_LEN - n, fmt, ap);
	va_end(ap);
	q20_in_trace_seq++;
	spin_unlock_irqrestore(&q20_in_trace_lock, flags);
}

static int q20_in_trace_show(struct seq_file *m, void *v)
{
	char line[Q20_IN_TRACE_LEN];
	unsigned long flags, seq, i;

	spin_lock_irqsave(&q20_in_trace_lock, flags);
	seq = q20_in_trace_seq;
	spin_unlock_irqrestore(&q20_in_trace_lock, flags);
	for (i = seq > Q20_IN_TRACE_N ? seq - Q20_IN_TRACE_N : 0; i < seq; i++) {
		spin_lock_irqsave(&q20_in_trace_lock, flags);
		strlcpy(line, q20_in_trace_buf[i % Q20_IN_TRACE_N],
			sizeof(line));
		spin_unlock_irqrestore(&q20_in_trace_lock, flags);
		seq_printf(m, "%s\n", line);
	}
	return 0;
}

static int q20_in_trace_open(struct inode *inode, struct file *file)
{
	return single_open(file, q20_in_trace_show, NULL);
}

static const struct file_operations q20_in_trace_fops = {
	.open = q20_in_trace_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};
#else
static inline void q20_in_trace(const char *fmt, ...)
{
}
#endif

/* "aa bb cc" of n bytes into out. */
static char *q20_in_hex(char *out, size_t size, const u8 *p, int n)
{
	int i, len = 0;

	out[0] = '\0';
	for (i = 0; i < n && len + 4 <= size; i++)
		len += scnprintf(out + len, size - len, "%s%02x",
				 i ? " " : "", p[i]);
	return out;
}

/*
 * Guard of a level interrupt served by a thread.  Returns true when the line
 * must be given up: it was still asserted after the last 100 services in a
 * row, or it fired more than 1000 times within one second.
 */
struct q20_in_storm {
	unsigned long window, in_window, stuck_run, stuck;
	bool running;
};

static bool q20_in_storm(struct q20_in_storm *g, bool still_asserted)
{
	if (!g->running || time_after(jiffies, g->window + HZ)) {
		g->running = true;
		g->window = jiffies;
		g->in_window = 0;
	}
	g->in_window++;
	if (still_asserted) {
		g->stuck++;
		g->stuck_run++;
	} else {
		g->stuck_run = 0;
	}
	return g->stuck_run >= 100 || g->in_window > 1000;
}

static bool q20_in_word(const char *list, const char *word)
{
	size_t n = strlen(word);
	const char *p = list;

	while (p && *p) {
		if (!strncmp(p, word, n) && (p[n] == ',' || p[n] == '\0'))
			return true;
		p = strchr(p, ',');
		if (p)
			p++;
	}
	return false;
}

static u32 q20_in_gpio_cfg(int gpio)
{
	return __raw_readl(Q20_IN_GPIO_CFG(gpio));
}

static int q20_in_gpio_level(int gpio)
{
	return __raw_readl(Q20_IN_GPIO_IO(gpio)) & 1;
}

/* The output latch of a pin BB10 left as an output.  Nothing else of it. */
static void q20_in_gpio_out(int gpio, int value)
{
	__raw_writel(value ? BIT(1) : 0, Q20_IN_GPIO_IO(gpio));
	mb();
}

/*
 * BB10 takes its GPIO interrupts through the TLMM direct-connect slots.
 * Slot n is GIC interrupt 36 + n.  The slot register holds the target
 * processor (bits 2:0, 4 = apps), the GPIO (bits 10:3) and the polarity (bit
 * 11, 0 = active low).  The line is usable as found only when the slot
 * still says "this GPIO, apps processor, active low"; the GIC then sees an
 * active-high level.  Returns the Linux interrupt number or 0.
 */
static int q20_in_attn_irq(const char *who, int gpio, int slot)
{
	u32 v = __raw_readl(Q20_IN_DIR_CONN(slot));
	u32 want = (gpio << 3) | 4;

	pr_info("q20: %s: attention TLMM %d as found: cfg 0x%x level %d, direct-connect slot %d = 0x%x (%s)\n",
		who, gpio, q20_in_gpio_cfg(gpio), q20_in_gpio_level(gpio),
		slot, v, v == want ? "this pin, apps, active low" :
		"not this pin: polling");
	return v == want ? TLMM_MSM_DIR_CONN_IRQ_0 + slot : 0;
}

/* ======================================================================== */
/* 1. Keyboard: PM8922 keypad scanner, polled over SSBI                      */
/* ======================================================================== */

#define Q20_PM_REG_MODEL	0x0E8
#define Q20_PM_MODEL_PM8922	0x0A
#define Q20_KEYP_CTRL		0x148
#define Q20_KEYP_CTRL_EN	0x80
#define Q20_KEYP_SCAN		0x149
#define Q20_KEYP_SCAN_READ	0x01
#define Q20_KEYP_TEST		0x14A
#define Q20_KEYP_RECENT		0x14B
#define Q20_PM_IRQ_BLK_SEL	0x1C0
#define Q20_PM_IRQ_CFG		0x1C2
#define Q20_PM_IRQ_RT_STATUS	0x1C3
/*
 * BB10's Interrupts_PMIC4::ConfigIRQ() grants each IRQ to the Apps domain:
 * it selects the block in 0x1AC and sets the IRQ's bit in the permission
 * register 0x1A6 (the same pair the charger driver uses as CHG_BLOCK_SELECT
 * and IRQ_BIT_PERM_USR).  Without the permission bit the PMIC latches the
 * key press in 0x1C1/0x1C3 but never asserts its interrupt line.
 */
#define Q20_PM_IRQ_PERM_BLK_SEL	0x1AC
#define Q20_PM_IRQ_BIT_PERM_USR	0x1A6
#define Q20_PM_IRQ_CFG_WRITE	0x80
#define Q20_PM_IRQ_CFG_CLR	0x08
#define Q20_PM_IRQ_CFG_MASK_ALL	0x06
/* PWRKEY press: block 6 bit 3; rising edge, mask falling, write, clear. */
#define Q20_PM_IRQ_PWRKEY_BLOCK	6
#define Q20_PM_IRQ_PWRKEY_BIT	3
#define Q20_PM_IRQ_PWRKEY_CFG	((Q20_PM_IRQ_PWRKEY_BIT << 4) | 0x02 | \
				 Q20_PM_IRQ_CFG_CLR | Q20_PM_IRQ_CFG_WRITE)

#define Q20_KBD_ROWS		6	/* rows with keys */
#define Q20_KBD_HW_ROWS_MAX	18
#define Q20_KBD_CYCLE_MIN	5
#define Q20_KBD_CYCLE_DEF	7	/* rows before the data repeats (device) */
#define Q20_KBD_ROUNDS		2	/* rounds read per poll */
#define Q20_KBD_READ_MAX	(Q20_KBD_ROUNDS * Q20_KBD_HW_ROWS_MAX)
#define Q20_KBD_COLS		8
#define Q20_KBD_KEY_COLS	0x7f	/* columns with keys of the matrix */
#define Q20_KBD_LINE_COL	0x80	/* column 7: the key outside the matrix */
#define Q20_KBD_PERIOD_MS	20
#define Q20_KBD_MAX_DOWN	8	/* more keys than this: not a real state */

enum { Q20_KBD_OFF, Q20_KBD_RO, Q20_KBD_ON, Q20_KBD_FULL };
static const char * const q20_kbd_mode_names[] = { "off", "ro", "on", "full" };

/*
 * BB10's key matrix for this keyboard, with the Linux key codes the
 * Android key layout PM8922_keypad.kl of the device tree already uses.
 */
#define Q20_KEY_SYM	KEY_FN		/* 464 */
#define Q20_KEY_CALL	KEY_PHONE	/* 169 */
#define Q20_KEY_END	446
#define Q20_KEY_CLICK	KEY_OK		/* 352, the trackpad's dome switch */
static const unsigned short q20_kbd_map[Q20_KBD_ROWS][Q20_KBD_COLS] = {
	{ KEY_H, KEY_U, KEY_J, KEY_N, KEY_Y, KEY_B, KEY_ENTER, 0 },
	{ KEY_L, KEY_O, KEY_K, KEY_M, KEY_I, KEY_4, KEY_BACKSPACE, 0 },
	{ KEY_S, KEY_E, KEY_LEFTSHIFT, KEY_Z, KEY_D, KEY_X, KEY_P, 0 },
	{ KEY_G, KEY_R, KEY_F, KEY_C, KEY_T, KEY_V, KEY_RIGHTSHIFT, 0 },
	{ KEY_W, KEY_Q, KEY_0, KEY_SPACE, Q20_KEY_SYM, KEY_LEFTALT, KEY_A, 0 },
	{ Q20_KEY_CLICK, 0, Q20_KEY_CALL, 0, KEY_MENU, KEY_BACK, 0,
	  0 },	/* column 7, the End key: q20_kbd_line_key() */
};

/* Power key and side keys: PM8921 interrupt block and bit, level when down. */
struct q20_kbd_side {
	const char *name;
	u8 block, bit;
	bool down_level;
	unsigned short code;
	bool usable, down;
};
#define Q20_KBD_SIDE_POWER	0	/* index of the power key bit */
static struct q20_kbd_side q20_kbd_sides[] = {
	{ "power (PWRKEY press)", 6, 3, true, KEY_POWER },
	{ "volume up (PM GPIO 16)", 25, 7, false, KEY_VOLUMEUP },
	{ "volume down (PM GPIO 17)", 26, 0, false, KEY_VOLUMEDOWN },
	{ "mute (PM GPIO 37)", 28, 4, false, KEY_MUTE },
};

/*
 * The special keys.  What each of them does is chosen at run time
 * (/sys/devices/platform/q20-keypad/special, q20_special= on the command
 * line): Android 12 cannot read a key layout file again while it runs, so
 * the choice is made here and the layout file stays as it is.  An action is
 * a fixed key code on PM8922_keypad, which the key layout of the device tree
 * maps to one Android key.  "hot" sends nothing there: the key goes to the
 * input device q20-hotkeys, which Android is told not to open and a small
 * program of the vendor image reads (what cannot be said with a key: close
 * the application, start one).  Only these six keys ever appear there, never
 * a letter.
 */
enum { Q20_SP_CALL, Q20_SP_BB, Q20_SP_END, Q20_SP_BACK, Q20_SP_CLICK,
       Q20_SP_MUTE, Q20_SP_N };
static const char * const q20_sp_names[Q20_SP_N] = {
	"call", "bb", "end", "back", "click", "mute",
};
/* q20-hotkeys: KEY_F15 ... KEY_F20 */
static const unsigned short q20_sp_hot[Q20_SP_N] = {
	KEY_F15, KEY_F16, KEY_F17, KEY_F18, KEY_F19, KEY_F20,
};
#define Q20_SP_CODE_HOT		0xffff
static const struct {
	const char *name;
	unsigned short code;
} q20_sp_actions[] = {
	{ "none", 0 },
	{ "hot", Q20_SP_CODE_HOT },
	{ "back", KEY_BACK },			/* 158 BACK */
	{ "home", Q20_KEY_END },		/* 446 HOME */
	{ "menu", KEY_MENU },			/* 139 MENU */
	{ "recents", Q20_KEY_CALL },		/* 169 APP_SWITCH */
	{ "click", Q20_KEY_CLICK },		/* 352 DPAD_CENTER */
	{ "notifications", KEY_F13 },		/* 183 NOTIFICATION */
	{ "assist", KEY_F14 },			/* 184 ASSIST */
	{ "callkey", KEY_SEND },		/* 231 CALL */
	{ "contacts", KEY_ADDRESSBOOK },	/* 429 CONTACTS */
	{ "search", KEY_SEARCH },		/* 217 SEARCH */
	{ "mute", KEY_MUTE },			/* 113 VOLUME_MUTE */
	{ "playpause", KEY_PLAYPAUSE },		/* 164 MEDIA_PLAY_PAUSE */
};
enum { Q20_SPA_NONE, Q20_SPA_HOT, Q20_SPA_BACK, Q20_SPA_HOME, Q20_SPA_MENU,
       Q20_SPA_RECENTS, Q20_SPA_CLICK, Q20_SPA_PLAYPAUSE = 13 };
/* call and end need the program of the vendor image (dial, close) */
static u8 q20_sp_act[Q20_SP_N] = {
	Q20_SPA_HOT, Q20_SPA_RECENTS, Q20_SPA_HOT, Q20_SPA_BACK,
	Q20_SPA_CLICK, Q20_SPA_PLAYPAUSE,
};
static u8 q20_sp_down_act[Q20_SP_N];	/* the action the key went down with */
static unsigned int q20_sp_log = Q20_IN_LOG(80);	/* lines for the kernel log */
static unsigned long q20_sp_events;

static int q20_kbd_mode = Q20_KBD_OFF;
/* q20_keys=: the End key and the power key can be held back */
static bool q20_kbd_send_end = true, q20_kbd_send_power = true;
static int q20_kbd_cycle = Q20_KBD_CYCLE_DEF;
/* the power key: column 7 of the matrix, the PMIC bit, and what was sent */
static bool q20_kbd_line_down, q20_kbd_pon_down, q20_kbd_power_sent;
static bool q20_kbd_end_sent;	/* the End key (column 7) went down sent */
static u32 q20_kbd_line_rows;	/* rows that showed column 7 last */
/* the PMIC interrupt blocks, all of them (q20_kbd=full): last value read */
#define Q20_PM_IRQ_BLOCKS	32
static u8 q20_kbd_blk[Q20_PM_IRQ_BLOCKS];
static u8 q20_kbd_blk_log[Q20_PM_IRQ_BLOCKS];	/* changes still to report */
static bool q20_kbd_blk_have[Q20_PM_IRQ_BLOCKS];
static unsigned int q20_kbd_blk_next;
/* how many more lines of each kind go to the kernel log */
static unsigned int q20_kbd_log_rows = Q20_IN_LOG(40),
		    q20_kbd_log_keys = Q20_IN_LOG(24),
		    q20_kbd_log_held = Q20_IN_LOG(20),
		    q20_kbd_log_sides = Q20_IN_LOG(40), q20_kbd_log_bad = 10;
static u8 q20_kbd_seen[Q20_KBD_HW_ROWS_MAX];	/* raw rows last logged */
static bool q20_kbd_have_seen;
static DEFINE_MUTEX(q20_kbd_lock);
static struct device *q20_kbd_bus;
static struct input_dev *q20_kbd_input, *q20_kbd_side_input, *q20_kbd_pwr_input;
static struct input_dev *q20_kbd_hot_input;
static u8 q20_kbd_state[Q20_KBD_ROWS];		/* 1 = down */
static u8 q20_kbd_last[Q20_KBD_HW_ROWS_MAX];	/* previous raw sample */
static bool q20_kbd_have_last;
static int q20_kbd_hw_rows;
static bool q20_kbd_sides_ready;
static unsigned long q20_kbd_polls, q20_kbd_events, q20_kbd_errors,
		     q20_kbd_ghosts, q20_kbd_bogus, q20_kbd_pm_writes,
		     q20_kbd_uneven, q20_kbd_unmapped;
static unsigned int q20_kbd_log_uneven = Q20_IN_LOG(10),
		    q20_kbd_log_line = Q20_IN_LOG(30),
		    q20_kbd_log_blk = Q20_IN_LOG(60);
static unsigned int q20_kbd_poll_us, q20_kbd_poll_us_max;	/* one poll */
static void q20_kbd_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(q20_kbd_work, q20_kbd_work_fn);
/* the keyboard's light (section 5) */
static void q20_kbl_activity(void);
static void q20_kbl_screen(bool on);
static void q20_kbl_touch(void);

/* The slot of a key of row 5 of the matrix, or -1. */
static int q20_sp_slot(int row, int col)
{
	if (row != 5)
		return -1;
	switch (col) {
	case 0: return Q20_SP_CLICK;
	case 2: return Q20_SP_CALL;
	case 4: return Q20_SP_BB;
	case 5: return Q20_SP_BACK;
	}
	return -1;
}

/*
 * "<key>=<action>" words divided by blanks, commas or new lines.  Nothing is
 * changed unless every word is known.
 */
static int q20_sp_parse(const char *text, u8 *act)
{
	char buf[160], *p = buf, *w;

	strlcpy(buf, text, sizeof(buf));
	while ((w = strsep(&p, " ,\n")) != NULL) {
		char *eq = strchr(w, '=');
		int k, a;

		if (!*w)
			continue;
		if (!eq)
			return -EINVAL;
		*eq++ = 0;
		for (k = 0; k < Q20_SP_N; k++)
			if (!strcmp(w, q20_sp_names[k]))
				break;
		for (a = 0; a < ARRAY_SIZE(q20_sp_actions); a++)
			if (!strcmp(eq, q20_sp_actions[a].name))
				break;
		if (k == Q20_SP_N || a == ARRAY_SIZE(q20_sp_actions))
			return -EINVAL;
		act[k] = a;
	}
	return 0;
}

static int __init q20_sp_setup(char *p)
{
	u8 act[Q20_SP_N];

	memcpy(act, q20_sp_act, sizeof(act));
	if (!p || q20_sp_parse(p, act))
		return -EINVAL;
	memcpy(q20_sp_act, act, sizeof(act));
	return 0;
}
early_param("q20_special", q20_sp_setup);

/* One of the special keys went down or up (q20_kbd_lock held). */
static void q20_sp_report(int slot, bool down)
{
	u8 a = down ? q20_sp_act[slot] : q20_sp_down_act[slot];
	unsigned short code = q20_sp_actions[a].code;
	const char *where = "not sent";

	if (down)
		q20_sp_down_act[slot] = a;
	if (code == Q20_SP_CODE_HOT) {
		code = q20_sp_hot[slot];
		if (q20_kbd_hot_input) {
			input_report_key(q20_kbd_hot_input, code, down);
			input_sync(q20_kbd_hot_input);
			where = "q20-hotkeys";
		}
	} else if (code) {
		input_report_key(q20_kbd_input, code, down);
		input_sync(q20_kbd_input);
		where = "PM8922_keypad";
	}
	q20_sp_events++;
	q20_in_trace("special %s %s: %s, key %u on %s", q20_sp_names[slot],
		     down ? "down" : "up", q20_sp_actions[a].name, code, where);
	if (q20_sp_log) {
		q20_sp_log--;
		pr_info("q20: kbd: special key %s %s: action %s, key %u on %s\n",
			q20_sp_names[slot], down ? "down" : "up",
			q20_sp_actions[a].name, code, where);
	}
}

static int __init q20_kbd_setup(char *p)
{
	int i;

	if (!p)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(q20_kbd_mode_names); i++)
		if (!strcmp(p, q20_kbd_mode_names[i])) {
			q20_kbd_mode = i;
			return 0;
		}
	return -EINVAL;
}
early_param("q20_kbd", q20_kbd_setup);

static int q20_kbd_keys_parse(const char *p, bool *end, bool *power)
{
	bool e = q20_in_word(p, "end"), w = q20_in_word(p, "power");

	if (!e && !w && !q20_in_word(p, "none"))
		return -EINVAL;
	*end = e;
	*power = w;
	return 0;
}

static int __init q20_kbd_keys_setup(char *p)
{
	if (!p)
		return -EINVAL;
	return q20_kbd_keys_parse(p, &q20_kbd_send_end, &q20_kbd_send_power);
}
early_param("q20_keys", q20_kbd_keys_setup);

static int __init q20_kbd_cycle_setup(char *p)
{
	int n;

	if (!p || kstrtoint(p, 0, &n) || n < Q20_KBD_CYCLE_MIN ||
	    n > Q20_KBD_HW_ROWS_MAX)
		return -EINVAL;
	q20_kbd_cycle = n;
	return 0;
}
early_param("q20_kbd_cycle", q20_kbd_cycle_setup);

static int q20_kbd_rd(u16 addr, u8 *buf, int len)
{
	int rc = msm_ssbi_read(q20_kbd_bus, addr, buf, len);

	if (rc)
		q20_kbd_errors++;
	return rc;
}

static int q20_kbd_wr(u16 addr, u8 val)
{
	int rc = msm_ssbi_write(q20_kbd_bus, addr, &val, 1);

	q20_kbd_pm_writes++;
	if (rc)
		q20_kbd_errors++;
	return rc;
}

/*
 * One read of the recent-scan rows.  With sync, the protocol of
 * pmic8xxx-keypad.c: set the read-state bit, wait two 32 kHz clocks, read,
 * wait four clocks, put KEYP_SCAN back as it was.  A bit that is 0 is a key
 * that is down.
 *
 * msm_ssbi_read() reads the one register n times and each read returns the
 * next row.  n must be a whole number of rounds (q20_kbd_cycle), or the
 * next read starts in the middle of one: q20_kbd_read_rounds().
 */
static int q20_kbd_read_rows(u8 *rows, int n, bool sync)
{
	u8 scan = 0;
	int rc;

	if (sync) {
		rc = q20_kbd_rd(Q20_KEYP_SCAN, &scan, 1);
		if (rc)
			return rc;
		scan &= ~Q20_KEYP_SCAN_READ;
		rc = q20_kbd_wr(Q20_KEYP_SCAN, scan | Q20_KEYP_SCAN_READ);
		if (rc)
			return rc;
		udelay(63);
	}
	rc = q20_kbd_rd(Q20_KEYP_RECENT, rows, n);
	if (sync) {
		int rc2;

		udelay(123);
		rc2 = q20_kbd_wr(Q20_KEYP_SCAN, scan);
		if (!rc)
			rc = rc2;
	}
	return rc;
}

/* Two keys of one row down while another row has one of them down too. */
static bool q20_kbd_ghost(const u8 *down)
{
	int r, q;

	for (r = 0; r < Q20_KBD_ROWS; r++) {
		if (hweight8(down[r]) < 2)
			continue;
		for (q = 0; q < Q20_KBD_ROWS; q++)
			if (q != r && (down[q] & down[r]))
				return true;
	}
	return false;
}

/*
 * Q20_KBD_ROUNDS rounds of q20_kbd_cycle rows.  Returns 0 with the first
 * round in rows when all rounds are equal, 1 when they are not (the round is
 * not q20_kbd_cycle rows long, or the state changed during the read), a
 * negative error of the bus otherwise.  all gets everything that was read.
 */
static int q20_kbd_read_rounds(u8 *rows, u8 *all, bool sync)
{
	int n = q20_kbd_cycle, i, rc;

	rc = q20_kbd_read_rows(all, Q20_KBD_ROUNDS * n, sync);
	if (rc)
		return rc;
	memcpy(rows, all, n);
	for (i = n; i < Q20_KBD_ROUNDS * n; i++)
		if (all[i] != all[i % n])
			return 1;
	return 0;
}

/*
 * The power key on top: the PMIC's power key bit (q20_kbd=full).  Column 7
 * of the matrix is not the power key, although BB10's key table mentions
 * power for it: that is the End key.
 */
static void q20_kbd_power_update(const char *why)
{
	bool down = q20_kbd_pon_down;
	bool send = q20_kbd_send_power && q20_kbd_pwr_input;

	if (down == q20_kbd_power_sent)
		return;
	/* a key that went down unsent is not released, and the other way */
	if (!send && down)
		return;
	q20_kbd_power_sent = down;
	q20_in_trace("power key %s (%s)%s", down ? "down" : "up", why,
		     q20_kbd_pwr_input ? "" : " NO DEVICE");
	if (!q20_kbd_pwr_input)
		return;
	input_report_key(q20_kbd_pwr_input, KEY_POWER, down);
	input_sync(q20_kbd_pwr_input);
}

/* Column 7: rows is the set of rows that read 0 there (bit r = row r). */
static void q20_kbd_line_key(u32 rows)
{
	bool down = rows != 0;

	if (down == q20_kbd_line_down && (!down || rows == q20_kbd_line_rows))
		return;
	if (down != q20_kbd_line_down) {
		/*
		 * The End key (seen on the device: the End key
		 * showed here, all rows, and never at row 5 column 3; the
		 * power key on top showed in the PMIC bit only).
		 */
		q20_in_trace("kbd column 7 %s rows %05x: End key%s",
			     down ? "down" : "up", rows,
			     q20_kbd_send_end ? "" : " NOT SENT");
		if (q20_kbd_log_line) {
			q20_kbd_log_line--;
			pr_info("q20: kbd: column 7 %s (rows 0x%05x of %d): the End key%s\n",
				down ? "down" : "up", rows, q20_kbd_cycle,
				q20_kbd_send_end ? "" :
				": not sent (q20_keys=end)");
		}
		q20_kbd_events++;
		/* a key that went down unsent is not released */
		if (q20_kbd_send_end || (!down && q20_kbd_end_sent)) {
			q20_kbd_end_sent = down;
			q20_sp_report(Q20_SP_END, down);
		}
	}
	q20_kbd_line_down = down;
	q20_kbd_line_rows = rows;
}

static void q20_kbd_poll_matrix(void)
{
	u8 raw[Q20_KBD_HW_ROWS_MAX], all[Q20_KBD_READ_MAX], down[Q20_KBD_ROWS];
	bool sync = q20_kbd_mode != Q20_KBD_RO;
	int n = q20_kbd_cycle, r, c, total = 0, rc;
	bool changed = false;
	u32 line = 0, stray = 0;

	rc = q20_kbd_read_rounds(raw, all, sync);
	if (rc < 0)
		return;
	if (rc) {
		char hex[3 * Q20_KBD_READ_MAX + 1];

		q20_kbd_uneven++;
		q20_in_hex(hex, sizeof(hex), all, Q20_KBD_ROUNDS * n);
		q20_in_trace("kbd uneven %s", hex);
		if (q20_kbd_log_uneven) {
			q20_kbd_log_uneven--;
			pr_info("q20: kbd: the %d rounds of %d rows differ: %s: sample dropped (q20_kbd_cycle= when this repeats)\n",
				Q20_KBD_ROUNDS, n, hex);
		}
		return;
	}
	memset(down, 0, sizeof(down));
	if (!sync) {
		/* no hardware handshake: take a sample only when seen twice */
		bool same = q20_kbd_have_last && !memcmp(raw, q20_kbd_last, n);

		memcpy(q20_kbd_last, raw, n);
		q20_kbd_have_last = true;
		if (!same)
			return;
	}
	for (r = 0; r < n; r++) {
		u8 d = ~raw[r];

		if (d & Q20_KBD_LINE_COL)
			line |= BIT(r);
		d &= Q20_KBD_KEY_COLS;
		if (r < Q20_KBD_ROWS) {
			down[r] = d;
			total += hweight8(d);
		} else if (d) {
			stray |= BIT(r);
		}
	}
	/* the raw rows whenever they change, before anything is rejected */
	if (!q20_kbd_have_seen || memcmp(raw, q20_kbd_seen, n)) {
		char hex[3 * Q20_KBD_HW_ROWS_MAX + 1];

		q20_in_hex(hex, sizeof(hex), raw, n);
		q20_in_trace("kbd rows %s (%d down)", hex, total);
		if (q20_kbd_log_rows) {
			q20_kbd_log_rows--;
			pr_info("q20: kbd: rows %s (%d down in the 6 key rows)%s\n",
				hex, total, q20_kbd_have_seen ? "" :
				": first sample");
		}
		memcpy(q20_kbd_seen, raw, n);
		q20_kbd_have_seen = true;
		if (stray) {
			/* a row without keys: the rows are out of step */
			q20_kbd_unmapped++;
			q20_in_trace("kbd key bits in rows without keys %05x",
				     stray);
			if (q20_kbd_log_bad) {
				q20_kbd_log_bad--;
				pr_info("q20: kbd: key bits in rows without keys (0x%05x): the rows may be out of step\n",
					stray);
			}
		}
	}
	q20_kbd_line_key(line);
	if (total > Q20_KBD_MAX_DOWN) {
		q20_kbd_bogus++;
		if (q20_kbd_log_bad) {
			q20_kbd_log_bad--;
			pr_info("q20: kbd: %d keys down at once: sample dropped\n",
				total);
		}
		return;
	}
	if (q20_kbd_ghost(down)) {
		q20_kbd_ghosts++;
		if (q20_kbd_log_bad) {
			q20_kbd_log_bad--;
			pr_info("q20: kbd: ghost pattern: sample dropped\n");
		}
		return;
	}
	for (r = 0; r < Q20_KBD_ROWS; r++) {
		u8 diff = down[r] ^ q20_kbd_state[r];

		for (c = 0; diff && c < Q20_KBD_COLS; c++) {
			unsigned short code = q20_kbd_map[r][c];
			bool is_down = !!(down[r] & BIT(c));
			bool held = code == Q20_KEY_END && !q20_kbd_send_end;
			int slot = q20_sp_slot(r, c);

			if (!(diff & BIT(c)))
				continue;
			diff &= ~BIT(c);
			if (slot >= 0 && !held) {
				/* the code depends on the action chosen */
				q20_sp_report(slot, is_down);
				q20_kbd_events++;
				continue;
			}
			input_event(q20_kbd_input, EV_MSC, MSC_SCAN,
				    r * Q20_KBD_COLS + c);
			if (code && !held)
				input_report_key(q20_kbd_input, code, is_down);
			q20_in_trace("kbd key %u %s row %d col %d%s", code,
				     is_down ? "down" : "up", r, c,
				     held ? " NOT SENT" : "");
			if (held && q20_kbd_log_held) {
				q20_kbd_log_held--;
				pr_info("q20: kbd: End key (row %d col %d) %s: not sent (q20_keys=end sends key %d)\n",
					r, c, is_down ? "down" : "up",
					Q20_KEY_END);
			} else if (!held && q20_kbd_log_keys) {
				q20_kbd_log_keys--;
				pr_info("q20: kbd: key %u %s (row %d col %d)\n",
					code, is_down ? "down" : "up", r, c);
			}
			q20_kbd_events++;
			changed = true;
		}
		q20_kbd_state[r] = down[r];
	}
	if (changed)
		input_sync(q20_kbd_input);
}

/*
 * The block select write and the status read after it are one transaction.
 * board-q20-batt.c (q20_batt=on,rt) makes the same one for the charger's
 * blocks; both hold this lock.  msm_ssbi does not sleep.
 */
DEFINE_SPINLOCK(q20_pmic_irq_blk_lock);

static int q20_kbd_rt_status(u8 block, u8 *val)
{
	unsigned long flags;
	int rc;

	spin_lock_irqsave(&q20_pmic_irq_blk_lock, flags);
	rc = q20_kbd_wr(Q20_PM_IRQ_BLK_SEL, block);
	if (!rc)
		rc = q20_kbd_rd(Q20_PM_IRQ_RT_STATUS, val, 1);
	if (!rc && block == Q20_PM_IRQ_PWRKEY_BLOCK)
		/*
		 * No PMIC IRQ driver probes on this board, so nothing else
		 * enables the PMIC's power-key interrupt or clears its
		 * latch.  Without that bit the PMIC interrupt line (GPIO
		 * 104, MPM pin 5) never goes low and cannot wake the AP
		 * from deep suspend.  Arm the press edge and clear the
		 * latch on every read of block 6 while Linux is awake.
		 */
		rc = q20_kbd_wr(Q20_PM_IRQ_CFG, Q20_PM_IRQ_PWRKEY_CFG);
	spin_unlock_irqrestore(&q20_pmic_irq_blk_lock, flags);
	return rc;
}

/*
 * One interrupt block's real-time status, remembered; a bit that changed
 * is reported with its place.  Blocks 24-29 are the PM GPIOs (GPIO n is bit
 * (n - 1) % 8 of block 24 + (n - 1) / 8), 16 and 17 the MPPs.
 */
static int q20_kbd_block(u8 block, u8 *val)
{
	u8 v, diff;
	int rc = q20_kbd_rt_status(block, &v), bit;

	if (rc)
		return rc;
	diff = q20_kbd_blk_have[block] ? v ^ q20_kbd_blk[block] : 0;
	for (bit = 0; diff && bit < 8; bit++) {
		if (!(diff & BIT(bit)) || !q20_kbd_blk_log[block])
			continue;
		q20_kbd_blk_log[block]--;
		q20_in_trace("pmic block %u bit %d -> %d (%02x, gpio %d)",
			     block, bit, !!(v & BIT(bit)), v,
			     block >= 24 && block <= 29 ?
			     (block - 24) * 8 + bit + 1 : 0);
		if (q20_kbd_log_blk) {
			q20_kbd_log_blk--;
			pr_info("q20: kbd: PMIC interrupt status block %u bit %d -> %d (block 0x%02x%s%d)\n",
				block, bit, !!(v & BIT(bit)), v,
				block >= 24 && block <= 29 ? ", PM GPIO " :
				", not a GPIO block ",
				block >= 24 && block <= 29 ?
				(block - 24) * 8 + bit + 1 : 0);
		}
	}
	q20_kbd_blk[block] = v;
	q20_kbd_blk_have[block] = true;
	if (val)
		*val = v;
	return 0;
}

static void q20_kbd_poll_sides(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(q20_kbd_sides); i++) {
		struct q20_kbd_side *s = &q20_kbd_sides[i];
		bool down;
		u8 v;

		if (q20_kbd_block(s->block, &v) || !s->usable)
			continue;
		down = !!(v & BIT(s->bit)) == s->down_level;
		if (down == s->down)
			continue;
		s->down = down;
		q20_in_trace("side %s: block %u = %02x: key %u %s%s", s->name,
			     s->block, v, s->code, down ? "down" : "up",
			     i == Q20_KBD_SIDE_POWER && !q20_kbd_send_power ?
			     " NOT SENT" : "");
		if (q20_kbd_log_sides) {
			q20_kbd_log_sides--;
			pr_info("q20: kbd: %s: status block %u = 0x%02x, bit %u: key %u %s%s\n",
				s->name, s->block, v, s->bit, s->code,
				down ? "down" : "up",
				i == Q20_KBD_SIDE_POWER && !q20_kbd_send_power ?
				": not sent (q20_keys=power sends KEY_POWER)" :
				"");
		}
		q20_kbd_events++;
		if (i == Q20_KBD_SIDE_POWER) {
			q20_kbd_pon_down = down;
			q20_kbd_power_update("PMIC power key bit");
			continue;
		}
		if (s->code == KEY_MUTE) {
			/* the middle side key is one of the special keys */
			q20_sp_report(Q20_SP_MUTE, down);
			continue;
		}
		input_report_key(q20_kbd_side_input, s->code, down);
		input_sync(q20_kbd_side_input);
	}
	/* and one of all the blocks in turn, to find a key that is elsewhere */
	if (q20_so_rotate()) q20_kbd_block(q20_kbd_blk_next, NULL);
	q20_kbd_blk_next = (q20_kbd_blk_next + 1) % Q20_PM_IRQ_BLOCKS;
}

/*
 * No PMIC IRQ driver probes on this board.  Clear every latched PMIC
 * interrupt bit and leave only the power-key press (block 6 bit 3) armed
 * as a rising-edge interrupt.  Otherwise an unrelated latched event
 * (USB/charger) holds the PMIC interrupt line (GPIO 104, MPM pin 5) low
 * all the time and a key press makes no edge for the MPM to see.
 */
static void q20_kbd_pmic_irq_init(void)
{
	unsigned long flags;
	int block, bit;
	u8 perm = 0, after = 0;
	int perm_rc = -ENODEV;

	spin_lock_irqsave(&q20_pmic_irq_blk_lock, flags);
	for (block = 0; block < Q20_PM_IRQ_BLOCKS; block++) {
		if (q20_kbd_wr(Q20_PM_IRQ_BLK_SEL, block))
			break;
		for (bit = 0; bit < 8; bit++) {
			u8 cfg = (bit << 4) | Q20_PM_IRQ_CFG_MASK_ALL |
				 Q20_PM_IRQ_CFG_CLR | Q20_PM_IRQ_CFG_WRITE;

			if (block == Q20_PM_IRQ_PWRKEY_BLOCK &&
			    bit == Q20_PM_IRQ_PWRKEY_BIT)
				cfg = Q20_PM_IRQ_PWRKEY_CFG;
			if (q20_kbd_wr(Q20_PM_IRQ_CFG, cfg))
				break;
		}
	}
	/*
	 * Match BB10's ConfigIRQ: grant the power-key press IRQ to the Apps
	 * domain.  This is separate from the IRQ block select at 0x1C0: the
	 * permission byte at 0x1A6 is indexed by the block in 0x1AC.
	 */
	if (q20_kbd_wr(Q20_PM_IRQ_PERM_BLK_SEL, Q20_PM_IRQ_PWRKEY_BLOCK) ||
	    q20_kbd_rd(Q20_PM_IRQ_BIT_PERM_USR, &perm, 1))
		perm_rc = -EIO;
	else if (q20_kbd_wr(Q20_PM_IRQ_BIT_PERM_USR,
			    perm | BIT(Q20_PM_IRQ_PWRKEY_BIT)))
		perm_rc = -EIO;
	else if (q20_kbd_rd(Q20_PM_IRQ_BIT_PERM_USR, &after, 1))
		perm_rc = -EIO;
	else
		perm_rc = 0;
	spin_unlock_irqrestore(&q20_pmic_irq_blk_lock, flags);
	if (perm_rc)
		pr_err("q20: kbd: PMIC power-key IRQ permission failed (%d)\n",
		       perm_rc);
	else
		pr_info("q20: kbd: PMIC block %d IRQ permission 0x%02x -> 0x%02x (power-key bit %d)\n",
			Q20_PM_IRQ_PWRKEY_BLOCK, perm, after,
			Q20_PM_IRQ_PWRKEY_BIT);
	pr_info("q20: kbd: PMIC interrupts cleared; power-key press armed on block %d bit %d\n",
		Q20_PM_IRQ_PWRKEY_BLOCK, Q20_PM_IRQ_PWRKEY_BIT);
}

/* First use of q20_kbd=full: what the status bits say with no key held. */
static void q20_kbd_sides_as_found(void)
{
	char hex[3 * Q20_PM_IRQ_BLOCKS + 1];
	u8 all[Q20_PM_IRQ_BLOCKS];
	int i;

	q20_kbd_pmic_irq_init();
	memset(all, 0, sizeof(all));
	for (i = 0; i < Q20_PM_IRQ_BLOCKS; i++) {
		q20_kbd_blk_log[i] = 8;
		q20_kbd_block(i, &all[i]);
	}
	pr_info("q20: kbd: PMIC interrupt real-time status as found, blocks 0-31: %s\n",
		q20_in_hex(hex, sizeof(hex), all, Q20_PM_IRQ_BLOCKS));
	q20_in_trace("pmic blocks 0-15 %s",
		     q20_in_hex(hex, sizeof(hex), all, 16));
	q20_in_trace("pmic blocks 16-31 %s",
		     q20_in_hex(hex, sizeof(hex), all + 16, 16));
	for (i = 0; i < ARRAY_SIZE(q20_kbd_sides); i++) {
		struct q20_kbd_side *s = &q20_kbd_sides[i];
		u8 v = 0;
		int rc = q20_kbd_rt_status(s->block, &v);
		bool down = !!(v & BIT(s->bit)) == s->down_level;

		s->usable = !rc && !down;
		s->down = false;
		pr_info("q20: kbd: %s: status block %u = 0x%02x, bit %u%s\n",
			s->name, s->block, v, s->bit,
			rc ? ": read failed, key left out" :
			down ? ": reads as held down at start, key left out" :
			": idle, key used");
	}
	q20_kbd_sides_ready = true;
}

static void q20_kbd_work_fn(struct work_struct *work)
{
	mutex_lock(&q20_kbd_lock);
	if (q20_kbd_mode != Q20_KBD_OFF) {
		ktime_t t0 = ktime_get();
		bool first = false;

		unsigned long events = q20_kbd_events;

		q20_kbd_polls++;
		if (q20_so_matrix(q20_kbd_polls)) q20_kbd_poll_matrix();
		if (q20_kbd_mode == Q20_KBD_FULL) {
			if (!q20_kbd_sides_ready) {
				q20_kbd_sides_as_found();
				first = true;
			} else if (q20_so_sides(q20_kbd_polls)) {
				q20_kbd_poll_sides();
			}
		}
		if (q20_kbd_events != events)
			q20_kbl_activity(), q20_so_key();
		q20_kbd_poll_us = ktime_us_delta(ktime_get(), t0);
		if (!first && q20_kbd_poll_us > q20_kbd_poll_us_max)
			q20_kbd_poll_us_max = q20_kbd_poll_us;
		queue_delayed_work(q20_in_wq, &q20_kbd_work,
				   msecs_to_jiffies(q20_so_ms(Q20_SO_KBD, Q20_KBD_PERIOD_MS)));
	}
	mutex_unlock(&q20_kbd_lock);
}

static ssize_t q20_kbd_mode_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	return sprintf(buf, "%s\n", q20_kbd_mode_names[q20_kbd_mode]);
}

static ssize_t q20_kbd_mode_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(q20_kbd_mode_names); i++)
		if (sysfs_streq(buf, q20_kbd_mode_names[i]))
			break;
	if (i == ARRAY_SIZE(q20_kbd_mode_names))
		return -EINVAL;
	mutex_lock(&q20_kbd_lock);
	if (i != q20_kbd_mode) {
		bool was_off = q20_kbd_mode == Q20_KBD_OFF;

		pr_info("q20: kbd: mode %s -> %s\n",
			q20_kbd_mode_names[q20_kbd_mode],
			q20_kbd_mode_names[i]);
		q20_kbd_mode = i;
		q20_kbd_have_last = false;
		if (was_off)
			queue_delayed_work(q20_in_wq, &q20_kbd_work, 0);
	}
	mutex_unlock(&q20_kbd_lock);
	return count;
}

static ssize_t q20_kbd_keys_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	return sprintf(buf, "%s\n", q20_kbd_send_end && q20_kbd_send_power ?
		       "end,power" : q20_kbd_send_end ? "end" :
		       q20_kbd_send_power ? "power" : "none");
}

static ssize_t q20_kbd_keys_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	char word[16];
	bool end, power;

	strlcpy(word, buf, sizeof(word));
	if (q20_kbd_keys_parse(strim(word), &end, &power))
		return -EINVAL;
	mutex_lock(&q20_kbd_lock);
	pr_info("q20: kbd: keys sent: End %d -> %d, power %d -> %d\n",
		q20_kbd_send_end, end, q20_kbd_send_power, power);
	q20_kbd_send_end = end;
	q20_kbd_send_power = power;
	mutex_unlock(&q20_kbd_lock);
	return count;
}

static ssize_t q20_sp_show(struct device *dev,
			   struct device_attribute *attr, char *buf)
{
	int k, n = 0;

	for (k = 0; k < Q20_SP_N; k++)
		n += sprintf(buf + n, "%s%s=%s", k ? " " : "", q20_sp_names[k],
			     q20_sp_actions[q20_sp_act[k]].name);
	n += sprintf(buf + n, "\nactions:");
	for (k = 0; k < ARRAY_SIZE(q20_sp_actions); k++)
		n += sprintf(buf + n, " %s", q20_sp_actions[k].name);
	n += sprintf(buf + n, "\nevents %lu\n", q20_sp_events);
	return n;
}

static ssize_t q20_sp_store(struct device *dev,
			    struct device_attribute *attr,
			    const char *buf, size_t count)
{
	u8 act[Q20_SP_N];
	int k;

	mutex_lock(&q20_kbd_lock);
	memcpy(act, q20_sp_act, sizeof(act));
	if (q20_sp_parse(buf, act)) {
		mutex_unlock(&q20_kbd_lock);
		return -EINVAL;
	}
	for (k = 0; k < Q20_SP_N; k++)
		if (act[k] != q20_sp_act[k])
			pr_info("q20: kbd: special key %s: %s -> %s\n",
				q20_sp_names[k],
				q20_sp_actions[q20_sp_act[k]].name,
				q20_sp_actions[act[k]].name);
	memcpy(q20_sp_act, act, sizeof(act));
	mutex_unlock(&q20_kbd_lock);
	return count;
}

static ssize_t q20_kbd_cycle_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	return sprintf(buf, "%d\n", q20_kbd_cycle);
}

static ssize_t q20_kbd_cycle_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	int n;

	if (kstrtoint(buf, 0, &n) || n < Q20_KBD_CYCLE_MIN ||
	    n > Q20_KBD_HW_ROWS_MAX)
		return -EINVAL;
	mutex_lock(&q20_kbd_lock);
	pr_info("q20: kbd: rows in a round %d -> %d\n", q20_kbd_cycle, n);
	q20_kbd_cycle = n;
	q20_kbd_have_last = false;
	q20_kbd_have_seen = false;
	mutex_unlock(&q20_kbd_lock);
	return count;
}

static ssize_t q20_kbd_stats_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	return sprintf(buf, "mode %s polls %lu events %lu errors %lu ghosts %lu bogus %lu pmic_writes %lu cycle %d uneven %lu rows_without_keys %lu power col7 %d (rows %05x) pmic %d sent %d poll_us %u max %u\n",
		       q20_kbd_mode_names[q20_kbd_mode], q20_kbd_polls,
		       q20_kbd_events, q20_kbd_errors, q20_kbd_ghosts,
		       q20_kbd_bogus, q20_kbd_pm_writes, q20_kbd_cycle,
		       q20_kbd_uneven, q20_kbd_unmapped, q20_kbd_line_down,
		       q20_kbd_line_rows, q20_kbd_pon_down, q20_kbd_power_sent,
		       q20_kbd_poll_us, q20_kbd_poll_us_max);
}

/* Two rounds of rows in the current mode (a whole number of rounds). */
static ssize_t q20_kbd_raw_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	u8 rows[Q20_KBD_READ_MAX], reg[3] = { 0, 0, 0 };
	int i, n = Q20_KBD_ROUNDS * q20_kbd_cycle, rc, len;

	mutex_lock(&q20_kbd_lock);
	q20_kbd_rd(Q20_KEYP_CTRL, &reg[0], 1);
	q20_kbd_rd(Q20_KEYP_SCAN, &reg[1], 1);
	q20_kbd_rd(Q20_KEYP_TEST, &reg[2], 1);
	rc = q20_kbd_read_rows(rows, n, q20_kbd_mode == Q20_KBD_ON ||
			       q20_kbd_mode == Q20_KBD_FULL);
	mutex_unlock(&q20_kbd_lock);
	len = sprintf(buf, "ctrl 0x%02x scan 0x%02x test 0x%02x read(%s) rc %d cycle %d rows",
		      reg[0], reg[1], reg[2],
		      q20_kbd_mode_names[q20_kbd_mode], rc, q20_kbd_cycle);
	for (i = 0; i < n; i++)
		len += sprintf(buf + len, " %02x", rows[i]);
	len += sprintf(buf + len, "\n");
	return len;
}

static struct device_attribute q20_kbd_attrs[] = {
	__ATTR(mode, S_IRUGO | S_IWUSR, q20_kbd_mode_show, q20_kbd_mode_store),
	__ATTR(stats, S_IRUGO, q20_kbd_stats_show, NULL),
	__ATTR(raw, S_IRUSR, q20_kbd_raw_show, NULL),
	__ATTR(keys, S_IRUGO | S_IWUSR, q20_kbd_keys_show, q20_kbd_keys_store),
	__ATTR(cycle, S_IRUGO | S_IWUSR, q20_kbd_cycle_show,
	       q20_kbd_cycle_store),
	__ATTR(special, S_IRUGO | S_IWUSR, q20_sp_show, q20_sp_store),
};

static struct platform_device q20_kbd_device = {
	.name = "q20-keypad",
	.id = -1,
};

static struct input_dev * __init q20_kbd_new_input(const char *name)
{
	struct input_dev *in = input_allocate_device();

	if (!in)
		return NULL;
	in->name = name;
	in->phys = "q20-keypad/input0";
	in->id.bustype = BUS_HOST;
	in->dev.parent = &q20_kbd_device.dev;
	__set_bit(EV_KEY, in->evbit);
	return in;
}

static int __init q20_kbd_add_input(struct input_dev **slot,
				    struct input_dev *in)
{
	int rc;

	if (!in)
		return -ENOMEM;
	rc = input_register_device(in);
	if (rc) {
		input_free_device(in);
		return rc;
	}
	*slot = in;
	return 0;
}

/* The row count behind bits 4:2 of KEYP_CTRL (kpd_init of pmic8xxx-keypad.c). */
static int __init q20_kbd_ctrl_rows(u8 ctrl)
{
	static const u8 rows[] = { 5, 6, 7, 8, 10, 12, 15, 18 };

	return rows[(ctrl >> 2) & 7];
}

static void __init q20_kbd_init(void)
{
	struct input_dev *in;
	u8 model = 0, ctrl = 0, scan = 0, test = 0;
	int r, c, i, rc;

	if (q20_kbd_mode == Q20_KBD_OFF) {
		pr_info("q20: kbd: off (q20_kbd=on to poll the PM8922 keypad)\n");
		return;
	}
	q20_kbd_bus = bus_find_device_by_name(&platform_bus_type, NULL,
					      Q20_IN_SSBI_BUS_NAME);
	if (!q20_kbd_bus || !q20_kbd_bus->driver ||
	    !dev_get_drvdata(q20_kbd_bus)) {
		pr_err("q20: kbd: no SSBI bus (q20_tft=none?): keyboard not started\n");
		goto fail;
	}
	rc = q20_kbd_rd(Q20_PM_REG_MODEL, &model, 1);
	if (!rc)
		rc = q20_kbd_rd(Q20_KEYP_CTRL, &ctrl, 1);
	if (!rc)
		rc = q20_kbd_rd(Q20_KEYP_SCAN, &scan, 1);
	if (!rc)
		rc = q20_kbd_rd(Q20_KEYP_TEST, &test, 1);
	if (rc) {
		pr_err("q20: kbd: cannot read the PMIC (%d): keyboard not started\n",
		       rc);
		goto fail;
	}
	q20_kbd_hw_rows = q20_kbd_ctrl_rows(ctrl);
	pr_info("q20: kbd: as found: PMIC model 0x%02x, KEYP_CTRL 0x%02x (enable %d, %d columns, up to %d rows, events %d), KEYP_SCAN 0x%02x, KEYP_TEST 0x%02x\n",
		model, ctrl, !!(ctrl & Q20_KEYP_CTRL_EN),
		((ctrl >> 5) & 3) + 5, q20_kbd_hw_rows, ctrl & 3, scan, test);
	if (model != Q20_PM_MODEL_PM8922) {
		pr_err("q20: kbd: not a PM8922: keyboard not started\n");
		goto fail;
	}
	if (!(ctrl & Q20_KEYP_CTRL_EN)) {
		pr_err("q20: kbd: BB10 left the keypad scanner disabled and this driver does not enable it: keyboard not started\n");
		goto fail;
	}

	rc = platform_device_register(&q20_kbd_device);
	if (rc) {
		pr_err("q20: kbd: device = %d\n", rc);
		goto fail;
	}
	for (i = 0; i < ARRAY_SIZE(q20_kbd_attrs); i++)
		if (device_create_file(&q20_kbd_device.dev, &q20_kbd_attrs[i]))
			pr_err("q20: kbd: sysfs file %s failed\n",
			       q20_kbd_attrs[i].attr.name);

	in = q20_kbd_new_input("PM8922_keypad");
	if (in) {
		__set_bit(EV_MSC, in->evbit);
		__set_bit(MSC_SCAN, in->mscbit);
		for (r = 0; r < Q20_KBD_ROWS; r++)
			for (c = 0; c < Q20_KBD_COLS; c++)
				if (q20_kbd_map[r][c])
					__set_bit(q20_kbd_map[r][c],
						  in->keybit);
		/* every key an action of a special key can send */
		for (i = 0; i < ARRAY_SIZE(q20_sp_actions); i++)
			if (q20_sp_actions[i].code &&
			    q20_sp_actions[i].code != Q20_SP_CODE_HOT)
				__set_bit(q20_sp_actions[i].code, in->keybit);
	}
	rc = q20_kbd_add_input(&q20_kbd_input, in);
	if (rc) {
		pr_err("q20: kbd: input device = %d\n", rc);
		goto fail;
	}
	in = q20_kbd_new_input("q20-hotkeys");
	if (in)
		for (i = 0; i < Q20_SP_N; i++)
			__set_bit(q20_sp_hot[i], in->keybit);
	if (q20_kbd_add_input(&q20_kbd_hot_input, in))
		pr_err("q20: kbd: no q20-hotkeys device: the action hot sends nothing\n");
	{
		char line[160];
		int n = 0;

		for (i = 0; i < Q20_SP_N; i++)
			n += snprintf(line + n, sizeof(line) - n, " %s=%s",
				      q20_sp_names[i],
				      q20_sp_actions[q20_sp_act[i]].name);
		pr_info("q20: kbd: special keys:%s (sysfs special, q20_special=)\n",
			line);
	}
	/*
	 * The power key and the side keys get devices of their own, named as
	 * the Android key layouts of the device tree expect.  The side keys
	 * report only in q20_kbd=full, the power key in every mode (column 7
	 * of the matrix).
	 */
	in = q20_kbd_new_input("pmic8xxx_pwrkey");
	if (in)
		__set_bit(KEY_POWER, in->keybit);
	rc = q20_kbd_add_input(&q20_kbd_pwr_input, in);
	in = q20_kbd_new_input("q20-side-keys");
	if (in) {
		__set_bit(KEY_VOLUMEUP, in->keybit);
		__set_bit(KEY_VOLUMEDOWN, in->keybit);
		__set_bit(KEY_MUTE, in->keybit);
	}
	if (!rc)
		rc = q20_kbd_add_input(&q20_kbd_side_input, in);
	else if (in)
		input_free_device(in);
	if (rc) {
		pr_err("q20: kbd: power and side key devices = %d: q20_kbd=full falls back to on\n",
		       rc);
		if (q20_kbd_mode == Q20_KBD_FULL)
			q20_kbd_mode = Q20_KBD_ON;
		for (i = 0; i < ARRAY_SIZE(q20_kbd_sides); i++)
			q20_kbd_sides[i].usable = false;
		q20_kbd_sides_ready = true;
	}

	pr_info("q20: kbd: %d rows in a round (KEYP_CTRL says up to %d), %d rounds read per poll\n",
		q20_kbd_cycle, q20_kbd_hw_rows, Q20_KBD_ROUNDS);
	pr_info("q20: kbd: polling every %d ms, mode %s (%s)\n",
		Q20_KBD_PERIOD_MS, q20_kbd_mode_names[q20_kbd_mode],
		q20_kbd_mode == Q20_KBD_RO ? "no PMIC write" :
		q20_kbd_mode == Q20_KBD_ON ?
		"PMIC writes: bit 0 of 0x149 around each read" :
		"PMIC writes: bit 0 of 0x149 around each read, 0x1C0 block select");
	pr_info("q20: kbd: End key (column 7) %s, power key (%s) %s (q20_keys=%s%s)\n",
		q20_kbd_send_end ? "sends its special key action" :
		"logged only, not sent",
		q20_kbd_mode != Q20_KBD_FULL ? "not read in this mode" :
		"the PMIC bit",
		q20_kbd_send_power ? "sends KEY_POWER" : "logged only, not sent",
		q20_kbd_send_end ? "end" : "", q20_kbd_send_power ?
		(q20_kbd_send_end ? ",power" : "power") :
		(q20_kbd_send_end ? "" : "none"));
	queue_delayed_work(q20_in_wq, &q20_kbd_work, 0);
	return;
fail:
	q20_kbd_mode = Q20_KBD_OFF;
}

/* ======================================================================== */
/* I2C buses on GSBI11 and GSBI2                                             */
/* ======================================================================== */

#define Q20_IN_CC(off)		(MSM_CLK_CTL_BASE + (off))
#define Q20_IN_HCLK_CTL(n)	Q20_IN_CC(0x29C0 + 0x20 * ((n) - 1))
#define Q20_IN_QUP_MD(n)	Q20_IN_CC(0x29C8 + 0x20 * ((n) - 1))
#define Q20_IN_QUP_NS(n)	Q20_IN_CC(0x29CC + 0x20 * ((n) - 1))
#define Q20_IN_GSBI_RESET(n)	Q20_IN_CC(0x29DC + 0x20 * ((n) - 1))
#define Q20_IN_HALT_CFPB_A	Q20_IN_CC(0x2FCC)
#define Q20_IN_HALT_CFPB_B	Q20_IN_CC(0x2FD0)
#define Q20_IN_HALT_CFPB_C	Q20_IN_CC(0x2FD4)
#define Q20_IN_BB_PLL8_STATUS	Q20_IN_CC(0x3158)
#define Q20_IN_BB_PLL_ENA_SC0	Q20_IN_CC(0x34C0)
#define Q20_IN_PLL8_VOTE	BIT(8)
#define Q20_IN_PLL8_ACTIVE	BIT(16)
#define Q20_IN_HCLK_EN		BIT(4)
#define Q20_IN_QUP_RATE		24000000

static int q20_in_i2c_hz = 100000;

static int __init q20_in_i2c_hz_setup(char *p)
{
	int hz;

	if (!p || kstrtoint(p, 0, &hz) || hz < 10000 || hz > 400000)
		return -EINVAL;
	q20_in_i2c_hz = hz;
	return 0;
}
early_param("q20_i2c_hz", q20_in_i2c_hz_setup);

/* PLL8 (384 MHz) as in board-q20-sd.c: vote if the apps vote is missing. */
static int q20_in_pll8_enable(struct clk *c)
{
	u32 ena = readl_relaxed(Q20_IN_BB_PLL_ENA_SC0);
	int n;

	if (!(ena & Q20_IN_PLL8_VOTE)) {
		writel_relaxed(ena | Q20_IN_PLL8_VOTE, Q20_IN_BB_PLL_ENA_SC0);
		mb();
		pr_info("q20: input: PLL8 had no apps vote (BB_PLL_ENA_SC0 0x%x): voted\n",
			ena);
	}
	for (n = 0; n < 1000; n++) {
		if (readl_relaxed(Q20_IN_BB_PLL8_STATUS) & Q20_IN_PLL8_ACTIVE)
			return 0;
		udelay(1);
	}
	pr_err("q20: input: PLL8 is not active (status 0x%x)\n",
	       readl_relaxed(Q20_IN_BB_PLL8_STATUS));
	return -ETIMEDOUT;
}

static struct clk_ops q20_in_pll8_ops = {
	.enable = q20_in_pll8_enable,
};

static struct clk q20_in_pll8_clk = {
	.dbg_name = "q20_in_pll8_clk",
	.ops = &q20_in_pll8_ops,
	.rate = 384000000,
	CLK_INIT(q20_in_pll8_clk),
};

/*
 * F_GSBI_QUP(24000000, pll8, 4, 1, 4) of clock-8960.c: MD 0x000100fb and the
 * NS source and divider fields 0x00fc005b, which is what BB10 left in
 * GSBI2 and GSBI11 (seen on the device).
 */
static struct clk_freq_tbl q20_in_clk_tbl_qup[] = {
	{
		.freq_hz = Q20_IN_QUP_RATE,
		.src_clk = &q20_in_pll8_clk,
		.md_val = MD8(16, 1, 0, 4),
		.ns_val = NS(23, 16, 4, 1, 5, 4, 3, 4, 2, 0, 3),
	},
	F_END
};

/* CLK_GSBI_QUP() and gsbiN_p_clk of clock-8960.c, no voltage class, no HWCG. */
#define Q20_IN_GSBI_CLOCKS(n, qup_halt_reg, qup_halt_bit, p_halt_reg, p_halt_bit) \
static struct rcg_clk q20_in_gsbi##n##_qup_clk = { \
	.b = { \
		.ctl_reg = Q20_IN_QUP_NS(n), \
		.en_mask = BIT(9), \
		.reset_reg = Q20_IN_GSBI_RESET(n), \
		.reset_mask = BIT(0), \
		.halt_reg = qup_halt_reg, \
		.halt_bit = qup_halt_bit, \
	}, \
	.ns_reg = Q20_IN_QUP_NS(n), \
	.md_reg = Q20_IN_QUP_MD(n), \
	.root_en_mask = BIT(11), \
	.ns_mask = (BM(23, 16) | BM(6, 0)), \
	.mnd_en_mask = BIT(8), \
	.set_rate = set_rate_mnd, \
	.freq_tbl = q20_in_clk_tbl_qup, \
	.current_freq = &rcg_dummy_freq, \
	.c = { \
		.dbg_name = "q20_in_gsbi" #n "_qup_clk", \
		.ops = &clk_ops_rcg, \
		CLK_INIT(q20_in_gsbi##n##_qup_clk.c), \
	}, \
}; \
static struct branch_clk q20_in_gsbi##n##_p_clk = { \
	.b = { \
		.ctl_reg = Q20_IN_HCLK_CTL(n), \
		.en_mask = Q20_IN_HCLK_EN, \
		.halt_reg = p_halt_reg, \
		.halt_bit = p_halt_bit, \
	}, \
	.c = { \
		.dbg_name = "q20_in_gsbi" #n "_p_clk", \
		.ops = &clk_ops_branch, \
		CLK_INIT(q20_in_gsbi##n##_p_clk.c), \
	}, \
}

Q20_IN_GSBI_CLOCKS(11, Q20_IN_HALT_CFPB_C, 15, Q20_IN_HALT_CFPB_C, 18);
Q20_IN_GSBI_CLOCKS(2, Q20_IN_HALT_CFPB_A, 4, Q20_IN_HALT_CFPB_A, 7);
Q20_IN_GSBI_CLOCKS(9, Q20_IN_HALT_CFPB_B, 4, Q20_IN_HALT_CFPB_B, 7);

static struct clk_lookup q20_in_gsbi11_lookups[] = {
	CLK_LOOKUP("core_clk", q20_in_gsbi11_qup_clk.c, "qup_i2c.11"),
	CLK_LOOKUP("iface_clk", q20_in_gsbi11_p_clk.c, "qup_i2c.11"),
};

static struct clk_lookup q20_in_gsbi2_lookups[] = {
	CLK_LOOKUP("core_clk", q20_in_gsbi2_qup_clk.c, "qup_i2c.2"),
	CLK_LOOKUP("iface_clk", q20_in_gsbi2_p_clk.c, "qup_i2c.2"),
};

static struct clk_lookup q20_in_gsbi9_lookups[] = {
	CLK_LOOKUP("core_clk", q20_in_gsbi9_qup_clk.c, "qup_i2c.9"),
	CLK_LOOKUP("iface_clk", q20_in_gsbi9_p_clk.c, "qup_i2c.9"),
};

/* The pins stay as BB10 set them up: nothing to do. */
static void q20_in_i2c_config_gpio(int iface, int config_type)
{
}

static struct msm_i2c_platform_data q20_in_i2c_pdata = {
	.clk_freq = 100000,		/* q20_i2c_hz= replaces it */
	.src_clk_rate = Q20_IN_QUP_RATE,
	.msm_i2c_config_gpio = q20_in_i2c_config_gpio,
};

/*
 * GSBI9 carries a UART next to the I2C bus (protocol 6): i2c-qup must not
 * write the protocol, which it does not in shared mode.
 */
static struct msm_i2c_platform_data q20_in_i2c_shared_pdata = {
	.clk_freq = 100000,
	.src_clk_rate = Q20_IN_QUP_RATE,
	.use_gsbi_shared_mode = 1,
	.msm_i2c_config_gpio = q20_in_i2c_config_gpio,
};

#define Q20_IN_QUP_RESOURCES(table, gsbi_phys, qup_phys, qup_irq) \
static struct resource table[] = { \
	{ \
		.name	= "gsbi_qup_i2c_addr", \
		.start	= gsbi_phys, \
		.end	= gsbi_phys + 4 - 1, \
		.flags	= IORESOURCE_MEM, \
	}, \
	{ \
		.name	= "qup_phys_addr", \
		.start	= qup_phys, \
		.end	= qup_phys + 0x1000 - 1, \
		.flags	= IORESOURCE_MEM, \
	}, \
	{ \
		.name	= "qup_err_intr", \
		.start	= qup_irq, \
		.end	= qup_irq, \
		.flags	= IORESOURCE_IRQ, \
	}, \
}

Q20_IN_QUP_RESOURCES(q20_in_gsbi11_resources, 0x12440000, 0x12460000,
		     GSBI11_QUP_IRQ);
Q20_IN_QUP_RESOURCES(q20_in_gsbi2_resources, 0x16100000, 0x16180000,
		     MSM8960_GSBI2_QUP_IRQ);

Q20_IN_QUP_RESOURCES(q20_in_gsbi9_resources, 0x1A100000, 0x1A180000,
		     GSBI9_QUP_IRQ);

struct q20_in_bus {
	bool shared;		/* I2C next to a UART: protocol 6 is fine too */
	int func;		/* TLMM function of the two pins, 0 = 1 */
	int n;			/* GSBI number and I2C adapter number */
	const char *who;	/* log prefix of the user */
	int scl, sda;
	u32 gsbi_phys;
	void __iomem *p_halt_reg;
	u32 p_halt_bit;
	struct clk_lookup *lookups;
	struct platform_device pdev;
	struct i2c_adapter *adap;
	unsigned long xfers, errors;
};

static struct q20_in_bus q20_in_gsbi11 = {
	.n = 11,
	.who = "touch",
	.sda = 40,
	.scl = 41,
	.gsbi_phys = 0x12440000,
	.p_halt_reg = Q20_IN_HALT_CFPB_C,
	.p_halt_bit = 18,
	.lookups = q20_in_gsbi11_lookups,
	.pdev = {
		.name = "qup_i2c",
		.id = 11,
		.num_resources = ARRAY_SIZE(q20_in_gsbi11_resources),
		.resource = q20_in_gsbi11_resources,
		.dev = { .platform_data = &q20_in_i2c_pdata },
	},
};

static struct q20_in_bus q20_in_gsbi2 = {
	.n = 2,
	.who = "tpad",
	.sda = 12,
	.scl = 13,
	.gsbi_phys = 0x16100000,
	.p_halt_reg = Q20_IN_HALT_CFPB_A,
	.p_halt_bit = 7,
	.lookups = q20_in_gsbi2_lookups,
	.pdev = {
		.name = "qup_i2c",
		.id = 2,
		.num_resources = ARRAY_SIZE(q20_in_gsbi2_resources),
		.resource = q20_in_gsbi2_resources,
		.dev = { .platform_data = &q20_in_i2c_pdata },
	},
};

static struct q20_in_bus q20_in_gsbi9 = {
	.shared = true,
	/*
	 * On the device both pins read cfg 0x208, function 2 with no
	 * pull, and the QUP clock is programmed as on the two other I2C
	 * buses (MD 0x100fb, NS 0xfc005b): on GSBI9 the I2C pair is
	 * function 2 (function 1 of these pins is the UART's flow control).
	 */
	.func = 2,
	.n = 9,
	.who = "bl",
	.sda = 95,
	.scl = 96,
	.gsbi_phys = 0x1A100000,
	.p_halt_reg = Q20_IN_HALT_CFPB_B,
	.p_halt_bit = 7,
	.lookups = q20_in_gsbi9_lookups,
	.pdev = {
		.name = "qup_i2c",
		.id = 9,
		.num_resources = ARRAY_SIZE(q20_in_gsbi9_resources),
		.resource = q20_in_gsbi9_resources,
		.dev = { .platform_data = &q20_in_i2c_shared_pdata },
	},
};

/*
 * Log what BB10 left of one GSBI, check that it can be used as it is, and
 * register its QUP with i2c-qup.  The AHB branch is switched on for a
 * moment to see whether the peripheral bus is clocked (an access to the
 * block would hang otherwise) and to read GSBI_CTRL; HCLK_CTL is then put
 * back as it was found.  Returns the adapter or NULL.
 */
static struct i2c_adapter * __init q20_in_bus_up(struct q20_in_bus *b)
{
	u32 hclk = readl_relaxed(Q20_IN_HCLK_CTL(b->n));
	u32 c_scl = q20_in_gpio_cfg(b->scl), c_sda = q20_in_gpio_cfg(b->sda);
	int l_scl = q20_in_gpio_level(b->scl), l_sda = q20_in_gpio_level(b->sda);
	void __iomem *gsbi;
	u32 ctrl;
	int n, rc;

	pr_info("q20: %s: GSBI%d as found: HCLK_CTL 0x%x, QUP MD 0x%x NS 0x%x, RESET 0x%x, halt 0x%x, PLL8 vote %d active %d\n",
		b->who, b->n, hclk, readl_relaxed(Q20_IN_QUP_MD(b->n)),
		readl_relaxed(Q20_IN_QUP_NS(b->n)),
		readl_relaxed(Q20_IN_GSBI_RESET(b->n)),
		readl_relaxed(b->p_halt_reg),
		!!(readl_relaxed(Q20_IN_BB_PLL_ENA_SC0) & Q20_IN_PLL8_VOTE),
		!!(readl_relaxed(Q20_IN_BB_PLL8_STATUS) & Q20_IN_PLL8_ACTIVE));
	pr_info("q20: %s: GSBI%d pins as found: SDA TLMM %d cfg 0x%x level %d, SCL TLMM %d cfg 0x%x level %d\n",
		b->who, b->n, b->sda, c_sda, l_sda, b->scl, c_scl, l_scl);
	if (Q20_IN_CFG_FUNC(c_scl) != (b->func ? b->func : 1) ||
	    Q20_IN_CFG_FUNC(c_sda) != (b->func ? b->func : 1)) {
		pr_err("q20: %s: the pins are not on the GSBI function (%d) and this driver does not reconfigure them: bus not registered\n",
		       b->who, b->func ? b->func : 1);
		return NULL;
	}
	if (!l_scl || !l_sda)
		pr_warn("q20: %s: an idle I2C bus reads 1 on both lines: the pull-up supply may be off or a chip holds the bus\n",
			b->who);

	writel_relaxed(hclk | Q20_IN_HCLK_EN, Q20_IN_HCLK_CTL(b->n));
	mb();
	for (n = 0; n < 500; n++) {
		if (!(readl_relaxed(b->p_halt_reg) & BIT(b->p_halt_bit)))
			break;
		udelay(1);
	}
	if (n == 500) {
		writel_relaxed(hclk, Q20_IN_HCLK_CTL(b->n));
		mb();
		pr_err("q20: %s: the GSBI%d bus clock does not start (halt 0x%x): bus not registered\n",
		       b->who, b->n, readl_relaxed(b->p_halt_reg));
		return NULL;
	}
	ctrl = 0xffffffff;
	gsbi = ioremap(b->gsbi_phys, 4);
	if (gsbi) {
		ctrl = readl_relaxed(gsbi);
		iounmap(gsbi);
	}
	writel_relaxed(hclk, Q20_IN_HCLK_CTL(b->n));
	mb();
	pr_info("q20: %s: GSBI%d_CTRL as found 0x%x (protocol %u; 2 is I2C, 6 I2C and UART)\n",
		b->who, b->n, ctrl, (ctrl >> 4) & 7);
	if (b->shared && ctrl != 0xffffffff && ((ctrl >> 4) & 7) != 6 &&
	    ((ctrl >> 4) & 7) != 2) {
		pr_err("q20: %s: GSBI%d does not carry I2C and this driver does not write the protocol of a shared GSBI: bus not registered\n",
		       b->who, b->n);
		return NULL;
	}
	if (ctrl == 0xffffffff || (!b->shared && ((ctrl >> 4) & 7) != 2 &&
				   ((ctrl >> 4) & 7))) {
		pr_err("q20: %s: GSBI%d is not set up for I2C and this driver does not take it from another protocol: bus not registered\n",
		       b->who, b->n);
		return NULL;
	}

	q20_in_i2c_pdata.clk_freq = q20_in_i2c_hz;
	q20_in_i2c_shared_pdata.clk_freq = q20_in_i2c_hz;
	clkdev_add_table(b->lookups, 2);
	rc = platform_device_register(&b->pdev);
	if (rc) {
		pr_err("q20: %s: qup_i2c.%d = %d\n", b->who, b->n, rc);
		return NULL;
	}
	b->adap = i2c_get_adapter(b->n);
	if (!b->adap) {
		pr_err("q20: %s: i2c-qup did not add adapter %d\n", b->who,
		       b->n);
		return NULL;
	}
	pr_info("q20: %s: I2C adapter %d on GSBI%d, %d Hz, QUP clock %d Hz from PLL8 as BB10 programmed it\n",
		b->who, b->n, b->n, q20_in_i2c_hz, Q20_IN_QUP_RATE);
	return b->adap;
}

static int q20_in_i2c_read(struct q20_in_bus *b, u8 addr, u8 reg, u8 *buf,
			   int len)
{
	struct i2c_msg msg[2] = {
		{ .addr = addr, .len = 1, .buf = &reg },
		{ .addr = addr, .flags = I2C_M_RD, .len = len, .buf = buf },
	};
	int rc = i2c_transfer(b->adap, msg, 2);

	b->xfers++;
	if (rc == 2)
		return 0;
	b->errors++;
	return rc < 0 ? rc : -EIO;
}

static int q20_in_i2c_write(struct q20_in_bus *b, u8 addr, const u8 *buf,
			    int len)
{
	struct i2c_msg msg = {
		.addr = addr, .len = len, .buf = (u8 *)buf,
	};
	int rc = i2c_transfer(b->adap, &msg, 1);

	b->xfers++;
	if (rc == 1)
		return 0;
	b->errors++;
	return rc < 0 ? rc : -EIO;
}

/* ======================================================================== */
/* 2. Touch screen: Synaptics RMI4                                           */
/* ======================================================================== */

#define Q20_TOUCH_ADDR		0x67
#define Q20_TOUCH_ATTN		67
#define Q20_TOUCH_ATTN_SLOT	4
#define Q20_TOUCH_RESET		89
#define Q20_TOUCH_FINGERS	5	/* read and reported at most */
#define Q20_TOUCH_OBJECTS_MAX	10	/* read for the raw log at most */
#define Q20_TOUCH_SPEC_MAX	2492	/* stock mtouch configuration */
#define Q20_TOUCH_POLL_MS	10
#define Q20_PM_REG_L8_CTRL	0x0BC
#define Q20_RMI_PAGE_SELECT	0xFF
#define Q20_RMI_PDT_TOP		0xE9
#define Q20_RMI_PDT_ENTRY	6

struct q20_rmi_fn {
	bool present;
	u8 query, cmd, ctrl, data;
	u8 version, nsrc;
	u8 irq_first;		/* first interrupt source bit */
};

static char q20_touch_opts[48];
static bool q20_touch_enabled, q20_touch_poll, q20_touch_debug,
	    q20_touch_flipx, q20_touch_flipy, q20_touch_swap,
	    q20_touch_may_reset;
static DEFINE_MUTEX(q20_touch_lock);
static struct input_dev *q20_touch_input;
static struct q20_rmi_fn q20_touch_f01, q20_touch_f11, q20_touch_f12;
static int q20_touch_irq, q20_touch_nsrc, q20_touch_fingers,
	   q20_touch_chip_fingers, q20_touch_data1_off, q20_touch_max_x,
	   q20_touch_max_y;
static unsigned int q20_touch_spurious, q20_oj_spurious;
static bool q20_touch_dead;
static unsigned long q20_touch_irqs, q20_touch_reports, q20_touch_fail_run,
		     q20_touch_debug_left = Q20_IN_LOG(30);
/*
 * What the interrupts were, for "interrupts but no coordinates": how often
 * each bit of the first interrupt status byte was set, how often the 2D
 * function's bit was not, how many reports had no object at all, and how
 * often each object type was seen in the objects that are reported (0 none,
 * 1 finger, 2 stylus, 3 palm, 4 unclassified, 5 hovering, 6 glove, 7 other).
 */
static unsigned long q20_touch_src[8], q20_touch_types[8], q20_touch_empty,
		     q20_touch_no2d, q20_touch_f01_events;
static unsigned int q20_touch_log_raw = Q20_IN_LOG(12), q20_touch_log_f01 = 8,
		    q20_touch_log_other = 8;
/*
 * Android (MultiTouchInputMapper) takes a contact for hovering, not touching,
 * when the device declares ABS_MT_PRESSURE and the value is 0.  A contact is
 * therefore reported with pressure 1 at least.  q20_touch=...,rawz sends the
 * chip's z unchanged, ...,nopressure does not declare the axis at all.
 */
static bool q20_touch_rawz, q20_touch_nopressure;
static unsigned long q20_touch_zero_z;	/* contacts the chip gave z = 0 */
static u8 q20_touch_last_status, q20_touch_last_obj[8], q20_touch_f01_ctrl;
static int q20_touch_chip_objects, q20_touch_last_present = -1;
static struct q20_in_storm q20_touch_storm, q20_oj_storm;
static char q20_touch_product[11];
static void q20_touch_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(q20_touch_work, q20_touch_work_fn);

static int __init q20_touch_setup(char *p)
{
	if (!p)
		return -EINVAL;
	strlcpy(q20_touch_opts, p, sizeof(q20_touch_opts));
	q20_touch_enabled = q20_in_word(p, "on") || q20_in_word(p, "poll") ||
			    q20_in_word(p, "debug");
	if (!q20_touch_enabled && !q20_in_word(p, "off"))
		return -EINVAL;
	if (q20_in_word(p, "off"))
		q20_touch_enabled = false;
	q20_touch_poll = q20_in_word(p, "poll");
	q20_touch_debug = q20_in_word(p, "debug");
	q20_touch_flipx = q20_in_word(p, "flipx");
	q20_touch_flipy = q20_in_word(p, "flipy");
	q20_touch_swap = q20_in_word(p, "swap");
	q20_touch_may_reset = q20_in_word(p, "reset");
	q20_touch_rawz = q20_in_word(p, "rawz");
	q20_touch_nopressure = q20_in_word(p, "nopressure");
	return 0;
}
early_param("q20_touch", q20_touch_setup);

static int q20_rmi_read(u8 reg, u8 *buf, int len)
{
	return q20_in_i2c_read(&q20_in_gsbi11, Q20_TOUCH_ADDR, reg, buf, len);
}

static int q20_rmi_write(u8 reg, u8 val)
{
	u8 buf[2] = { reg, val };

	return q20_in_i2c_write(&q20_in_gsbi11, Q20_TOUCH_ADDR, buf, 2);
}

static void q20_touch_report(int slot, bool down, int x, int y, int z, int w)
{
	input_mt_slot(q20_touch_input, slot);
	input_mt_report_slot_state(q20_touch_input, MT_TOOL_FINGER, down);
	if (!down)
		return;
	if (q20_touch_flipx)
		x = q20_touch_max_x - x;
	if (q20_touch_flipy)
		y = q20_touch_max_y - y;
	input_report_abs(q20_touch_input, ABS_MT_POSITION_X,
			 q20_touch_swap ? y : x);
	input_report_abs(q20_touch_input, ABS_MT_POSITION_Y,
			 q20_touch_swap ? x : y);
	if (!z)
		q20_touch_zero_z++;
	if (!q20_touch_nopressure)
		input_report_abs(q20_touch_input, ABS_MT_PRESSURE,
				 q20_touch_rawz ? z : max(z, 1));
	input_report_abs(q20_touch_input, ABS_MT_TOUCH_MAJOR, w);
	if (q20_touch_debug && q20_touch_debug_left) {
		q20_touch_debug_left--;
		pr_info("q20: touch: finger %d x %d y %d z %d w %d\n", slot,
			x, y, z, w);
	}
}

/* F11: finger state bits (two per finger), then five bytes per finger. */
static int q20_touch_read_f11(void)
{
	u8 buf[3 + 5 * Q20_TOUCH_FINGERS];
	/* the chip's own finger count decides where the positions start */
	int nstate = (q20_touch_chip_fingers + 3) / 4, i, rc;

	rc = q20_rmi_read(q20_touch_f11.data, buf,
			  nstate + 5 * q20_touch_fingers);
	if (rc)
		return rc;
	for (i = 0; i < q20_touch_fingers; i++) {
		const u8 *d = buf + nstate + 5 * i;
		int st = (buf[i / 4] >> (2 * (i % 4))) & 3;

		q20_touch_report(i, st != 0,
				 (d[0] << 4) | (d[2] & 0xf),
				 (d[1] << 4) | (d[2] >> 4),
				 d[4], max(d[3] & 0xf, d[3] >> 4));
	}
	input_sync(q20_touch_input);
	return 0;
}

/*
 * F12 data1: eight bytes per object (type, x, y, z, wx, wy).  The first
 * reports are read for every object the chip has and logged raw; after that
 * only the objects that are reported are read.
 */
static int q20_touch_read_f12(u8 status)
{
	u8 buf[8 * Q20_TOUCH_OBJECTS_MAX];
	bool raw = q20_touch_log_raw > 0;
	int n = raw ? q20_touch_chip_objects : q20_touch_fingers;
	int i, rc, present = 0, first = -1;

	rc = q20_rmi_read(q20_touch_f12.data + q20_touch_data1_off, buf,
			  8 * n);
	if (rc)
		return rc;
	for (i = 0; i < n; i++) {
		u8 type = buf[8 * i];

		if (i < q20_touch_fingers)
			q20_touch_types[type < 7 ? type : 7]++;
		if (!type)
			continue;
		present++;
		if (first < 0)
			first = i;
	}
	if (!present)
		q20_touch_empty++;
	memcpy(q20_touch_last_obj, buf + 8 * (first < 0 ? 0 : first), 8);
	if (raw) {
		char types[3 * Q20_TOUCH_OBJECTS_MAX + 1], obj[3 * 8 + 1];
		u8 t[Q20_TOUCH_OBJECTS_MAX];

		q20_touch_log_raw--;
		for (i = 0; i < n; i++)
			t[i] = buf[8 * i];
		pr_info("q20: touch: report %lu: interrupt status 0x%02x, object types %s, object %d: %s\n",
			q20_touch_reports + 1, status,
			q20_in_hex(types, sizeof(types), t, n),
			first < 0 ? 0 : first,
			q20_in_hex(obj, sizeof(obj), q20_touch_last_obj, 8));
	}
	if (present != q20_touch_last_present || !(q20_touch_reports & 31)) {
		char obj[3 * 8 + 1];

		q20_in_trace("touch report %lu st %02x: %d object(s), [%d] %s",
			     q20_touch_reports + 1, status, present,
			     first < 0 ? 0 : first,
			     q20_in_hex(obj, sizeof(obj), q20_touch_last_obj,
					8));
		q20_touch_last_present = present;
	}
	for (i = 0; i < q20_touch_fingers; i++) {
		const u8 *d = buf + 8 * i;

		/* 1 finger, 2 stylus, 6 gloved finger; 3 is a palm */
		q20_touch_report(i, d[0] == 1 || d[0] == 2 || d[0] == 6,
				 d[1] | (d[2] << 8), d[3] | (d[4] << 8),
				 d[5], max(d[6], d[7]));
	}
	input_sync(q20_touch_input);
	return 0;
}

/*
 * The F01 bit of the interrupt status: the device status changed.  A chip
 * that reports "unconfigured" has been reset behind our back; the control
 * byte written at start is written again (the same single register).
 */
static void q20_touch_f01_event(void)
{
	u8 st = 0;
	int rc = q20_rmi_read(q20_touch_f01.data, &st, 1), rc2 = 0;
	bool reset = !rc && (st & BIT(7)) && q20_touch_f01_ctrl;

	q20_touch_f01_events++;
	if (reset)
		rc2 = q20_rmi_write(q20_touch_f01.ctrl, q20_touch_f01_ctrl);
	q20_in_trace("touch F01 status %02x rc %d%s", st, rc,
		     reset ? " (reset seen, configured again)" : "");
	if (q20_touch_log_f01) {
		q20_touch_log_f01--;
		pr_info("q20: touch: F01 interrupt: device status 0x%02x (read %d)%s\n",
			st, rc, !reset ? "" : rc2 ?
			": the chip was reset; writing the control byte again FAILED" :
			": the chip was reset; control byte written again");
	}
}

/*
 * Serve the chip while its attention line is low: reading the F01 interrupt
 * status releases the line.  Returns false when the chip stopped answering.
 */
static bool q20_touch_service(void)
{
	u8 status[4];
	int n = (q20_touch_nsrc + 7) / 8, loops, rc = 0;
	struct q20_rmi_fn *f = q20_touch_f12.present ? &q20_touch_f12 :
						       &q20_touch_f11;
	unsigned long reports = q20_touch_reports;

	mutex_lock(&q20_touch_lock);
	for (loops = 0; loops < 8 && !q20_in_gpio_level(Q20_TOUCH_ATTN);
	     loops++) {
		int i;

		rc = q20_rmi_read(q20_touch_f01.data + 1, status, n);
		if (rc)
			break;
		q20_touch_last_status = status[0];
		for (i = 0; i < 8; i++)
			if (status[0] & BIT(i))
				q20_touch_src[i]++;
		if (status[q20_touch_f01.irq_first / 8] &
		    BIT(q20_touch_f01.irq_first % 8))
			q20_touch_f01_event();
		if (!(status[f->irq_first / 8] & BIT(f->irq_first % 8))) {
			q20_touch_no2d++;
			if (q20_touch_log_other) {
				q20_touch_log_other--;
				pr_info("q20: touch: interrupt status 0x%02x: not the 2D function (bit %d)\n",
					status[0], f->irq_first);
			}
			continue;
		}
		rc = q20_touch_f12.present ? q20_touch_read_f12(status[0]) :
					     q20_touch_read_f11();
		if (rc)
			break;
		q20_touch_reports++;
	}
	if (rc) {
		if (++q20_touch_fail_run == 50) {
			q20_touch_dead = true;
			pr_err("q20: touch: 50 reads failed in a row (last %d): touch screen stopped\n",
			       rc);
		}
	} else {
		q20_touch_fail_run = 0;
	}
	mutex_unlock(&q20_touch_lock);
	if (q20_touch_reports != reports)
		q20_kbl_touch();
	if (rc)
		msleep(20);	/* a level interrupt would spin otherwise */
	return !q20_touch_dead;
}

/*
 * The line is trusted as BB10 left it.  If it fires while the pin is idle
 * 200 times in a row its polarity or routing is not what was assumed: the
 * interrupt is given up and the pin is polled.
 */
static irqreturn_t q20_touch_thread(int irq, void *data)
{
	q20_touch_irqs++;
	if (q20_in_gpio_level(Q20_TOUCH_ATTN)) {
		if (++q20_touch_spurious >= 200) {
			pr_err("q20: touch: interrupt %d fires with the pin idle: polling instead\n",
			       irq);
			disable_irq_nosync(irq);
			q20_touch_irq = 0;
			queue_delayed_work(q20_in_wq, &q20_touch_work, 0);
		}
		return IRQ_HANDLED;
	}
	q20_touch_spurious = 0;
	if (!q20_touch_service()) {
		disable_irq_nosync(irq);
		return IRQ_HANDLED;
	}
	if (q20_in_storm(&q20_touch_storm,
			 !q20_in_gpio_level(Q20_TOUCH_ATTN))) {
		pr_err("q20: touch: interrupt %d: attention still low after %lu services in a row, %lu interrupts in a second: polling instead\n",
		       irq, q20_touch_storm.stuck_run,
		       q20_touch_storm.in_window);
		disable_irq_nosync(irq);
		q20_touch_irq = 0;
		queue_delayed_work(q20_in_wq, &q20_touch_work, 0);
	}
	return IRQ_HANDLED;
}

static void q20_touch_work_fn(struct work_struct *work)
{
	if (!q20_in_gpio_level(Q20_TOUCH_ATTN)) {
		q20_touch_irqs++;
		if (!q20_touch_service())
			return;
	}
	queue_delayed_work(q20_in_wq, &q20_touch_work,
			   msecs_to_jiffies(Q20_TOUCH_POLL_MS));
}

/* Read and log the page description table of pages 0 to 2. */
static int __init q20_touch_scan_pdt(void)
{
	int page, addr, found = 0, rc;
	u8 e[Q20_RMI_PDT_ENTRY];

	q20_touch_nsrc = 0;
	for (page = 0; page < 3; page++) {
		if (page && q20_rmi_write(Q20_RMI_PAGE_SELECT, page))
			break;
		for (addr = Q20_RMI_PDT_TOP; addr > 0x10;
		     addr -= Q20_RMI_PDT_ENTRY) {
			struct q20_rmi_fn *f = NULL;

			rc = q20_rmi_read(addr, e, sizeof(e));
			if (rc) {
				pr_err("q20: touch: reading the page description table at 0x%02x of page %d failed: %d\n",
				       addr, page, rc);
				if (!page)
					return rc;
				break;
			}
			if (e[5] == 0x00 || e[5] == 0xff)
				break;
			found++;
			pr_info("q20: touch: page %d F%02x: query 0x%02x command 0x%02x control 0x%02x data 0x%02x, version %u, %u interrupt source(s) from bit %d\n",
				page, e[5], e[0], e[1], e[2], e[3],
				(e[4] >> 5) & 3, e[4] & 7, q20_touch_nsrc);
			if (!page && e[5] == 0x01)
				f = &q20_touch_f01;
			else if (!page && e[5] == 0x11)
				f = &q20_touch_f11;
			else if (!page && e[5] == 0x12)
				f = &q20_touch_f12;
			if (f) {
				f->present = true;
				f->query = e[0];
				f->cmd = e[1];
				f->ctrl = e[2];
				f->data = e[3];
				f->version = (e[4] >> 5) & 3;
				f->nsrc = e[4] & 7;
				f->irq_first = q20_touch_nsrc;
			}
			q20_touch_nsrc += e[4] & 7;
		}
	}
	if (found)
		q20_rmi_write(Q20_RMI_PAGE_SELECT, 0);
	if (q20_touch_nsrc > 32)
		q20_touch_nsrc = 32;
	return found ? 0 : -ENODEV;
}

static int __init q20_touch_setup_f11(void)
{
	u8 q[2], c[4];
	int rc;

	rc = q20_rmi_read(q20_touch_f11.query, q, 2);
	if (!rc)
		rc = q20_rmi_read(q20_touch_f11.ctrl + 6, c, 4);
	if (rc)
		return rc;
	q20_touch_fingers = (q[1] & 7) <= 4 ? (q[1] & 7) + 1 : 10;
	q20_touch_chip_fingers = q20_touch_fingers;
	q20_touch_max_x = c[0] | ((c[1] & 0xf) << 8);
	q20_touch_max_y = c[2] | ((c[3] & 0xf) << 8);
	pr_info("q20: touch: F11: query 0x%02x 0x%02x: %d fingers, absolute %d; maximum x %d y %d\n",
		q[0], q[1], q20_touch_fingers, !!(q[1] & BIT(4)),
		q20_touch_max_x, q20_touch_max_y);
	return (q[1] & BIT(4)) ? 0 : -ENODEV;
}

/* As synaptics_rmi4_f12_init() of the Synaptics DSX driver. */
static int __init q20_touch_setup_f12(void)
{
	u8 q5[5], q8[3], c8[4], c23[2], size8 = 0;
	int off8, off23, rc;

	rc = q20_rmi_read(q20_touch_f12.query + 5, q5, sizeof(q5));
	if (!rc)
		rc = q20_rmi_read(q20_touch_f12.query + 7, &size8, 1);
	if (rc)
		return rc;
	memset(q8, 0, sizeof(q8));
	rc = q20_rmi_read(q20_touch_f12.query + 8, q8,
			  min_t(int, max_t(int, size8, 1), sizeof(q8)));
	if (rc)
		return rc;
	off8 = hweight8(q5[1]);
	off23 = off8 + hweight8(q5[2]) + hweight8(q5[3] & 0x7f);
	q20_touch_data1_off = q8[1] & 1;
	rc = q20_rmi_read(q20_touch_f12.ctrl + off8, c8, sizeof(c8));
	if (rc)
		return rc;
	q20_touch_max_x = c8[0] | (c8[1] << 8);
	q20_touch_max_y = c8[2] | (c8[3] << 8);
	q20_touch_fingers = Q20_TOUCH_FINGERS;
	if ((q5[3] & BIT(7)) &&
	    !q20_rmi_read(q20_touch_f12.ctrl + off23, c23, sizeof(c23)) &&
	    c23[1])
		q20_touch_fingers = c23[1];
	q20_touch_chip_objects = min(q20_touch_fingers, Q20_TOUCH_OBJECTS_MAX);
	pr_info("q20: touch: F12: control presence %02x %02x %02x %02x, data presence %02x %02x: control 8 at +%d, control 23 at +%d, data 1 at +%d; %d objects; maximum x %d y %d\n",
		q5[1], q5[2], q5[3], q5[4], q8[1], q8[2], off8, off23,
		q20_touch_data1_off, q20_touch_fingers, q20_touch_max_x,
		q20_touch_max_y);
	return (q8[1] & BIT(1)) ? 0 : -ENODEV;
}

/* F01: identity, state, sleep mode and the interrupt enable of the 2D function. */
static int __init q20_touch_setup_f01(struct q20_rmi_fn *f2d)
{
	u8 q[21], st = 0, c0 = 0, en[4] = { 0, 0, 0, 0 }, want;
	int n = (q20_touch_nsrc + 7) / 8, i, rc;

	rc = q20_rmi_read(q20_touch_f01.query, q, sizeof(q));
	if (!rc)
		rc = q20_rmi_read(q20_touch_f01.data, &st, 1);
	if (!rc)
		rc = q20_rmi_read(q20_touch_f01.ctrl, &c0, 1);
	if (!rc)
		rc = q20_rmi_read(q20_touch_f01.ctrl + 1, en, n);
	if (rc)
		return rc;
	for (i = 0; i < 10; i++)
		q20_touch_product[i] = isprint(q[11 + i]) ? q[11 + i] : '.';
	pr_info("q20: touch: F01 as found: manufacturer %u, product \"%s\", product info %u.%u, status 0x%02x (%s%s code %u), control 0x%02x (sleep mode %u, nosleep %d, configured %d), interrupt enable %02x %02x\n",
		q[0], q20_touch_product, q[2], q[3], st,
		(st & BIT(6)) ? "FLASH PROGRAMMING MODE, " : "",
		(st & BIT(7)) ? "unconfigured," : "configured,", st & 0xf,
		c0, c0 & 3, !!(c0 & BIT(2)), !!(c0 & BIT(7)), en[0], en[1]);
	if (st & BIT(6)) {
		pr_err("q20: touch: the chip is in its boot loader: no touch functions\n");
		return -ENODEV;
	}
	want = (c0 & ~3) | BIT(7);
	q20_touch_f01_ctrl = want;
	if (want != c0) {
		rc = q20_rmi_write(q20_touch_f01.ctrl, want);
		pr_info("q20: touch: F01 control 0x%02x -> 0x%02x (awake, configured): %d\n",
			c0, want, rc);
		if (rc)
			return rc;
	}
	i = f2d->irq_first;
	if (!(en[i / 8] & BIT(i % 8))) {
		rc = q20_rmi_write(q20_touch_f01.ctrl + 1 + i / 8,
				   en[i / 8] | BIT(i % 8));
		pr_info("q20: touch: interrupt enable of F%s was off: switched on: %d\n",
			f2d == &q20_touch_f12 ? "12" : "11", rc);
		if (rc)
			return rc;
	}
	return 0;
}

static ssize_t q20_touch_info_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	char obj[3 * 8 + 1];
	int len;

	len = sprintf(buf, "options %s product \"%s\" function %s fingers %d max_x %d max_y %d flipx %d flipy %d swap %d irq %d attn_level %d irqs %lu reports %lu i2c_xfers %lu i2c_errors %lu%s\n",
		      q20_touch_opts, q20_touch_product,
		      q20_touch_f12.present ? "F12" :
		      q20_touch_f11.present ? "F11" : "none",
		      q20_touch_fingers, q20_touch_max_x, q20_touch_max_y,
		      q20_touch_flipx, q20_touch_flipy, q20_touch_swap,
		      q20_touch_irq, q20_in_gpio_level(Q20_TOUCH_ATTN),
		      q20_touch_irqs, q20_touch_reports,
		      q20_in_gsbi11.xfers, q20_in_gsbi11.errors,
		      q20_touch_dead ? " STOPPED" : "");
	/* second line: what the interrupts were (see q20_touch_src above) */
	len += sprintf(buf + len, "status_bits %lu %lu %lu %lu %lu %lu %lu %lu (2D is bit %d, F01 bit %d) not_2d %lu f01_events %lu empty_reports %lu types %lu %lu %lu %lu %lu %lu %lu %lu stuck %lu last_status %02x last_object %s\n",
		       q20_touch_src[0], q20_touch_src[1], q20_touch_src[2],
		       q20_touch_src[3], q20_touch_src[4], q20_touch_src[5],
		       q20_touch_src[6], q20_touch_src[7],
		       q20_touch_f12.present ? q20_touch_f12.irq_first :
					       q20_touch_f11.irq_first,
		       q20_touch_f01.irq_first, q20_touch_no2d,
		       q20_touch_f01_events, q20_touch_empty,
		       q20_touch_types[0], q20_touch_types[1],
		       q20_touch_types[2], q20_touch_types[3],
		       q20_touch_types[4], q20_touch_types[5],
		       q20_touch_types[6], q20_touch_types[7],
		       q20_touch_storm.stuck, q20_touch_last_status,
		       q20_in_hex(obj, sizeof(obj), q20_touch_last_obj, 8));
	len += sprintf(buf + len, "pressure %s zero_z %lu\n",
		       q20_touch_nopressure ? "not declared (nopressure)" :
		       q20_touch_rawz ? "as the chip gives it (rawz)" :
		       "1 at least while touching", q20_touch_zero_z);
	return len;
}

/* "x", "y", "xy" or "none": which axes are mirrored from now on. */
static ssize_t q20_touch_flip_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	q20_touch_flipx = strchr(buf, 'x') != NULL;
	q20_touch_flipy = strchr(buf, 'y') != NULL;
	return count;
}

static struct device_attribute q20_touch_attrs[] = {
	__ATTR(info, S_IRUGO, q20_touch_info_show, NULL),
	__ATTR(flip, S_IWUSR, NULL, q20_touch_flip_store),
};

static struct platform_device q20_touch_device = {
	.name = "q20-touch",
	.id = -1,
};

static void __init q20_touch_rails_as_found(void)
{
	struct device *bus = bus_find_device_by_name(&platform_bus_type, NULL,
						     Q20_IN_SSBI_BUS_NAME);
	u8 l8 = 0;

	if (!bus || !bus->driver || !dev_get_drvdata(bus)) {
		pr_info("q20: touch: no SSBI bus: the supply L8 was not read\n");
	} else if (msm_ssbi_read(bus, Q20_PM_REG_L8_CTRL, &l8, 1)) {
		pr_info("q20: touch: the supply L8 could not be read\n");
	} else {
		pr_info("q20: touch: supply L8 as found: control 0x%02x (%s; read only)\n",
			l8, (l8 & 0x80) ? "on" : "OFF: the chip will not answer");
	}
	if (bus)
		put_device(bus);
}

static void __init q20_touch_init(void)
{
	struct q20_rmi_fn *f2d;
	struct input_dev *in;
	u32 rcfg;
	int i, rc, rlevel;

	if (!q20_touch_enabled) {
		pr_info("q20: touch: off (q20_touch=on to try the touch screen on GSBI11)\n");
		return;
	}
	q20_touch_rails_as_found();
	rcfg = q20_in_gpio_cfg(Q20_TOUCH_RESET);
	rlevel = q20_in_gpio_level(Q20_TOUCH_RESET);
	pr_info("q20: touch: reset TLMM %d as found: cfg 0x%x level %d%s\n",
		Q20_TOUCH_RESET, rcfg, rlevel,
		rlevel ? "" : " (the chip is held in reset)");
	q20_touch_irq = q20_in_attn_irq("touch", Q20_TOUCH_ATTN,
					Q20_TOUCH_ATTN_SLOT);
	if (q20_touch_poll)
		q20_touch_irq = 0;

	if (!q20_in_bus_up(&q20_in_gsbi11))
		return;

	rc = rlevel ? q20_touch_scan_pdt() : -ENODEV;
	if (rc && q20_touch_may_reset && (rcfg & Q20_IN_CFG_OE)) {
		pr_info("q20: touch: no answer (%d): reset pulse on TLMM %d (q20_touch=...,reset)\n",
			rc, Q20_TOUCH_RESET);
		q20_in_gpio_out(Q20_TOUCH_RESET, 0);
		msleep(20);
		q20_in_gpio_out(Q20_TOUCH_RESET, 1);
		msleep(100);
		memset(&q20_touch_f01, 0, sizeof(q20_touch_f01));
		memset(&q20_touch_f11, 0, sizeof(q20_touch_f11));
		memset(&q20_touch_f12, 0, sizeof(q20_touch_f12));
		rc = q20_touch_scan_pdt();
	}
	if (rc) {
		pr_err("q20: touch: no RMI4 chip answers at 0x%02x (%d)%s: touch screen not started\n",
		       Q20_TOUCH_ADDR, rc,
		       q20_touch_may_reset ? "" :
		       "; q20_touch=on,reset would pulse the reset line");
		return;
	}
	if (!q20_touch_f01.present ||
	    (!q20_touch_f11.present && !q20_touch_f12.present)) {
		pr_err("q20: touch: F01 %d F11 %d F12 %d on page 0: no 2D function to use\n",
		       q20_touch_f01.present, q20_touch_f11.present,
		       q20_touch_f12.present);
		return;
	}
	f2d = q20_touch_f12.present ? &q20_touch_f12 : &q20_touch_f11;
	rc = q20_touch_f12.present ? q20_touch_setup_f12() :
				     q20_touch_setup_f11();
	if (!rc)
		rc = q20_touch_setup_f01(f2d);
	if (rc) {
		pr_err("q20: touch: setting up F01 and the 2D function failed: %d\n",
		       rc);
		return;
	}
	if (q20_touch_fingers > Q20_TOUCH_FINGERS)
		q20_touch_fingers = Q20_TOUCH_FINGERS;
	if (q20_touch_max_x < 100 || q20_touch_max_y < 100) {
		pr_warn("q20: touch: implausible maxima %d x %d: using the stock configuration's %d\n",
			q20_touch_max_x, q20_touch_max_y, Q20_TOUCH_SPEC_MAX);
		q20_touch_max_x = Q20_TOUCH_SPEC_MAX;
		q20_touch_max_y = Q20_TOUCH_SPEC_MAX;
	}

	rc = platform_device_register(&q20_touch_device);
	if (rc) {
		pr_err("q20: touch: device = %d\n", rc);
		return;
	}
	for (i = 0; i < ARRAY_SIZE(q20_touch_attrs); i++)
		if (device_create_file(&q20_touch_device.dev,
				       &q20_touch_attrs[i]))
			pr_err("q20: touch: sysfs file %s failed\n",
			       q20_touch_attrs[i].attr.name);
	in = input_allocate_device();
	if (!in)
		return;
	in->name = "q20-touchscreen";
	in->phys = "q20-touch/input0";
	in->id.bustype = BUS_I2C;
	in->dev.parent = &q20_touch_device.dev;
	__set_bit(EV_ABS, in->evbit);
	__set_bit(INPUT_PROP_DIRECT, in->propbit);
	if (input_mt_init_slots(in, q20_touch_fingers)) {
		input_free_device(in);
		return;
	}
	input_set_abs_params(in, ABS_MT_POSITION_X, 0, q20_touch_swap ?
			     q20_touch_max_y : q20_touch_max_x, 0, 0);
	input_set_abs_params(in, ABS_MT_POSITION_Y, 0, q20_touch_swap ?
			     q20_touch_max_x : q20_touch_max_y, 0, 0);
	if (!q20_touch_nopressure)
		input_set_abs_params(in, ABS_MT_PRESSURE, 0, 255, 0, 0);
	input_set_abs_params(in, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	rc = input_register_device(in);
	if (rc) {
		input_free_device(in);
		pr_err("q20: touch: input device = %d\n", rc);
		return;
	}
	q20_touch_input = in;

	if (q20_touch_irq) {
		rc = request_threaded_irq(q20_touch_irq, NULL,
					  q20_touch_thread,
					  IRQF_TRIGGER_HIGH | IRQF_ONESHOT,
					  "q20-touch", NULL);
		if (rc) {
			pr_err("q20: touch: interrupt %d = %d: polling instead\n",
			       q20_touch_irq, rc);
			q20_touch_irq = 0;
		}
	}
	if (!q20_touch_irq)
		queue_delayed_work(q20_in_wq, &q20_touch_work, 0);
	pr_info("q20: touch: started: \"%s\", %s, %d fingers, %d x %d, %s\n",
		q20_touch_product, q20_touch_f12.present ? "F12" : "F11",
		q20_touch_fingers, q20_touch_max_x, q20_touch_max_y,
		q20_touch_irq ? "interrupt on the direct-connect line" :
		"attention pin polled every 10 ms");
}

/* ======================================================================== */
/* 3. Trackpad: CrucialTec optical joystick                                  */
/* ======================================================================== */

#define Q20_OJ_ADDR		0x3B
#define Q20_OJ_MOTION_N		7
#define Q20_OJ_MOTION_SLOT	8
#define Q20_OJ_SHDN		11
#define Q20_OJ_RESET_N		18
#define Q20_OJ_BURST		0x80	/* register address bit: auto increment */
#define Q20_OJ_REG_PRODUCT	0x00
#define Q20_OJ_REG_MOTION	0x02	/* status, delta a, delta b, squal, shutter hi, lo */
#define Q20_OJ_MOTION_READY	0x80
#define Q20_OJ_MOTION_OVERFLOW	0x10
#define Q20_OJ_REG_SOFT_RESET	0x3A
#define Q20_OJ_REG_SHUTTER_MAX	0x3B
#define Q20_OJ_SHUTTER_MAX	2929	/* the value BB10 configures */
#define Q20_OJ_POLL_MS		10

static char q20_oj_opts[32];
static bool q20_oj_enabled, q20_oj_wake, q20_oj_poll, q20_oj_debug;
static bool q20_oj_swap, q20_oj_invx, q20_oj_invy;	/* against the default */
static DEFINE_MUTEX(q20_oj_lock);
static struct input_dev *q20_oj_input;
static int q20_oj_irq;
static bool q20_oj_dead;
static u8 q20_oj_id[2];
static unsigned long q20_oj_irqs, q20_oj_reports, q20_oj_dropped,
		     q20_oj_fail_run, q20_oj_debug_left = Q20_IN_LOG(30),
		     q20_oj_notready, q20_oj_overflow, q20_oj_reads;
static unsigned int q20_oj_log_raw = Q20_IN_LOG(16);
static u8 q20_oj_last[6];
static void q20_oj_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(q20_oj_work, q20_oj_work_fn);

static int __init q20_oj_setup(char *p)
{
	if (!p)
		return -EINVAL;
	strlcpy(q20_oj_opts, p, sizeof(q20_oj_opts));
	q20_oj_wake = q20_in_word(p, "wake");
	q20_oj_enabled = q20_oj_wake || q20_in_word(p, "on");
	if (!q20_oj_enabled && !q20_in_word(p, "off"))
		return -EINVAL;
	if (q20_in_word(p, "off"))
		q20_oj_enabled = false;
	q20_oj_poll = q20_in_word(p, "poll");
	q20_oj_debug = q20_in_word(p, "debug");
	q20_oj_swap = q20_in_word(p, "swap");
	q20_oj_invx = q20_in_word(p, "invx");
	q20_oj_invy = q20_in_word(p, "invy");
	return 0;
}
early_param("q20_tpad", q20_oj_setup);

static int q20_oj_read(u8 reg, u8 *buf, int len)
{
	return q20_in_i2c_read(&q20_in_gsbi2, Q20_OJ_ADDR, reg | Q20_OJ_BURST,
			       buf, len);
}

static bool q20_oj_service(void)
{
	static const u8 clear[] = { Q20_OJ_REG_MOTION | Q20_OJ_BURST, 0x00 };
	u8 m[6];
	int loops, rc = 0;

	mutex_lock(&q20_oj_lock);
	for (loops = 0; loops < 8 && !q20_in_gpio_level(Q20_OJ_MOTION_N);
	     loops++) {
		rc = q20_oj_read(Q20_OJ_REG_MOTION, m, sizeof(m));
		if (rc)
			break;
		memcpy(q20_oj_last, m, sizeof(m));
		/* the register layout is not verified: the first reads raw */
		if (q20_oj_log_raw || !(q20_oj_reads & 15)) {
			char hex[3 * 6 + 1];

			q20_in_hex(hex, sizeof(hex), m, sizeof(m));
			q20_in_trace("tpad read %lu: %s", q20_oj_reads + 1, hex);
			if (q20_oj_log_raw) {
				q20_oj_log_raw--;
				pr_info("q20: tpad: read %lu with the motion pin low: registers 2-7 = %s\n",
					q20_oj_reads + 1, hex);
			}
		}
		q20_oj_reads++;
		if (m[0] & Q20_OJ_MOTION_OVERFLOW) {
			q20_in_i2c_write(&q20_in_gsbi2, Q20_OJ_ADDR, clear,
					 sizeof(clear));
			q20_oj_dropped++;
			q20_oj_overflow++;
			continue;
		}
		if (!(m[0] & Q20_OJ_MOTION_READY)) {
			q20_oj_notready++;
			break;
		}
		if (((m[4] << 8) | m[5]) > Q20_OJ_SHUTTER_MAX) {
			q20_oj_dropped++;
			continue;
		}
		{
			/*
			 * The sensor is mounted turned.  With x = b, y = -a a
			 * finger moving right moved the pointer down (seen on
			 * the device), so right is a < 0 and x = -a.
			 * With y = -b up and down were the wrong way round
			 * (invy was right), so the
			 * default is x = -a, y = b.
			 */
			int x = -(s8)m[1], y = (s8)m[2];

			if (q20_oj_swap) {
				int t = x;

				x = y;
				y = t;
			}
			if (q20_oj_invx)
				x = -x;
			if (q20_oj_invy)
				y = -y;
			input_report_rel(q20_oj_input, REL_X, x);
			input_report_rel(q20_oj_input, REL_Y, y);
			input_sync(q20_oj_input);
			if (!(q20_oj_reports & 7))
				q20_in_trace("tpad a %d b %d -> x %d y %d",
					     (s8)m[1], (s8)m[2], x, y);
		}
		q20_oj_reports++;
		if (q20_oj_debug && q20_oj_debug_left) {
			q20_oj_debug_left--;
			pr_info("q20: tpad: motion %02x a %d b %d squal %u shutter %u\n",
				m[0], (s8)m[1], (s8)m[2], m[3],
				(m[4] << 8) | m[5]);
		}
	}
	if (rc) {
		if (++q20_oj_fail_run == 50) {
			q20_oj_dead = true;
			pr_err("q20: tpad: 50 reads failed in a row (last %d): trackpad stopped\n",
			       rc);
		}
	} else {
		q20_oj_fail_run = 0;
	}
	mutex_unlock(&q20_oj_lock);
	if (rc)
		msleep(20);
	return !q20_oj_dead;
}

static irqreturn_t q20_oj_thread(int irq, void *data)
{
	q20_oj_irqs++;
	if (q20_in_gpio_level(Q20_OJ_MOTION_N)) {
		if (++q20_oj_spurious >= 200) {
			pr_err("q20: tpad: interrupt %d fires with the pin idle: polling instead\n",
			       irq);
			disable_irq_nosync(irq);
			q20_oj_irq = 0;
			queue_delayed_work(q20_in_wq, &q20_oj_work, 0);
		}
		return IRQ_HANDLED;
	}
	q20_oj_spurious = 0;
	if (!q20_oj_service()) {
		disable_irq_nosync(irq);
		return IRQ_HANDLED;
	}
	if (q20_in_storm(&q20_oj_storm, !q20_in_gpio_level(Q20_OJ_MOTION_N))) {
		pr_err("q20: tpad: interrupt %d: motion pin still low after %lu services in a row, %lu interrupts in a second: polling instead\n",
		       irq, q20_oj_storm.stuck_run, q20_oj_storm.in_window);
		disable_irq_nosync(irq);
		q20_oj_irq = 0;
		queue_delayed_work(q20_in_wq, &q20_oj_work, 0);
	}
	return IRQ_HANDLED;
}

static void q20_oj_work_fn(struct work_struct *work)
{
	if (!q20_in_gpio_level(Q20_OJ_MOTION_N)) {
		q20_oj_irqs++;
		if (!q20_oj_service())
			return;
	}
	queue_delayed_work(q20_in_wq, &q20_oj_work,
			   msecs_to_jiffies(Q20_OJ_POLL_MS));
}

static ssize_t q20_oj_info_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	char hex[3 * 6 + 1];

	return sprintf(buf, "options %s product 0x%02x revision 0x%02x irq %d motion_level %d shdn %d reset_n %d irqs %lu reports %lu dropped %lu i2c_xfers %lu i2c_errors %lu%s\nreads %lu not_ready %lu overflow %lu stuck %lu last_read %s\n",
		       q20_oj_opts, q20_oj_id[0], q20_oj_id[1], q20_oj_irq,
		       q20_in_gpio_level(Q20_OJ_MOTION_N),
		       q20_in_gpio_level(Q20_OJ_SHDN),
		       q20_in_gpio_level(Q20_OJ_RESET_N), q20_oj_irqs,
		       q20_oj_reports, q20_oj_dropped, q20_in_gsbi2.xfers,
		       q20_in_gsbi2.errors, q20_oj_dead ? " STOPPED" : "",
		       q20_oj_reads, q20_oj_notready, q20_oj_overflow,
		       q20_oj_storm.stuck,
		       q20_in_hex(hex, sizeof(hex), q20_oj_last, 6));
}

static ssize_t q20_oj_axes_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	return sprintf(buf, "%s%s%s%s(x = %s%s, y = %s%s; a, b = first, second delta)\n",
		       q20_oj_swap ? "swap " : "", q20_oj_invx ? "invx " : "",
		       q20_oj_invy ? "invy " : "",
		       q20_oj_swap || q20_oj_invx || q20_oj_invy ? "" : "none ",
		       q20_oj_invx ? "" : "-",
		       q20_oj_swap ? "b" : "a",
		       q20_oj_invy ? "-" : "",
		       q20_oj_swap ? "a" : "b");
}

static ssize_t q20_oj_axes_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	char words[32], *p;

	strlcpy(words, buf, sizeof(words));
	for (p = words; *p; p++)
		if (*p == ' ' || *p == '\n')
			*p = ',';
	q20_oj_swap = q20_in_word(words, "swap");
	q20_oj_invx = q20_in_word(words, "invx");
	q20_oj_invy = q20_in_word(words, "invy");
	pr_info("q20: tpad: axes: swap %d invx %d invy %d\n", q20_oj_swap,
		q20_oj_invx, q20_oj_invy);
	return count;
}

static struct device_attribute q20_oj_attr =
	__ATTR(info, S_IRUGO, q20_oj_info_show, NULL);
static struct device_attribute q20_oj_axes_attr =
	__ATTR(axes, S_IRUGO | S_IWUSR, q20_oj_axes_show, q20_oj_axes_store);

static struct platform_device q20_oj_device = {
	.name = "q20-trackpad",
	.id = -1,
};

static void __init q20_oj_init(void)
{
	static const u8 reset[] = { Q20_OJ_REG_SOFT_RESET, 0x5a };
	static const u8 limit[] = {
		Q20_OJ_REG_SHUTTER_MAX | Q20_OJ_BURST,
		Q20_OJ_SHUTTER_MAX >> 8, Q20_OJ_SHUTTER_MAX & 0xff
	};
	u32 c_shdn, c_rst;
	int shdn, rst, rc;
	struct input_dev *in;
	u8 stale[3];

	if (!q20_oj_enabled) {
		pr_info("q20: tpad: off (q20_tpad=on to try the trackpad on GSBI2)\n");
		return;
	}
	c_shdn = q20_in_gpio_cfg(Q20_OJ_SHDN);
	c_rst = q20_in_gpio_cfg(Q20_OJ_RESET_N);
	shdn = q20_in_gpio_level(Q20_OJ_SHDN);
	rst = q20_in_gpio_level(Q20_OJ_RESET_N);
	pr_info("q20: tpad: as found: shutdown TLMM %d cfg 0x%x level %d, reset TLMM %d cfg 0x%x level %d: %s\n",
		Q20_OJ_SHDN, c_shdn, shdn, Q20_OJ_RESET_N, c_rst, rst,
		(!shdn && rst) ? "awake" : "shut down");
	q20_oj_irq = q20_in_attn_irq("tpad", Q20_OJ_MOTION_N,
				     Q20_OJ_MOTION_SLOT);
	if (q20_oj_poll)
		q20_oj_irq = 0;
	if (shdn || !rst) {
		if (!q20_oj_wake) {
			pr_info("q20: tpad: BB10 left the trackpad shut down; q20_tpad=wake runs the stock power-up: trackpad not started\n");
			return;
		}
		if (!(c_shdn & Q20_IN_CFG_OE) || !(c_rst & Q20_IN_CFG_OE)) {
			pr_err("q20: tpad: shutdown and reset are not both outputs and this driver does not reconfigure pins: trackpad not started\n");
			return;
		}
	}
	if (!q20_in_bus_up(&q20_in_gsbi2))
		return;
	if (shdn || !rst) {
		/* stock order: SHDN low, 285 ms, RST_N high, 10 ms, soft reset */
		pr_info("q20: tpad: power-up (q20_tpad=wake): TLMM %d -> 0, TLMM %d -> 1, soft reset, shutter limit %d\n",
			Q20_OJ_SHDN, Q20_OJ_RESET_N, Q20_OJ_SHUTTER_MAX);
		q20_in_gpio_out(Q20_OJ_SHDN, 0);
		msleep(285);
		q20_in_gpio_out(Q20_OJ_RESET_N, 1);
		msleep(10);
		rc = q20_in_i2c_write(&q20_in_gsbi2, Q20_OJ_ADDR, reset,
				      sizeof(reset));
		msleep(10);
		if (!rc)
			rc = q20_oj_read(Q20_OJ_REG_MOTION, stale,
					 sizeof(stale));
		if (!rc)
			rc = q20_in_i2c_write(&q20_in_gsbi2, Q20_OJ_ADDR,
					      limit, sizeof(limit));
		if (rc) {
			pr_err("q20: tpad: power-up failed (%d; the supply may be off): trackpad not started\n",
			       rc);
			return;
		}
	}
	rc = q20_oj_read(Q20_OJ_REG_PRODUCT, q20_oj_id, sizeof(q20_oj_id));
	if (rc) {
		pr_err("q20: tpad: no answer at 0x%02x (%d): trackpad not started\n",
		       Q20_OJ_ADDR, rc);
		return;
	}
	pr_info("q20: tpad: registers 0 and 1 (product, revision) 0x%02x 0x%02x\n", q20_oj_id[0],
		q20_oj_id[1]);

	rc = platform_device_register(&q20_oj_device);
	if (rc) {
		pr_err("q20: tpad: device = %d\n", rc);
		return;
	}
	if (device_create_file(&q20_oj_device.dev, &q20_oj_attr) ||
	    device_create_file(&q20_oj_device.dev, &q20_oj_axes_attr))
		pr_err("q20: tpad: sysfs file info or axes failed\n");
	pr_info("q20: tpad: axes: x = %s%s, y = %s%s of the two deltas a, b (q20_tpad=...,swap,invx,invy)\n",
		q20_oj_invx ? "" : "-", q20_oj_swap ? "b" : "a",
		q20_oj_invy ? "-" : "", q20_oj_swap ? "a" : "b");
	in = input_allocate_device();
	if (!in)
		return;
	in->name = "BlackBerry Classic Trackpad";
	in->phys = "q20-trackpad/input0";
	in->id.bustype = BUS_I2C;
	in->dev.parent = &q20_oj_device.dev;
	__set_bit(EV_REL, in->evbit);
	__set_bit(REL_X, in->relbit);
	__set_bit(REL_Y, in->relbit);
	/* Declared so that Android takes it for a cursor device; never sent:
	 * the dome switch is a key of the keypad matrix. */
	__set_bit(EV_KEY, in->evbit);
	__set_bit(BTN_MOUSE, in->keybit);
	rc = input_register_device(in);
	if (rc) {
		input_free_device(in);
		pr_err("q20: tpad: input device = %d\n", rc);
		return;
	}
	q20_oj_input = in;
	if (q20_oj_irq) {
		rc = request_threaded_irq(q20_oj_irq, NULL, q20_oj_thread,
					  IRQF_TRIGGER_HIGH | IRQF_ONESHOT,
					  "q20-trackpad", NULL);
		if (rc) {
			pr_err("q20: tpad: interrupt %d = %d: polling instead\n",
			       q20_oj_irq, rc);
			q20_oj_irq = 0;
		}
	}
	if (!q20_oj_irq)
		queue_delayed_work(q20_in_wq, &q20_oj_work, 0);
	pr_info("q20: tpad: started, %s\n", q20_oj_irq ?
		"interrupt on the direct-connect line" :
		"motion pin polled every 10 ms");
}

/* ======================================================================== */
/* 4. Backlight: the LED current of the LM3585 on GSBI9                      */
/* ======================================================================== */
/*
 * q20_bl=on registers /sys/class/leds/lcd-backlight (0-255), which the
 * lights HAL of the vendor image writes: 0 when Android switches the screen
 * off.  The LM3585 at 0x31 on GSBI9 also makes the panel's bias voltages, so
 * this code writes one thing only, the brightness frame at register 0x0f
 * (ramp, level low, level high, latch), never the enable register 0x01: at
 * level 0 the LEDs carry no current and everything else stays as BB10 left
 * it.  The bus, the address and the registers are the ones BB10's
 * backlight code uses and were not confirmed by measurement, so the
 * chip is first read, and nothing is registered and
 * nothing written unless it answers and shows the bias and the backlight
 * enabled.  Off by default: without q20_bl=on GSBI9 is not touched.
 */
#define Q20_BL_ADDR		0x31
#define Q20_BL_REG_ENABLE	0x01
#define Q20_BL_EN_BIAS		0x07	/* boost, VPOS, VNEG */
#define Q20_BL_EN_LEDS		0x20
#define Q20_BL_REG_FAULT	0x04
#define Q20_BL_REG_FRAME	0x0f
#define Q20_BL_REG_TARGET	0x10	/* 0x10, 0x11: level, 12 bits */
#define Q20_BL_REG_REVISION	0x1f
#define Q20_BL_MAX		4095

static bool q20_bl_enabled;
static int q20_bl_found = -1;		/* the level BB10 left */
static int q20_bl_want, q20_bl_set = -1;
static unsigned long q20_bl_writes, q20_bl_errors;
static unsigned int q20_bl_log = 12;
static void q20_bl_work_fn(struct work_struct *work);
static DECLARE_WORK(q20_bl_work, q20_bl_work_fn);

static int __init q20_bl_setup(char *p)
{
	if (!p)
		return -EINVAL;
	if (!strcmp(p, "on"))
		q20_bl_enabled = true;
	else if (strcmp(p, "off"))
		return -EINVAL;
	return 0;
}
early_param("q20_bl", q20_bl_setup);

static void q20_bl_work_fn(struct work_struct *work)
{
	int b = ACCESS_ONCE(q20_bl_want);
	int level = b * Q20_BL_MAX / 255;
	u8 frame[5] = { Q20_BL_REG_FRAME, 0, level & 0xff, (level >> 8) & 0x0f,
			0x01 };
	int rc;

	if (level == q20_bl_set)
		return;
	rc = q20_in_i2c_write(&q20_in_gsbi9, Q20_BL_ADDR, frame, sizeof(frame));
	q20_bl_writes++;
	if (rc) {
		q20_bl_errors++;
	} else {
		bool was_off = !q20_bl_set;

		q20_bl_set = level;
		if (!level || was_off)
			q20_kbl_screen(level != 0), q20_so_screen(level != 0);
	}
	q20_in_trace("bl %d -> level %d: %d", b, level, rc);
	if (q20_bl_log || rc) {
		if (q20_bl_log)
			q20_bl_log--;
		pr_info("q20: bl: brightness %d -> level %d of %d: %s (%d)\n", b,
			level, Q20_BL_MAX, rc ? "write failed" : "written", rc);
	}
}

static void q20_bl_brightness_set(struct led_classdev *led,
				  enum led_brightness value)
{
	q20_bl_want = value;
	queue_work(q20_in_wq, &q20_bl_work);
}

static struct led_classdev q20_bl_led = {
	.name = "lcd-backlight",
	.max_brightness = 255,
	.brightness_set = q20_bl_brightness_set,
};

static void __init q20_bl_init(void)
{
	u8 rev, en, fault, lvl[2];
	int rc;

	if (!q20_bl_enabled)
		return;
	if (!IS_ENABLED(CONFIG_LEDS_CLASS)) {
		pr_err("q20: bl: no LED class in this kernel\n");
		return;
	}
	if (!q20_in_bus_up(&q20_in_gsbi9))
		return;
	rc = q20_in_i2c_read(&q20_in_gsbi9, Q20_BL_ADDR, Q20_BL_REG_REVISION,
			     &rev, 1);
	if (!rc)
		rc = q20_in_i2c_read(&q20_in_gsbi9, Q20_BL_ADDR,
				     Q20_BL_REG_ENABLE, &en, 1);
	if (!rc)
		rc = q20_in_i2c_read(&q20_in_gsbi9, Q20_BL_ADDR,
				     Q20_BL_REG_FAULT, &fault, 1);
	if (!rc)
		rc = q20_in_i2c_read(&q20_in_gsbi9, Q20_BL_ADDR,
				     Q20_BL_REG_TARGET, lvl, 2);
	if (rc) {
		pr_err("q20: bl: no answer at 0x%02x on GSBI9 (%d): backlight not registered, nothing written\n",
		       Q20_BL_ADDR, rc);
		return;
	}
	q20_bl_found = lvl[0] | ((lvl[1] & 0x0f) << 8);
	pr_info("q20: bl: as found: revision 0x%02x, enable 0x%02x, fault 0x%02x, level %d of %d (0x%02x 0x%02x)\n",
		rev, en, fault, q20_bl_found, Q20_BL_MAX, lvl[0], lvl[1]);
	if ((en & Q20_BL_EN_BIAS) != Q20_BL_EN_BIAS || !(en & Q20_BL_EN_LEDS)) {
		pr_err("q20: bl: the enable register does not show the bias and the backlight on: not the chip as BB10 leaves it, backlight not registered, nothing written\n");
		return;
	}
	q20_bl_set = q20_bl_found;
	q20_bl_want = (q20_bl_found * 255 + Q20_BL_MAX / 2) / Q20_BL_MAX;
	q20_bl_led.brightness = q20_bl_want;
	rc = led_classdev_register(NULL, &q20_bl_led);
	if (rc) {
		pr_err("q20: bl: lcd-backlight = %d\n", rc);
		return;
	}
	pr_info("q20: bl: /sys/class/leds/lcd-backlight registered, brightness %d of 255; only the brightness frame at 0x%02x is ever written\n",
		q20_bl_want, Q20_BL_REG_FRAME);
}

/* ======================================================================== */
/* 5. Keyboard light: the KPDBL block of the PM8922                          */
/* ======================================================================== */
/*
 * The light under the keys is the PMIC's keypad backlight block, SSBI
 * 0x270-0x27F.  This is how BB10's backlight code drives it:
 *
 *   0x27B  bits 1:0 choose the bank 0x270-0x275 show: 0 and 1 the keys,
 *          2 the row above them, 3 not wired here
 *   0x270  b3 sync to the previous bank; bank 0 only: b2 PWM on
 *   0x271  b6 the bank's PWM comes from 0x273 (the ramp bypassed); bank 0
 *          bits 4:0 the high LUT index (0x272 4:0 the low one)
 *   0x273  the PWM value;  0x274 6:5 PWM clock, bank 0 4:0 pre-divider;
 *          0x275 b0 PWM size
 *   0x278  current, bank n: bit n 4 mA, bit n+4 16 mA (0x77: banks 0-2 at
 *          20 mA)
 *   0x27C  5:4 scan frequency, 3:0 the rows scanned
 *   0x27E  b7 the block on; 4:0 with 0x27D the PWM decrement
 *
 *   Switching on: banks 0-3 PWM clock 3, size 0, sync on; scan
 *     frequency 3; pre-divider 1/3; decrement 1/0; LUT 0..31; PWM on;
 *     0x27E b7.  Switching off: PWM clock 0, rows off, PWM off, 0x27E b7 off.
 *   Setting a level: 0x271 b6 and 0x273 of that bank.  A fade runs the
 *     ramp through the LUT with the bypass off and ends with bank 0
 *     selected.
 *
 * Read on the device: handed over with the keys lit 0x278 0x77,
 * 0x27B 0x02, 0x27C 0x33; handed over dark 0x278 0x77, 0x27B 0x00,
 * 0x27C 0x33; BB10 idle and dark, read from QNX, 0x270-0x27F =
 * 08 5f 00 00 0b 00 00 00 00 00 00 00 30 00 04 00: the block off, no
 * current, no rows.  0x27B bits 1:0 are only the bank the HAL touched last
 * (2 after a level was set on bank 2, 0 after a fade), not a light switch.
 *
 * msm_ssbi_read() with a length reads ONE register that many times, not
 * consecutive registers (drivers/platform/msm/ssbi.c; the keypad rows
 * below rely on exactly that), so every read here is one register.
 *
 * q20_kbl=auto|hal[,warm] (default off: the block is not read) and a
 * keyboard mode that writes the PMIC (on, full).  Starting reads and logs
 * 0x278-0x27F and each bank's 0x270-0x275 (0x27B is written for that and
 * put back), and writes nothing else:
 *   block on   0x27E b7 and current on a bank (both handoffs above): the
 *              light is driven by the bank select, bit 6 of 0x271 (set
 *              once) and 0x273 of each bank
 *   block off  the first time the light is to come on, the stock switch-on
 *              order runs once, then 0x278 |= 0x77 (bank 3 left alone) and
 *              0x27C 3:0 = 3, the values of a lit handoff.  ",warm" does
 *              not start the driver in this case and writes nothing.
 * Off is PWM 0 on every bank; the block, the current and the scan stay on.
 * While the block is off, off writes nothing.  0x129 and 0x12A are not near.
 *
 *   auto  on with a key and when the screen comes on, off q20_kbl_secs
 *         seconds (default 5) after the last key, off at once with the
 *         screen (the screen is the lcd-backlight level of section 4).
 *         A touch report counts as a key, at most twice a second, so the
 *         keys are lit before typing starts; q20_kbl_touch=off leaves
 *         touch out
 *   hal   only /sys/class/leds/keyboard-backlight sets it
 *
 * /sys/devices/platform/q20-keypad/kbl exists whenever the keypad does,
 * also when the light was not started: it shows the state, the reason it
 * did not start and the values found; it takes "auto", "hal" (which try to
 * start a driver that did not), "secs=<n>" and "level=<0..255>".
 */
#define Q20_KBL_BANK(n)		(0x270 + (n))	/* 0x270-0x275 of the chosen bank */
#define Q20_KBL_CTRL		0x270
#define Q20_KBL_BYPASS		0x271
#define Q20_KBL_BYPASS_EN	0x40
#define Q20_KBL_LUT_LO		0x272
#define Q20_KBL_PWM		0x273
#define Q20_KBL_CLK		0x274
#define Q20_KBL_SIZE		0x275
#define Q20_KBL_CURRENT		0x278
#define Q20_KBL_SELECT		0x27B
#define Q20_KBL_SCAN		0x27C
#define Q20_KBL_DEC_LO		0x27D
#define Q20_KBL_MODULE		0x27E
#define Q20_KBL_MODULE_EN	0x80
#define Q20_KBL_BANKS		3	/* driven */
#define Q20_KBL_HW_BANKS	4	/* set up by the stock enable */
#define Q20_KBL_LIT_CURRENT	0x77
#define Q20_KBL_LIT_ROWS	0x03
#define Q20_KBL_NREG		8	/* 0x278-0x27F */

enum { Q20_KBL_OFF, Q20_KBL_AUTO, Q20_KBL_HAL };
static int q20_kbl_mode = Q20_KBL_OFF;
static bool q20_kbl_cold_ok = true;	/* false with q20_kbl=<mode>,warm */
static int q20_kbl_secs = 5;
static bool q20_kbl_touch_on = true;	/* q20_kbl_touch=off */
/* jiffies start at INITIAL_JIFFIES: with 0 the first five minutes had no kick */
static unsigned long q20_kbl_touch_next = INITIAL_JIFFIES, q20_kbl_touches;
static bool q20_kbl_ready, q20_kbl_screen_on = true;
static bool q20_kbl_block_on, q20_kbl_found_valid, q20_kbl_led_done;
static const char *q20_kbl_why = "q20_kbl=off";
/* the PWM value of each bank at full brightness: stock 100 % */
static u8 q20_kbl_full[Q20_KBL_BANKS] = { 0xB0, 0x90, 0xB0 };
static u8 q20_kbl_found[Q20_KBL_BANKS];		/* 0x273 of each bank */
static u8 q20_kbl_found_reg[Q20_KBL_NREG];	/* 0x278-0x27F */
static int q20_kbl_level = 255;		/* brightness when on, 0..255 */
static int q20_kbl_want = -1, q20_kbl_now = -1;	/* 0..255, -1 not known */
static unsigned long q20_kbl_last;	/* jiffies of the last key */
static unsigned long q20_kbl_writes, q20_kbl_errors;
static unsigned int q20_kbl_cold_runs;
static unsigned int q20_kbl_log = 16;
static void q20_kbl_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(q20_kbl_work, q20_kbl_work_fn);

static int __init q20_kbl_setup(char *p)
{
	size_t n;

	if (!p)
		return -EINVAL;
	n = strcspn(p, ",");
	if (p[n] && strcmp(p + n + 1, "warm"))
		return -EINVAL;
	if (n == 4 && !strncmp(p, "auto", 4))
		q20_kbl_mode = Q20_KBL_AUTO;
	else if (n == 3 && !strncmp(p, "hal", 3))
		q20_kbl_mode = Q20_KBL_HAL;
	else if (n == 3 && !strncmp(p, "off", 3))
		q20_kbl_mode = Q20_KBL_OFF;
	else
		return -EINVAL;
	q20_kbl_cold_ok = !p[n];
	return 0;
}
early_param("q20_kbl", q20_kbl_setup);

static int __init q20_kbl_secs_setup(char *p)
{
	int v;

	if (!p || kstrtoint(p, 0, &v) || v < 1 || v > 3600)
		return -EINVAL;
	q20_kbl_secs = v;
	return 0;
}
early_param("q20_kbl_secs", q20_kbl_secs_setup);

static int __init q20_kbl_touch_setup(char *p)
{
	if (!p)
		return -EINVAL;
	if (!strcmp(p, "on"))
		q20_kbl_touch_on = true;
	else if (!strcmp(p, "off"))
		q20_kbl_touch_on = false;
	else
		return -EINVAL;
	return 0;
}
early_param("q20_kbl_touch", q20_kbl_touch_setup);

/* One register (q20_kbd_lock held). */
static int q20_kbl_rd(u16 addr, u8 *v)
{
	return q20_kbd_rd(addr, v, 1);
}

/* Read, and write only if the bits under @mask differ. */
static int q20_kbl_mask(u16 addr, u8 mask, u8 val)
{
	u8 v;
	int rc = q20_kbl_rd(addr, &v);

	if (!rc && (v & mask) != (val & mask))
		rc = q20_kbd_wr(addr, (v & ~mask) | (val & mask));
	return rc;
}

/*
 * the switch-on in BB10's order, then the current
 * and the rows of a lit handoff (q20_kbd_lock held).  0x27B is put back.
 */
static int q20_kbl_enable_block(void)
{
	u8 sel;
	int n, rc;

	rc = q20_kbl_rd(Q20_KBL_SELECT, &sel);
	if (rc)
		return rc;
	for (n = 0; n < Q20_KBL_HW_BANKS && !rc; n++) {
		rc = q20_kbd_wr(Q20_KBL_SELECT, (sel & ~3) | n);
		if (!rc)	/* pm_kpdbl_pwm_clk_select(n, 3) */
			rc = q20_kbl_mask(Q20_KBL_CLK, 0x60, 0x60);
		if (!rc)	/* pm_kpdbl_set_pwm_size(n, 0) */
			rc = q20_kbl_mask(Q20_KBL_SIZE, 0x01, 0x00);
		if (!rc)	/* pm_kpdbl_sync_to_prev_bank(n, 1) */
			rc = q20_kbl_mask(Q20_KBL_CTRL, 0x08, 0x08);
	}
	if (!rc)		/* pm_kpdbl_set_scan_frequency(3) */
		rc = q20_kbl_mask(Q20_KBL_SCAN, 0x30, 0x30);
	if (!rc)
		rc = q20_kbd_wr(Q20_KBL_SELECT, sel & ~3);
	if (!rc)		/* pm_kpdbl_pwm_prediv_set(1, 3) */
		rc = q20_kbl_mask(Q20_KBL_CLK, 0x1f, 0x0b);
	if (!rc)		/* pm_kpdbl_set_pwm_dec_val(1, 0) */
		rc = q20_kbl_mask(Q20_KBL_MODULE, 0x1f, 0x04);
	if (!rc)
		rc = q20_kbd_wr(Q20_KBL_DEC_LO, 0x00);
	if (!rc)		/* pm_kpdbl_pwm_lut_index_set(0, 31) */
		rc = q20_kbl_mask(Q20_KBL_BYPASS, 0x1f, 0x1f);
	if (!rc)
		rc = q20_kbl_mask(Q20_KBL_LUT_LO, 0x1f, 0x00);
	if (!rc)		/* pm_kpdbl_pwm_enable(1) */
		rc = q20_kbl_mask(Q20_KBL_CTRL, 0x04, 0x04);
	if (!rc)
		rc = q20_kbl_mask(Q20_KBL_MODULE, Q20_KBL_MODULE_EN,
				  Q20_KBL_MODULE_EN);
	if (!rc)		/* set_max_current(0..2, 20000) */
		rc = q20_kbl_mask(Q20_KBL_CURRENT, Q20_KBL_LIT_CURRENT,
				  Q20_KBL_LIT_CURRENT);
	if (!rc)
		rc = q20_kbl_mask(Q20_KBL_SCAN, 0x0f, Q20_KBL_LIT_ROWS);
	q20_kbd_wr(Q20_KBL_SELECT, sel);
	return rc;
}

/* Write brightness b to the three banks (q20_kbd_lock held). */
static int q20_kbl_write(int b)
{
	u8 sel, v;
	int n, rc;

	if (!q20_kbl_block_on) {
		if (!b)
			return 0;	/* the block is off: dark already */
		if (!q20_kbl_cold_ok)
			return -EPERM;
		rc = q20_kbl_enable_block();
		q20_kbl_cold_runs++;
		pr_info("q20: kbl: block switched on in the stock order (0x27E bit 7, 0x278 |= 0x%02x, rows 0x%x): %s (%d)\n",
			Q20_KBL_LIT_CURRENT, Q20_KBL_LIT_ROWS,
			rc ? "write failed" : "written", rc);
		if (rc) {
			q20_kbl_errors++;
			return rc;
		}
		q20_kbl_block_on = true;
	}
	rc = q20_kbl_rd(Q20_KBL_SELECT, &sel);
	if (rc) {
		q20_kbl_errors++;
		return rc;
	}
	for (n = 0; n < Q20_KBL_BANKS && !rc; n++) {
		rc = q20_kbd_wr(Q20_KBL_SELECT, (sel & ~3) | n);
		if (!rc)
			rc = q20_kbl_rd(Q20_KBL_BYPASS, &v);
		if (!rc && !(v & Q20_KBL_BYPASS_EN))
			rc = q20_kbd_wr(Q20_KBL_BYPASS, v | Q20_KBL_BYPASS_EN);
		if (!rc)
			rc = q20_kbd_wr(Q20_KBL_PWM,
					(b * q20_kbl_full[n] + 127) / 255);
	}
	q20_kbd_wr(Q20_KBL_SELECT, sel);
	q20_kbl_writes++;
	if (rc)
		q20_kbl_errors++;
	return rc;
}

static void q20_kbl_work_fn(struct work_struct *work)
{
	int want, rc;

	mutex_lock(&q20_kbd_lock);
	if (!q20_kbl_ready || q20_kbd_mode < Q20_KBD_ON)
		goto out;
	if (q20_kbl_mode == Q20_KBL_AUTO) {
		unsigned long end = q20_kbl_last + q20_kbl_secs * HZ;

		if (!q20_kbl_screen_on || !time_before(jiffies, end)) {
			q20_kbl_want = 0;
		} else {
			q20_kbl_want = q20_kbl_level;
			queue_delayed_work(q20_in_wq, &q20_kbl_work,
					   end - jiffies + 1);
		}
	}
	want = q20_kbl_want;
	if (want < 0 || want == q20_kbl_now)
		goto out;
	rc = q20_kbl_write(want);
	if (!rc)
		q20_kbl_now = want;
	q20_in_trace("kbl %d: %d", want, rc);
	if (q20_kbl_log || rc) {
		if (q20_kbl_log)
			q20_kbl_log--;
		pr_info("q20: kbl: brightness %d: %s (%d)\n", want,
			rc ? "write failed" : "written", rc);
	}
out:
	mutex_unlock(&q20_kbd_lock);
}

/* A key went down or up (q20_kbd_lock held, on the input work queue). */
static void q20_kbl_activity(void)
{
	if (!q20_kbl_ready || q20_kbl_mode != Q20_KBL_AUTO ||
	    !q20_kbl_screen_on)
		return;
	q20_kbl_last = jiffies;
	if (q20_kbl_now != q20_kbl_level) {
		/* a timer still pending would hold the new request back */
		cancel_delayed_work(&q20_kbl_work);
		queue_delayed_work(q20_in_wq, &q20_kbl_work, 0);
	}
}

/*
 * The touch screen reported: the same as a key, at most twice a second.
 * The caller is the thread of the touch interrupt or, when the pin is
 * polled, the touch work on the input work queue, with q20_touch_lock
 * released.  It takes no lock: like q20_kbl_screen() it notes the time and
 * leaves the rest to q20_kbl_work, so a touch report never waits for the
 * keypad's poll, which holds q20_kbd_lock.
 */
static void q20_kbl_touch(void)
{
	if (!q20_kbl_touch_on || !q20_kbl_ready ||
	    q20_kbl_mode != Q20_KBL_AUTO || !q20_kbl_screen_on ||
	    time_before(jiffies, q20_kbl_touch_next))
		return;
	q20_kbl_touch_next = jiffies + HZ / 2;
	q20_kbl_touches++;
	q20_kbl_last = jiffies;
	/* a timer still pending would hold the new request back */
	cancel_delayed_work(&q20_kbl_work);
	queue_delayed_work(q20_in_wq, &q20_kbl_work, 0);
}

/* The screen's backlight went to 0 or came back (input work queue). */
static void q20_kbl_screen(bool on)
{
	q20_kbl_screen_on = on;
	if (!q20_kbl_ready || q20_kbl_mode != Q20_KBL_AUTO)
		return;
	q20_kbl_last = jiffies;
	cancel_delayed_work(&q20_kbl_work);
	queue_delayed_work(q20_in_wq, &q20_kbl_work, 0);
}

static void q20_kbl_led_set(struct led_classdev *led,
			    enum led_brightness value)
{
	/* in auto the light follows the keys; the value is kept for hal */
	if (q20_kbl_mode != Q20_KBL_HAL)
		return;
	q20_kbl_want = value;
	cancel_delayed_work(&q20_kbl_work);
	queue_delayed_work(q20_in_wq, &q20_kbl_work, 0);
}

static struct led_classdev q20_kbl_led = {
	.name = "keyboard-backlight",
	.max_brightness = 255,
	.brightness_set = q20_kbl_led_set,
};

/*
 * Read the block as BB10 left it and decide (q20_kbd_lock held).  Writes
 * only the bank select, to read the banks, and puts it back.
 */
static int q20_kbl_start(void)
{
	u8 *r = q20_kbl_found_reg, sel, bank[6];
	int i, n, rc = 0;

	if (q20_kbl_ready)
		return 0;
	if (q20_kbl_mode == Q20_KBL_OFF) {
		q20_kbl_why = "q20_kbl=off";
		return -ENODEV;
	}
	if (q20_kbd_mode < Q20_KBD_ON || !q20_kbd_bus) {
		q20_kbl_why = "needs q20_kbd=on or full (the bank select is a PMIC write)";
		pr_err("q20: kbl: %s: not started\n", q20_kbl_why);
		return -ENODEV;
	}
	for (i = 0; i < Q20_KBL_NREG && !rc; i++)
		rc = q20_kbl_rd(Q20_KBL_CURRENT + i, &r[i]);
	if (rc) {
		q20_kbl_why = "reading 0x278-0x27F failed";
		pr_err("q20: kbl: %s (%d): not started\n", q20_kbl_why, rc);
		return rc;
	}
	q20_kbl_found_valid = true;
	pr_info("q20: kbl: as found (one register per read): current 0x278 = 0x%02x, 0x279 = 0x%02x, 0x27A = 0x%02x, select 0x27B = 0x%02x, scan 0x27C = 0x%02x, 0x27D = 0x%02x, module 0x27E = 0x%02x, 0x27F = 0x%02x\n",
		r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
	sel = r[Q20_KBL_SELECT - Q20_KBL_CURRENT];
	for (n = 0; n < Q20_KBL_BANKS && !rc; n++) {
		rc = q20_kbd_wr(Q20_KBL_SELECT, (sel & ~3) | n);
		for (i = 0; i < (int)ARRAY_SIZE(bank) && !rc; i++)
			rc = q20_kbl_rd(Q20_KBL_BANK(i), &bank[i]);
		if (rc)
			break;
		q20_kbl_found[n] = bank[3];
		pr_info("q20: kbl: bank %d as found: 0x270-0x275 = %02x %02x %02x %02x %02x %02x (pwm 0x%02x %s, PWM clock %d)\n",
			n, bank[0], bank[1], bank[2], bank[3], bank[4],
			bank[5], bank[3], bank[1] & Q20_KBL_BYPASS_EN ?
			"taken from 0x273" : "from the ramp", (bank[4] >> 5) & 3);
	}
	q20_kbd_wr(Q20_KBL_SELECT, sel);
	if (rc) {
		q20_kbl_why = "reading the banks failed";
		pr_err("q20: kbl: %s (%d): not started\n", q20_kbl_why, rc);
		return rc;
	}
	q20_kbl_block_on = (r[6] & Q20_KBL_MODULE_EN) &&
			   (r[0] & Q20_KBL_LIT_CURRENT);
	if (!q20_kbl_block_on && !q20_kbl_cold_ok) {
		q20_kbl_why = "the block is off and q20_kbl=...,warm does not switch it on";
		pr_err("q20: kbl: %s: not started, nothing written\n",
		       q20_kbl_why);
		return -EPERM;
	}
	q20_kbl_last = jiffies;
	q20_kbl_ready = true;
	q20_kbl_why = "";
	pr_info("q20: kbl: mode %s, %d s; block %s (%s); writes per bank: select 0x27B, bit 6 of 0x271, pwm 0x273 (full %02x %02x %02x)\n",
		q20_kbl_mode == Q20_KBL_AUTO ? "auto" : "hal", q20_kbl_secs,
		q20_kbl_block_on ? "on" : "off",
		q20_kbl_block_on ? "driven as found" :
		"the stock enable order runs once when the light first comes on",
		q20_kbl_full[0], q20_kbl_full[1], q20_kbl_full[2]);
	return 0;
}

/* After q20_kbl_start() succeeded (no lock held). */
static void q20_kbl_started(void)
{
	if (IS_ENABLED(CONFIG_LEDS_CLASS) && !q20_kbl_led_done) {
		if (led_classdev_register(NULL, &q20_kbl_led))
			pr_err("q20: kbl: no keyboard-backlight LED\n");
		else
			q20_kbl_led_done = true;
	}
	cancel_delayed_work(&q20_kbl_work);
	queue_delayed_work(q20_in_wq, &q20_kbl_work, 0);
}

static ssize_t q20_kbl_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	const u8 *r = q20_kbl_found_reg;

	return sprintf(buf, "%s%s secs=%d touch=%s (%lu) level=%d now %d screen %d block %s, as found 0x278-0x27F %02x %02x %02x %02x %02x %02x %02x %02x%s pwm %02x %02x %02x, full %02x %02x %02x, writes %lu errors %lu cold %u%s%s\n",
		       q20_kbl_mode == Q20_KBL_AUTO ? "auto" :
		       q20_kbl_mode == Q20_KBL_HAL ? "hal" : "off",
		       q20_kbl_cold_ok ? "" : ",warm",
		       q20_kbl_secs, q20_kbl_touch_on ? "on" : "off",
		       q20_kbl_touches, q20_kbl_level, q20_kbl_now,
		       q20_kbl_screen_on, q20_kbl_block_on ? "on" : "off",
		       r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7],
		       q20_kbl_found_valid ? "," : " (not read),",
		       q20_kbl_found[0], q20_kbl_found[1], q20_kbl_found[2],
		       q20_kbl_full[0], q20_kbl_full[1], q20_kbl_full[2],
		       q20_kbl_writes, q20_kbl_errors, q20_kbl_cold_runs,
		       q20_kbl_ready ? "" : " NOT STARTED: ",
		       q20_kbl_ready ? "" : q20_kbl_why);
}

static ssize_t q20_kbl_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	char word[24];
	bool started = false;
	int v, rc = 0;

	strlcpy(word, buf, sizeof(word));
	strim(word);
	mutex_lock(&q20_kbd_lock);
	if (!strcmp(word, "auto") || !strcmp(word, "hal")) {
		q20_kbl_mode = word[0] == 'a' ? Q20_KBL_AUTO : Q20_KBL_HAL;
		if (!q20_kbl_ready) {
			rc = q20_kbl_start();
			started = !rc;
		}
	} else if (!strncmp(word, "secs=", 5) && !kstrtoint(word + 5, 0, &v) &&
		   v >= 1 && v <= 3600) {
		q20_kbl_secs = v;
	} else if (!strncmp(word, "level=", 6) &&
		   !kstrtoint(word + 6, 0, &v) && v >= 0 && v <= 255) {
		q20_kbl_level = v;
	} else {
		mutex_unlock(&q20_kbd_lock);
		return -EINVAL;
	}
	q20_kbl_last = jiffies;
	mutex_unlock(&q20_kbd_lock);
	if (started) {
		q20_kbl_started();
	} else if (q20_kbl_ready) {
		cancel_delayed_work(&q20_kbl_work);
		queue_delayed_work(q20_in_wq, &q20_kbl_work, 0);
	}
	return rc ? rc : count;
}
static struct device_attribute q20_kbl_attr =
	__ATTR(kbl, S_IRUGO | S_IWUSR, q20_kbl_show, q20_kbl_store);

static void __init q20_kbl_init(void)
{
	int rc;

	if (!device_is_registered(&q20_kbd_device.dev)) {
		if (q20_kbl_mode != Q20_KBL_OFF)
			pr_err("q20: kbl: no keypad device (q20_kbd=): not started, no sysfs file\n");
		return;
	}
	/* the file is there whether or not the light starts */
	if (device_create_file(&q20_kbd_device.dev, &q20_kbl_attr))
		pr_err("q20: kbl: sysfs file kbl failed\n");
	if (q20_kbl_mode == Q20_KBL_OFF)
		return;
	mutex_lock(&q20_kbd_lock);
	rc = q20_kbl_start();
	mutex_unlock(&q20_kbd_lock);
	if (!rc)
		q20_kbl_started();
}

/* ======================================================================== */

/*
 * late_initcall: after the SSBI bus of board-q20-tft.c (arch), the i2c-qup
 * driver (arch), the input core (subsys) and evdev.
 */
static int __init q20_input_init(void)
{
	if (!machine_is_bb_classic())
		return 0;
	if (q20_kbd_mode == Q20_KBD_OFF && !q20_touch_enabled &&
	    !q20_oj_enabled && !q20_bl_enabled) {
		pr_info("q20: input: off (q20_kbd=, q20_touch=, q20_tpad=, q20_bl=)\n");
		return 0;
	}
	q20_in_wq = create_singlethread_workqueue("q20_input");
	if (!q20_in_wq) {
		pr_err("q20: input: no workqueue\n");
		return 0;
	}
#ifdef CONFIG_Q20_INPUT_LOG
	if (!proc_create("q20_input_trace", S_IRUSR, NULL, &q20_in_trace_fops))
		pr_err("q20: input: no /proc/q20_input_trace\n");
#endif
	q20_kbd_init();
	q20_touch_init();
	q20_oj_init();
	q20_bl_init();
	q20_kbl_init();
	return 0;
}
late_initcall(q20_input_init);
