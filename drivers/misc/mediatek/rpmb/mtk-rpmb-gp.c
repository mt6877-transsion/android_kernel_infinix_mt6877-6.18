// SPDX-License-Identifier: GPL-2.0-only
/*
 * RPMB access for the Trustonic TEE
 *
 * The secure RPMB driver prepares and checks the RPMB frames, the kernel only
 * passes them on to the storage device.
 */

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/init.h>
#include <linux/kthread.h>
#include <linux/rpmb.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "mobicore_driver_api.h"

#define RPMB_GP_UUID		{ { 0x07, 0x15 } }
#define RPMB_GP_MAX_FRAMES	16

#define RPMB_GP_OPEN_RETRIES	60
#define RPMB_GP_OPEN_DELAY_MS	2000

/* Commands of the secure driver */
enum rpmb_gp_cmd {
	RPMB_GP_READ_DATA = 1,
	RPMB_GP_GET_WRITE_COUNTER = 2,
	RPMB_GP_WRITE_DATA = 3,
};

/* Memory shared with the secure driver */
struct rpmb_gp_dci {
	u32 cmd;
	u32 cmd_len;
	u32 rsp_len;
	u8 frames[RPMB_GP_MAX_FRAMES * sizeof(struct rpmb_frame)];
	u32 frame_len;
	u16 type;
	u16 addr;
	u16 blks;
	u16 result;
};

struct rpmb_gp {
	struct mc_session_handle session;
	struct rpmb_gp_dci *dci;
	struct rpmb_dev *rdev;
	struct rpmb_frame *req;
	struct rpmb_frame *resp;
};

static int rpmb_gp_match(struct device *dev, const void *data)
{
	return to_rpmb_dev(dev)->descr.type == RPMB_TYPE_UFS;
}

static int rpmb_gp_transfer(struct rpmb_gp *gp, u32 cmd, u16 blks)
{
	unsigned int nreq = 1, nresp = 1;
	u16 type;
	int ret;

	switch (cmd) {
	case RPMB_GP_READ_DATA:
		type = RPMB_READ_DATA;
		nresp = blks;
		break;
	case RPMB_GP_GET_WRITE_COUNTER:
		type = RPMB_GET_WRITE_COUNTER;
		break;
	case RPMB_GP_WRITE_DATA:
		type = RPMB_WRITE_DATA;
		nreq = blks;
		break;
	default:
		return -EOPNOTSUPP;
	}

	if (!nreq || nreq > RPMB_GP_MAX_FRAMES ||
	    !nresp || nresp > RPMB_GP_MAX_FRAMES)
		return -EINVAL;

	/* The first region is registered first */
	if (!gp->rdev)
		gp->rdev = rpmb_dev_find_device(NULL, NULL, rpmb_gp_match);
	if (!gp->rdev)
		return -ENODEV;

	/* Work on copies, the TEE can change the shared memory at any time */
	memcpy(gp->req, gp->dci->frames, nreq * sizeof(*gp->req));
	if (be16_to_cpu(gp->req->req_resp) != type)
		return -EINVAL;

	/* The secure driver leaves the count at 0 as eMMC wants it, UFS needs it */
	if (type == RPMB_READ_DATA)
		gp->req->block_count = cpu_to_be16(blks);

	ret = rpmb_route_frames(gp->rdev, (u8 *)gp->req, nreq * sizeof(*gp->req),
				(u8 *)gp->resp, nresp * sizeof(*gp->resp));
	if (ret)
		return ret < 0 ? ret : -EIO;

	memcpy(gp->dci->frames, gp->resp, nresp * sizeof(*gp->resp));

	return 0;
}

static int rpmb_gp_open_session(struct rpmb_gp *gp)
{
	static const struct mc_uuid_t uuid = RPMB_GP_UUID;
	enum mc_result mc_ret;

	mc_ret = mc_open_device(MC_DEVICE_ID_DEFAULT);
	if (mc_ret != MC_DRV_OK)
		return -ENODEV;

	mc_ret = mc_malloc_wsm(MC_DEVICE_ID_DEFAULT, 0, sizeof(*gp->dci),
			       (u8 **)&gp->dci, 0);
	if (mc_ret != MC_DRV_OK)
		goto err_close_device;

	gp->session.device_id = MC_DEVICE_ID_DEFAULT;
	mc_ret = mc_open_session(&gp->session, &uuid, (u8 *)gp->dci,
				 sizeof(*gp->dci));
	if (mc_ret != MC_DRV_OK)
		goto err_free_wsm;

	return 0;

err_free_wsm:
	mc_free_wsm(MC_DEVICE_ID_DEFAULT, (u8 *)gp->dci);
err_close_device:
	mc_close_device(MC_DEVICE_ID_DEFAULT);
	return -ENODEV;
}

static void rpmb_gp_close_session(struct rpmb_gp *gp)
{
	mc_close_session(&gp->session);
	mc_free_wsm(MC_DEVICE_ID_DEFAULT, (u8 *)gp->dci);
	mc_close_device(MC_DEVICE_ID_DEFAULT);
}

static int rpmb_gp_thread(void *data)
{
	struct rpmb_gp *gp = data;
	int ret, i;

	/* The TEE only takes sessions once its daemon runs in user space */
	for (i = 0; i < RPMB_GP_OPEN_RETRIES; i++) {
		msleep(RPMB_GP_OPEN_DELAY_MS);
		ret = rpmb_gp_open_session(gp);
		if (!ret)
			break;
	}
	if (ret) {
		pr_err("rpmb-gp: no session with the secure RPMB driver\n");
		goto out;
	}

	while (mc_wait_notification(&gp->session, MC_INFINITE_TIMEOUT) ==
	       MC_DRV_OK) {
		u32 cmd = READ_ONCE(gp->dci->cmd);
		u16 blks = READ_ONCE(gp->dci->blks);

		ret = rpmb_gp_transfer(gp, cmd, blks);
		if (ret) {
			pr_err_ratelimited("rpmb-gp: command %u failed: %d\n",
					   cmd, ret);
			/* No valid response, the secure driver sees the error */
			memset(gp->dci->frames, 0, sizeof(struct rpmb_frame));
		}

		if (mc_notify(&gp->session) != MC_DRV_OK)
			break;
	}

	pr_err("rpmb-gp: the session with the secure RPMB driver ended\n");
	rpmb_gp_close_session(gp);
	if (gp->rdev)
		rpmb_dev_put(gp->rdev);
out:
	kfree(gp->resp);
	kfree(gp->req);
	kfree(gp);
	return 0;
}

static int __init rpmb_gp_init(void)
{
	struct task_struct *task;
	struct rpmb_gp *gp;

	gp = kzalloc(sizeof(*gp), GFP_KERNEL);
	if (!gp)
		return -ENOMEM;

	gp->req = kcalloc(RPMB_GP_MAX_FRAMES, sizeof(*gp->req), GFP_KERNEL);
	gp->resp = kcalloc(RPMB_GP_MAX_FRAMES, sizeof(*gp->resp), GFP_KERNEL);
	if (!gp->req || !gp->resp)
		goto err_free;

	task = kthread_run(rpmb_gp_thread, gp, "rpmb_gp");
	if (IS_ERR(task))
		goto err_free;

	return 0;

err_free:
	kfree(gp->resp);
	kfree(gp->req);
	kfree(gp);
	return -ENOMEM;
}
late_initcall(rpmb_gp_init);
