// SPDX-License-Identifier: GPL-2.0
/*
 * Silead fingerprint sensors of the Infinix X6815, X6815B, X6815C and X6815D
 *
 * The ioctls, the netlink messages and the timings are those of the stock
 * driver, which the vendor HAL depends on. The fingerprint data itself is
 * read and matched in the secure world.
 */

#define pr_fmt(fmt) "tran_fp: silead: " fmt

#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/netlink.h>
#include <linux/pinctrl/consumer.h>
#include <linux/pm_wakeup.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <net/net_namespace.h>
#include <net/sock.h>

#include "mtk_disp_notify.h"
#include "tran_fp.h"

#define SILFP_VERSION			"v0.3.0"
#define SILFP_WS_TIMEOUT_MS		2500
#define SILFP_RESET_LOW_US		5000
#define SILFP_RESET_HIGH_US		3000

/* commands sent to the HAL */
#define SILFP_NETLINK			30
#define SILFP_NL_MSG_LEN		16
#define SILFP_NL_IRQ			1
#define SILFP_NL_SCR_OFF		2
#define SILFP_NL_SCR_ON			3

#define SILFP_PROC_NAME_LEN		32
#define SILFP_KMAP_NUM			7

struct silfp_dev_init {
	u8 mode;
	u8 bits;
	__le16 delay;
	__le32 speed;
	char dev[16];
	u8 nl_id;
	u8 dma_support;
	__le16 bufsiz;
	__le32 spi_base;
	__le32 reserved[4];
} __packed;
static_assert(sizeof(struct silfp_dev_init) == 48);

struct silfp_key {
	s32 key;
	u32 value;
};

#define SILFP_IOC_MAGIC			's'
#define SILFP_IOC_RESET			_IOW(SILFP_IOC_MAGIC, 10, u8)
#define SILFP_IOC_ENABLE_IRQ		_IOR(SILFP_IOC_MAGIC, 11, u8)
#define SILFP_IOC_DISABLE_IRQ		_IO(SILFP_IOC_MAGIC, 12)
#define SILFP_IOC_WAIT_IRQ		_IOR(SILFP_IOC_MAGIC, 13, u8)
#define SILFP_IOC_CLR_IRQ		_IO(SILFP_IOC_MAGIC, 14)
#define SILFP_IOC_KEY_EVENT		_IOW(SILFP_IOC_MAGIC, 15, struct silfp_key)
#define SILFP_IOC_INIT			_IOR(SILFP_IOC_MAGIC, 16, struct silfp_dev_init)
#define SILFP_IOC_DEINIT		_IO(SILFP_IOC_MAGIC, 17)
#define SILFP_IOC_IRQ_STATUS		_IOR(SILFP_IOC_MAGIC, 18, u8)
#define SILFP_IOC_SCR_STATUS		_IOR(SILFP_IOC_MAGIC, 20, u8)
#define SILFP_IOC_GET_VER		_IOR(SILFP_IOC_MAGIC, 21, char[10])
#define SILFP_IOC_SET_KMAP		_IOW(SILFP_IOC_MAGIC, 22, u16[SILFP_KMAP_NUM])
#define SILFP_IOC_ENABLE_CLK		_IO(SILFP_IOC_MAGIC, 23)
#define SILFP_IOC_DISABLE_CLK		_IO(SILFP_IOC_MAGIC, 24)
#define SILFP_IOC_PKG_SIZE		_IOR(SILFP_IOC_MAGIC, 25, u8)
#define SILFP_IOC_DBG_LEVEL		_IOWR(SILFP_IOC_MAGIC, 26, u8)
#define SILFP_IOC_WAKELOCK		_IOW(SILFP_IOC_MAGIC, 27, u8)
#define SILFP_IOC_PWDN			_IOW(SILFP_IOC_MAGIC, 28, u8)
#define SILFP_IOC_PROC_NODE		_IOW(SILFP_IOC_MAGIC, 29, char[SILFP_PROC_NAME_LEN])
#define SILFP_IOC_SET_FEATURE		_IOW(SILFP_IOC_MAGIC, 30, u8)

#define SILFP_PWDN_POWEROFF		1
#define SILFP_PWDN_FLASH		2
#define SILFP_FEATURE_FLASH_CS		1

#define SILFP_KEY_HEAVY			8
#define SILFP_KEY_LIGHT			9
#define SILFP_KEY_CUSTOM		5
#define SILFP_KEY_CLICK			2

