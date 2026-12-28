/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _TRAN_FP_H
#define _TRAN_FP_H

#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/types.h>
#include <linux/wait.h>

struct pinctrl;
struct pinctrl_state;
struct regulator;
struct spi_device;
struct wakeup_source;

struct tran_fp_data {
	struct spi_device *spi;
	struct device_node *of_node;

	/* Regulator (strictly bounded by DTB min/max microvolt) */
	struct regulator *vdd;
	u32 vdd_min_uv;
	u32 vdd_max_uv;
	bool vdd_always_on;
	bool vdd_inited;
	bool power_on;

	/* Pinctrl */
	struct pinctrl *pinctrl;
	struct pinctrl_state *pin_irq;
	struct pinctrl_state *pin_rst_high;
	struct pinctrl_state *pin_rst_low;
	struct pinctrl_state *pin_spi_default;
	struct pinctrl_state *pin_spi_gpio;

	/* GPIOs & IRQ */
	int reset_gpio;
	int irq_gpio;
	int irq;
	bool irq_enabled;
	bool irq_requested;
	int irq_flag;		/* 0=none, 1=irq, 2=blankon */
	int cancel_wait;
	int report_blankon;
	u8 fp_status;		/* 1=screen on, 0=screen off */

	/* Clocks */
	bool clk_enabled;

	/* Sync */
	struct mutex buf_lock;
	struct mutex sysfs_lock;
	int users;
	wait_queue_head_t wq_irq_return;
	struct fasync_struct *async_queue;
	struct wakeup_source *ws_irq;

	/* Display notifier */
	struct notifier_block disp_notifier;
	bool disp_registered;

	/* Miscdev, sysfs, proc */
	struct miscdevice miscdev;
	struct kobject *kobj;
	struct proc_dir_entry *proc_entry;
	const char *dev_name;
	const struct file_operations *fops;
	char vendor_name[32];
	char ic_name[32];

	/* Set by the vendor specific part, when there is one */
	void *vendor_data;
};

int tran_fp_power_init(struct tran_fp_data *fp, bool enable);
int tran_fp_power_onoff(struct tran_fp_data *fp, bool on);
void tran_fp_open_clock(struct tran_fp_data *fp);
void tran_fp_close_clock(struct tran_fp_data *fp);
void tran_fp_select_reset(struct tran_fp_data *fp, bool high);
int tran_fp_reset_sensor(struct tran_fp_data *fp, u32 low_us, u32 high_us);
void tran_fp_enable_irq(struct tran_fp_data *fp);
void tran_fp_disable_irq(struct tran_fp_data *fp);
int tran_fp_open(struct inode *inode, struct file *filp);
int tran_fp_release(struct inode *inode, struct file *filp);

int tran_fp_silead_probe(struct tran_fp_data *fp);
void tran_fp_silead_remove(struct tran_fp_data *fp);

#endif /* _TRAN_FP_H */
