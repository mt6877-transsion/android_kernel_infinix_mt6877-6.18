// SPDX-License-Identifier: GPL-2.0
/*
 * Clear the crash record that the bootloader keeps in SRAM
 *
 * LK looks at the exception type of the last kernel on each start. After a
 * crash it writes a dump and resets the PMIC, which also drops the reboot mode
 * that the kernel asked for. A kernel has to clear the record when it starts,
 * otherwise an old crash counts again on every restart.
 */

#include <linux/align.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/printk.h>

#define RAM_CONSOLE_SIG		0x43474244	/* DBRR */
#define RAM_CONSOLE_TYPE_SRAM	1
#define RAM_CONSOLE_ALIGN	64

struct ram_console_header {
	u32 sig;
	u32 off_pl;
	u32 off_lpl;
	u32 sz_pl;
	u32 off_lk;
	u32 off_llk;
	u32 sz_lk;
	u32 padding[3];
	u32 sz_buffer;
	u32 off_linux;
	u32 filling[4];
};

static int __init ram_console_clear(void)
{
	struct ram_console_header hdr;
	void __iomem *base;
	const u32 *prop;
	u32 start, size, off;
	int len;

	if (!of_chosen)
		return 0;

	/* start, size, type and offset, written by LK in CPU byte order */
	prop = of_get_property(of_chosen, "ram_console", &len);
	if (!prop || len < 3 * sizeof(u32) || prop[2] != RAM_CONSOLE_TYPE_SRAM)
		return 0;
	start = prop[0];
	size = prop[1];
	if (size <= sizeof(hdr))
		return 0;

	base = ioremap_wc(start, size);
	if (!base)
		return -ENOMEM;

	memcpy_fromio(&hdr, base, sizeof(hdr));
	off = hdr.off_llk + ALIGN(hdr.sz_lk, RAM_CONSOLE_ALIGN);
	if (hdr.sig != RAM_CONSOLE_SIG || !hdr.sz_lk || hdr.sz_lk >= size ||
	    hdr.off_llk >= size || off >= size) {
		pr_warn("ram_console: unknown layout, not cleared\n");
		goto out;
	}

	pr_info("ram_console: last exception type %#x\n",
		readl(base + off + sizeof(u32)));
	writel(off, base + offsetof(struct ram_console_header, off_linux));
	writel(size, base + offsetof(struct ram_console_header, sz_buffer));
	memset_io(base + off, 0, size - off);
out:
	iounmap(base);
	return 0;
}
arch_initcall(ram_console_clear);