struct silfp {
	struct tran_fp_data *fp;
	struct sock *nl_sock;
	u32 nl_pid;
	struct work_struct irq_work;
	struct completion irq_done;
	struct wakeup_source *ws_hal;
	struct input_dev *input;
	struct proc_dir_entry *proc_entry;
	char proc_name[SILFP_PROC_NAME_LEN + 1];
	u16 kmap[SILFP_KMAP_NUM];
	int inits;
	bool in_reset;
	bool flash_cs;
	bool scr_off;
};

/* used by the netlink socket, which has no pointer of its own */
static struct silfp *g_silfp;

/* direction events 1 to 4 and click, double click, long press */
static const u16 silfp_keys[SILFP_KMAP_NUM] = {
	KEY_UP, KEY_DOWN, KEY_RIGHT, KEY_LEFT, 198, 198, 198,
};

static const u16 silfp_key_caps[] = {
	KEY_HOME, KEY_MENU, KEY_BACK, KEY_POWER, 198, KEY_ENTER, KEY_UP,
	KEY_LEFT, KEY_RIGHT, KEY_DOWN, KEY_WAKEUP, KEY_CAMERA,
};

/* ---------- netlink ---------- */

static void silfp_nl_recv(struct sk_buff *skb)
{
	struct nlmsghdr *nlh = nlmsg_hdr(skb);
	struct silfp *sil = g_silfp;

	if (!sil || skb->len < NLMSG_HDRLEN || nlh->nlmsg_len < NLMSG_HDRLEN ||
	    skb->len < nlh->nlmsg_len)
		return;

	if (nlmsg_len(nlh) >= 3 && !memcmp(nlmsg_data(nlh), "FP", 3))
		WRITE_ONCE(sil->nl_pid, nlh->nlmsg_pid);
}

static void silfp_nl_send(struct silfp *sil, u8 cmd)
{
	u32 pid = READ_ONCE(sil->nl_pid);
	struct nlmsghdr *nlh;
	struct sk_buff *skb;

	if (!sil->nl_sock || !pid)
		return;

	skb = nlmsg_new(SILFP_NL_MSG_LEN, GFP_KERNEL);
	if (!skb)
		return;

	nlh = nlmsg_put(skb, 0, 0, 0, SILFP_NL_MSG_LEN, 0);
	if (!nlh) {
		kfree_skb(skb);
		return;
	}

	memset(nlmsg_data(nlh), 0, SILFP_NL_MSG_LEN);
	*(u8 *)nlmsg_data(nlh) = cmd;
	netlink_unicast(sil->nl_sock, skb, pid, MSG_DONTWAIT);
}

/* ---------- interrupt and display ---------- */

static void silfp_irq_work(struct work_struct *work)
{
	silfp_nl_send(container_of(work, struct silfp, irq_work),
		      SILFP_NL_IRQ);
}

static irqreturn_t silfp_irq(int irq, void *dev_id)
{
	struct tran_fp_data *fp = dev_id;
	struct silfp *sil = fp->vendor_data;

	if (READ_ONCE(sil->in_reset))
		return IRQ_HANDLED;

	__pm_wakeup_event(fp->ws_irq, SILFP_WS_TIMEOUT_MS);
	queue_work(system_highpri_wq, &sil->irq_work);
	complete(&sil->irq_done);

	return IRQ_HANDLED;
}

static int silfp_disp_notify(struct notifier_block *nb, unsigned long event,
			     void *data)
{
	struct tran_fp_data *fp =
		container_of(nb, struct tran_fp_data, disp_notifier);
	struct silfp *sil = fp->vendor_data;

	if (event != MTK_DISP_EVENT_BLANK || !data)
		return 0;

	switch (*(int *)data) {
	case MTK_DISP_BLANK_UNBLANK:
		WRITE_ONCE(sil->scr_off, false);
		silfp_nl_send(sil, SILFP_NL_SCR_ON);
		break;
	case MTK_DISP_BLANK_POWERDOWN:
		WRITE_ONCE(sil->scr_off, true);
		silfp_nl_send(sil, SILFP_NL_SCR_OFF);
		break;
	}

	return 0;
}

/* ---------- /proc/fp_id ---------- */

static int silfp_proc_show(struct seq_file *m, void *v)
{
	struct silfp *sil = m->private;

	seq_puts(m, sil->proc_name);
	return 0;
}

static int silfp_proc_create(struct silfp *sil)
{
	if (!sil->proc_entry)
		sil->proc_entry = proc_create_single_data("fp_id", 0444, NULL,
							  silfp_proc_show, sil);
	return sil->proc_entry ? 0 : -ENOMEM;
}

/* ---------- input ---------- */

static int silfp_input_register(struct silfp *sil)
{
	struct input_dev *input;
	int i, ret;

	input = input_allocate_device();
	if (!input)
		return -ENOMEM;

	input->name = "tran-keys";
	for (i = 0; i < ARRAY_SIZE(silfp_key_caps); i++)
		input_set_capability(input, EV_KEY, silfp_key_caps[i]);
	for (i = 0; i < SILFP_KMAP_NUM; i++)
		if (sil->kmap[i] && sil->kmap[i] < KEY_CNT)
			input_set_capability(input, EV_KEY, sil->kmap[i]);

	ret = input_register_device(input);
	if (ret) {
		input_free_device(input);
		return ret;
	}

	sil->input = input;
	return 0;
}

static void silfp_input_unregister(struct silfp *sil)
{
	if (sil->input)
		input_unregister_device(sil->input);
	sil->input = NULL;
}

static int silfp_key_event(struct silfp *sil, struct silfp_key *ev)
{
	unsigned int code;
	int idx;

	if (!sil->input)
		return -ENODEV;

	if (ev->key == SILFP_KEY_HEAVY || ev->key == SILFP_KEY_LIGHT) {
		ev->value = ev->key == SILFP_KEY_HEAVY;
		ev->key = SILFP_KEY_CUSTOM;
	}

	idx = ev->key - 1;
	if (idx < 0 || idx >= SILFP_KMAP_NUM)
		idx = SILFP_KMAP_NUM - 1;
	code = sil->kmap[idx] ?: silfp_keys[idx];

	if (ev->value == SILFP_KEY_CLICK) {
		input_report_key(sil->input, code, 1);
		input_sync(sil->input);
		input_report_key(sil->input, code, 0);
	} else {
		input_report_key(sil->input, code, !!ev->value);
	}
	input_sync(sil->input);

	return 0;
}

/* ---------- power, reset and life cycle ---------- */

static void silfp_free_irq(struct silfp *sil)
{
	struct tran_fp_data *fp = sil->fp;

	if (!fp->irq_requested)
		return;

	tran_fp_disable_irq(fp);
	irq_set_irq_wake(fp->irq, 0);
	free_irq(fp->irq, fp);
	fp->irq_requested = false;
	cancel_work_sync(&sil->irq_work);
}

static void silfp_power(struct tran_fp_data *fp, bool on)
{
	if (on) {
		tran_fp_power_init(fp, true);
		tran_fp_power_onoff(fp, true);
	} else {
		tran_fp_power_onoff(fp, false);
		tran_fp_power_init(fp, false);
	}
}

static void silfp_reset(struct silfp *sil, u8 delay_ms)
{
	struct tran_fp_data *fp = sil->fp;
	bool drain;

	if (!fp->power_on)
		silfp_power(fp, true);

	/*
	 * The reset toggles the interrupt line. Take that edge while the
	 * handler ignores it, or it is replayed by the next enable_irq().
	 */
	WRITE_ONCE(sil->in_reset, true);
	drain = fp->irq_requested && !fp->irq_enabled;
	if (drain)
		tran_fp_enable_irq(fp);

	if (delay_ms)
		tran_fp_reset_sensor(fp, delay_ms * USEC_PER_MSEC,
				     delay_ms * USEC_PER_MSEC);
	else
		tran_fp_reset_sensor(fp, SILFP_RESET_LOW_US,
				     SILFP_RESET_HIGH_US);

	WRITE_ONCE(sil->in_reset, false);
	if (drain)
		tran_fp_disable_irq(fp);
}

static void silfp_pwdn(struct silfp *sil, u8 mode)
{
	struct tran_fp_data *fp = sil->fp;

	if (mode == SILFP_PWDN_FLASH) {
		silfp_power(fp, false);
		msleep(200);
		silfp_power(fp, true);
	}

	tran_fp_select_reset(fp, false);
	if (sil->flash_cs)
		tran_fp_select_reset(fp, true);

	if (mode == SILFP_PWDN_POWEROFF)
		silfp_power(fp, false);
}

static int silfp_init(struct silfp *sil, void __user *argp)
{
	const struct silfp_dev_init init = {
		.bits = 8,
		.delay = cpu_to_le16(100),
		.speed = cpu_to_le32(8000000),
		.dev = "/dev/spidev0.0",
		.nl_id = SILFP_NETLINK,
		.bufsiz = cpu_to_le16(4096),
		.spi_base = cpu_to_le32(0x1100a000),
		.reserved = { cpu_to_le32(0x0dad1e51) },
	};
	struct tran_fp_data *fp = sil->fp;
	int ret;

	if (!sil->inits) {
		sil->flash_cs = false;
		if (!fp->power_on)
			silfp_power(fp, true);

		if (!fp->irq_requested) {
			ret = request_irq(fp->irq, silfp_irq,
					  IRQF_TRIGGER_RISING, "silfp", fp);
			if (ret) {
				pr_err("failed to request irq %d: %d\n",
				       fp->irq, ret);
				return -ENODEV;
			}
			fp->irq_requested = true;
			fp->irq_enabled = true;
			irq_set_irq_wake(fp->irq, 1);
			tran_fp_disable_irq(fp);
		}

		if (!sil->input) {
			ret = silfp_input_register(sil);
			if (ret) {
				silfp_free_irq(sil);
				return ret;
			}
		}
	}
	sil->inits++;

	if (argp && copy_to_user(argp, &init, sizeof(init)))
		return -EFAULT;

	return 0;
}

static void silfp_deinit(struct silfp *sil)
{
	if (!sil->inits || --sil->inits)
		return;

	silfp_free_irq(sil);
	silfp_input_unregister(sil);
	silfp_power(sil->fp, false);
}

/* ---------- ioctl ---------- */

static long silfp_wait_irq(struct silfp *sil, u8 __user *argp)
{
	int ret = wait_for_completion_interruptible(&sil->irq_done);

	return ret ?: put_user((u8)1, argp);
}

static long silfp_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct tran_fp_data *fp = filp->private_data;
	void __user *argp = (void __user *)arg;
	struct silfp_key key;
	struct silfp *sil;
	u16 kmap[SILFP_KMAP_NUM];
	long ret = 0;
	u8 val = 0;

	if (!fp)
		return -ENODEV;
	sil = fp->vendor_data;

	/* must not block the other commands */
	if (cmd == SILFP_IOC_WAIT_IRQ)
		return silfp_wait_irq(sil, argp);

	mutex_lock(&fp->buf_lock);

	switch (cmd) {
	case SILFP_IOC_INIT:
		ret = silfp_init(sil, argp);
		break;

	case SILFP_IOC_DEINIT:
		silfp_deinit(sil);
		break;

	case SILFP_IOC_RESET:
		if (argp && copy_from_user(&val, argp, sizeof(val)))
			ret = -EFAULT;
		else
			silfp_reset(sil, val);
		break;

	case SILFP_IOC_ENABLE_IRQ:
		tran_fp_enable_irq(fp);
		break;

	case SILFP_IOC_DISABLE_IRQ:
		tran_fp_disable_irq(fp);
		break;

	case SILFP_IOC_CLR_IRQ:
		break;

	case SILFP_IOC_KEY_EVENT:
		if (copy_from_user(&key, argp, sizeof(key)))
			ret = -EFAULT;
		else
			ret = silfp_key_event(sil, &key);
		break;

	case SILFP_IOC_IRQ_STATUS:
		if (gpio_is_valid(fp->irq_gpio))
			val = !!gpio_get_value(fp->irq_gpio);
		ret = put_user(val, (u8 __user *)argp);
		break;

	case SILFP_IOC_SCR_STATUS:
		if (argp)
			ret = put_user((u8)!sil->scr_off, (u8 __user *)argp);
		else
			silfp_nl_send(sil, sil->scr_off ? SILFP_NL_SCR_OFF :
							  SILFP_NL_SCR_ON);
		break;

	case SILFP_IOC_GET_VER:
		if (copy_to_user(argp, SILFP_VERSION, sizeof(SILFP_VERSION)))
			ret = -EFAULT;
		break;

	case SILFP_IOC_SET_KMAP:
		if (copy_from_user(kmap, argp, sizeof(kmap))) {
			ret = -EFAULT;
			break;
		}
		memcpy(sil->kmap, kmap, sizeof(kmap));
		/* the capabilities can only be set before the registration */
		silfp_input_unregister(sil);
		ret = silfp_input_register(sil);
		break;

	case SILFP_IOC_ENABLE_CLK:
		tran_fp_open_clock(fp);
		break;

	case SILFP_IOC_DISABLE_CLK:
		tran_fp_close_clock(fp);
		break;

	case SILFP_IOC_PKG_SIZE:
		if (argp)
			ret = put_user((u8)1, (u8 __user *)argp);
		break;

	case SILFP_IOC_DBG_LEVEL:
		break;

	case SILFP_IOC_WAKELOCK:
		if (copy_from_user(&val, argp, sizeof(val)))
			ret = -EFAULT;
		else if (val)
			__pm_wakeup_event(sil->ws_hal, SILFP_WS_TIMEOUT_MS);
		else
			__pm_relax(sil->ws_hal);
		break;

	case SILFP_IOC_PWDN:
		if (argp && copy_from_user(&val, argp, sizeof(val)))
			ret = -EFAULT;
		else
			silfp_pwdn(sil, val);
		break;

	case SILFP_IOC_PROC_NODE:
		if (argp && copy_from_user(sil->proc_name, argp,
					   SILFP_PROC_NAME_LEN))
			ret = -EFAULT;
		else
			ret = silfp_proc_create(sil);
		break;

	case SILFP_IOC_SET_FEATURE:
		if (!argp)
			break;
		if (copy_from_user(&val, argp, sizeof(val))) {
			ret = -EFAULT;
		} else if (val == SILFP_FEATURE_FLASH_CS) {
			silfp_free_irq(sil);
			tran_fp_select_reset(fp, false);
			sil->flash_cs = true;
		}
		break;

	default:
		/* the stock driver succeeds here too */
		pr_warn("unsupported ioctl 0x%08x\n", cmd);
		break;
	}

	mutex_unlock(&fp->buf_lock);
	return ret;
}

#ifdef CONFIG_COMPAT
static long silfp_compat_ioctl(struct file *filp, unsigned int cmd,
			       unsigned long arg)
{
	return silfp_ioctl(filp, cmd, (unsigned long)compat_ptr(arg));
}
#endif

static const struct file_operations silfp_fops = {
	.owner		= THIS_MODULE,
	.open		= tran_fp_open,
	.release	= tran_fp_release,
	.unlocked_ioctl	= silfp_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl	= silfp_compat_ioctl,
#endif
};

/* ---------- probe ---------- */

static int silfp_read_id(struct tran_fp_data *fp, u32 *id)
{
	struct spi_transfer xfer = {
		.len = 7,
		.bits_per_word = 8,
		.speed_hz = fp->spi->max_speed_hz,
	};
	u8 *buf;
	int ret;

	buf = kzalloc(2 * xfer.len, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	buf[0] = 0xfc;
	xfer.tx_buf = buf;
	xfer.rx_buf = buf + xfer.len;

	tran_fp_reset_sensor(fp, SILFP_RESET_LOW_US, SILFP_RESET_HIGH_US);
	ret = spi_sync_transfer(fp->spi, &xfer, 1);
	if (!ret)
		*id = get_unaligned_le32(buf + xfer.len + 2);
	kfree(buf);

	return ret;
}

static void silfp_free(struct silfp *sil)
{
	g_silfp = NULL;
	if (sil->nl_sock)
		netlink_kernel_release(sil->nl_sock);
	if (sil->proc_entry)
		proc_remove(sil->proc_entry);
	wakeup_source_unregister(sil->ws_hal);
	kfree(sil);
}

/*
 * Returns 0 when the sensor is a Silead one. The caller registers the device
 * node, which gives the HAL access.
 */
int tran_fp_silead_probe(struct tran_fp_data *fp)
{
	struct netlink_kernel_cfg cfg = {
		.input = silfp_nl_recv,
	};
	struct silfp *sil;
	u32 id = 0;
	int ret;

	ret = silfp_read_id(fp, &id);
	if (ret)
		return ret;

	switch (id >> 24) {
	case 0x61:	/* capacitive */
	case 0x72:	/* optical */
		break;
	default:
		pr_info("no sensor, id 0x%08x\n", id);
		return -ENODEV;
	}

	sil = kzalloc(sizeof(*sil), GFP_KERNEL);
	if (!sil)
		return -ENOMEM;

	sil->fp = fp;
	INIT_WORK(&sil->irq_work, silfp_irq_work);
	init_completion(&sil->irq_done);
	sil->ws_hal = wakeup_source_register(NULL, "silfp_wakelock_hal");

	fp->vendor_data = sil;
	fp->fops = &silfp_fops;
	fp->dev_name = "silead_fp";
	fp->disp_notifier.notifier_call = silfp_disp_notify;
	strscpy(fp->vendor_name, "silead_tee", sizeof(fp->vendor_name));
	snprintf(fp->ic_name, sizeof(fp->ic_name), "0x%08x", id);

	g_silfp = sil;
	sil->nl_sock = netlink_kernel_create(&init_net, SILFP_NETLINK, &cfg);
	if (!sil->nl_sock)
		pr_err("failed to create the netlink socket\n");

	pr_info("found sensor 0x%08x\n", id);
	return 0;
}

/* The device node is gone already. */
void tran_fp_silead_remove(struct tran_fp_data *fp)
{
	struct silfp *sil = fp->vendor_data;

	silfp_free_irq(sil);
	silfp_input_unregister(sil);
	silfp_free(sil);
	fp->vendor_data = NULL;
}
