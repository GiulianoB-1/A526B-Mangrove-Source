// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2011-2017, The Linux Foundation. All rights reserved.
// Copyright (c) 2018, Linaro Limited

#include <linux/irq.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/interrupt.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/dmaengine.h>
#include <linux/slimbus.h>
#include <linux/btfm-slim-a52.h>
#include <linux/delay.h>
#include <linux/pm_runtime.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/soc/qcom/qmi.h>
#include <linux/remoteproc/qcom_rproc.h>
#include <net/sock.h>
#include "slimbus.h"
#include "a52-ngd-legacy.h"

/* NGD (Non-ported Generic Device) registers */
#define	NGD_CFG			0x0
#define	NGD_CFG_ENABLE		BIT(0)
#define	NGD_CFG_RX_MSGQ_EN	BIT(1)
#define	NGD_CFG_TX_MSGQ_EN	BIT(2)
#define	NGD_STATUS		0x4
#define NGD_LADDR		BIT(1)
#define	NGD_RX_MSGQ_CFG		0x8
#define	NGD_INT_EN		0x10
#define	NGD_INT_RECFG_DONE	BIT(24)
#define	NGD_INT_TX_NACKED_2	BIT(25)
#define	NGD_INT_MSG_BUF_CONTE	BIT(26)
#define	NGD_INT_MSG_TX_INVAL	BIT(27)
#define	NGD_INT_IE_VE_CHG	BIT(28)
#define	NGD_INT_DEV_ERR		BIT(29)
#define	NGD_INT_RX_MSG_RCVD	BIT(30)
#define	NGD_INT_TX_MSG_SENT	BIT(31)
#define	NGD_INT_STAT		0x14
#define	NGD_INT_CLR		0x18
#define DEF_NGD_INT_MASK (NGD_INT_TX_NACKED_2 | NGD_INT_MSG_BUF_CONTE | \
				NGD_INT_MSG_TX_INVAL | NGD_INT_IE_VE_CHG | \
				NGD_INT_DEV_ERR | NGD_INT_TX_MSG_SENT | \
				NGD_INT_RX_MSG_RCVD)

/* Slimbus QMI service */
#define SLIMBUS_QMI_SVC_ID	0x0301
#define SLIMBUS_QMI_SVC_V1	1
#define SLIMBUS_QMI_INS_ID	0
#define SLIMBUS_QMI_SELECT_INSTANCE_REQ_V01	0x0020
#define SLIMBUS_QMI_SELECT_INSTANCE_RESP_V01	0x0020
#define SLIMBUS_QMI_POWER_REQ_V01		0x0021
#define SLIMBUS_QMI_POWER_RESP_V01		0x0021
#define SLIMBUS_QMI_CHECK_FRAMER_STATUS_REQ	0x0022
#define SLIMBUS_QMI_CHECK_FRAMER_STATUS_RESP	0x0022
#define SLIMBUS_QMI_POWER_REQ_MAX_MSG_LEN	14
#define SLIMBUS_QMI_POWER_RESP_MAX_MSG_LEN	7
#define SLIMBUS_QMI_SELECT_INSTANCE_REQ_MAX_MSG_LEN	14
#define SLIMBUS_QMI_SELECT_INSTANCE_RESP_MAX_MSG_LEN	7
#define SLIMBUS_QMI_CHECK_FRAMER_STAT_RESP_MAX_MSG_LEN	7
/* QMI response timeout of 500ms */
#define SLIMBUS_QMI_RESP_TOUT	1000

/* User defined commands */
#define SLIM_USR_MC_GENERIC_ACK	0x25
#define SLIM_USR_MC_MASTER_CAPABILITY	0x0
#define SLIM_USR_MC_REPORT_SATELLITE	0x1
#define SLIM_USR_MC_ADDR_QUERY		0xD
#define SLIM_USR_MC_ADDR_REPLY		0xE
#define SLIM_USR_MC_DEFINE_CHAN		0x20
#define SLIM_USR_MC_DEF_ACT_CHAN	0x21
#define SLIM_USR_MC_CHAN_CTRL		0x23
#define SLIM_USR_MC_RECONFIG_NOW	0x24
#define SLIM_USR_MC_REQ_BW		0x28
#define SLIM_USR_MC_CONNECT_SRC		0x2C
#define SLIM_USR_MC_CONNECT_SINK	0x2D
#define SLIM_USR_MC_DISCONNECT_PORT	0x2E
#define SLIM_USR_MC_REPEAT_CHANGE_VALUE	0x0

#define QCOM_SLIM_NGD_AUTOSUSPEND	MSEC_PER_SEC
#define SLIM_RX_MSGQ_TIMEOUT_VAL	0x10000

#define SLIM_LA_MGR	0xFF
#define SLIM_ROOT_FREQ	24576000
#define LADDR_RETRY	5

/* Per spec.max 40 bytes per received message */
#define SLIM_MSGQ_BUF_LEN	40
#define QCOM_SLIM_NGD_DESC_NUM	32

#define SLIM_MSG_ASM_FIRST_WORD(l, mt, mc, dt, ad) \
		((l) | ((mt) << 5) | ((mc) << 8) | ((dt) << 15) | ((ad) << 16))

#define INIT_MX_RETRIES 10
#define DEF_RETRY_MS	10
#define SAT_MAGIC_LSB	0xD9
#define SAT_MAGIC_MSB	0xC5
#define SAT_MSG_VER	0x1
#define SAT_MSG_PROT	0x1
#define to_ngd(d)	container_of(d, struct qcom_slim_ngd, dev)

struct ngd_reg_offset_data {
	u32 offset, size;
};

static const struct ngd_reg_offset_data ngd_v1_5_offset_info = {
	.offset = 0x1000,
	.size = 0x1000,
};

enum qcom_slim_ngd_state {
	QCOM_SLIM_NGD_CTRL_AWAKE,
	QCOM_SLIM_NGD_CTRL_IDLE,
	QCOM_SLIM_NGD_CTRL_ASLEEP,
	QCOM_SLIM_NGD_CTRL_DOWN,
};

struct qcom_slim_ngd_qmi {
	struct qmi_handle qmi;
	struct sockaddr_qrtr svc_info;
	struct qmi_handle svc_event_hdl;
	struct qmi_response_type_v01 resp;
	struct qmi_handle *handle;
	struct completion qmi_comp;
};

struct qcom_slim_ngd_ctrl;
struct qcom_slim_ngd;

struct qcom_slim_ngd_dma_desc {
	struct dma_async_tx_descriptor *desc;
	struct qcom_slim_ngd_ctrl *ctrl;
	struct completion *comp;
	dma_cookie_t cookie;
	dma_addr_t phys;
	void *base;
};

struct qcom_slim_ngd {
	struct platform_device *pdev;
	void __iomem *base;
	int id;
};

struct qcom_slim_ngd_ctrl {
	struct slim_framer framer;
	struct slim_controller ctrl;
	struct qcom_slim_ngd_qmi qmi;
	struct qcom_slim_ngd *ngd;
	struct device *dev;
	void __iomem *base;
	struct dma_chan *dma_rx_channel;
	struct dma_chan	*dma_tx_channel;
	struct qcom_slim_ngd_dma_desc rx_desc[QCOM_SLIM_NGD_DESC_NUM];
	struct qcom_slim_ngd_dma_desc txdesc[QCOM_SLIM_NGD_DESC_NUM];
	struct completion reconf;
	struct work_struct m_work;
	struct workqueue_struct *mwq;
	spinlock_t tx_buf_lock;
	spinlock_t rx_buf_lock;
	struct mutex a52_tx_lock;
	bool rx_running;
	bool a52_legacy;
	bool a52_power_acked;
	bool a52_lost;
	bool a52_registered;
	struct notifier_block a52_ssr_nb;
	void *a52_ssr_cookie;
	struct mutex a52_power_lock;
	bool a52_irq_armed;
	int a52_irq;
	struct a52_ngd_bam *a52_bam;
	enum qcom_slim_ngd_state state;
	dma_addr_t rx_phys_base;
	dma_addr_t tx_phys_base;
	void *rx_base;
	void *tx_base;
	int tx_tail;
	int tx_head;
	u32 ver;
};

enum slimbus_mode_enum_type_v01 {
	/* To force a 32 bit signed enum. Do not change or use*/
	SLIMBUS_MODE_ENUM_TYPE_MIN_ENUM_VAL_V01 = INT_MIN,
	SLIMBUS_MODE_SATELLITE_V01 = 1,
	SLIMBUS_MODE_MASTER_V01 = 2,
	SLIMBUS_MODE_ENUM_TYPE_MAX_ENUM_VAL_V01 = INT_MAX,
};

enum slimbus_pm_enum_type_v01 {
	/* To force a 32 bit signed enum. Do not change or use*/
	SLIMBUS_PM_ENUM_TYPE_MIN_ENUM_VAL_V01 = INT_MIN,
	SLIMBUS_PM_INACTIVE_V01 = 1,
	SLIMBUS_PM_ACTIVE_V01 = 2,
	SLIMBUS_PM_ENUM_TYPE_MAX_ENUM_VAL_V01 = INT_MAX,
};

enum slimbus_resp_enum_type_v01 {
	SLIMBUS_RESP_ENUM_TYPE_MIN_VAL_V01 = INT_MIN,
	SLIMBUS_RESP_SYNCHRONOUS_V01 = 1,
	SLIMBUS_RESP_ENUM_TYPE_MAX_VAL_V01 = INT_MAX,
};

struct slimbus_select_inst_req_msg_v01 {
	uint32_t instance;
	uint8_t mode_valid;
	enum slimbus_mode_enum_type_v01 mode;
};

struct slimbus_select_inst_resp_msg_v01 {
	struct qmi_response_type_v01 resp;
};

struct slimbus_power_req_msg_v01 {
	enum slimbus_pm_enum_type_v01 pm_req;
	uint8_t resp_type_valid;
	enum slimbus_resp_enum_type_v01 resp_type;
};

struct slimbus_power_resp_msg_v01 {
	struct qmi_response_type_v01 resp;
};

static struct qmi_elem_info slimbus_select_inst_req_msg_v01_ei[] = {
	{
		.data_type  = QMI_UNSIGNED_4_BYTE,
		.elem_len   = 1,
		.elem_size  = sizeof(uint32_t),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x01,
		.offset     = offsetof(struct slimbus_select_inst_req_msg_v01,
				       instance),
		.ei_array   = NULL,
	},
	{
		.data_type  = QMI_OPT_FLAG,
		.elem_len   = 1,
		.elem_size  = sizeof(uint8_t),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x10,
		.offset     = offsetof(struct slimbus_select_inst_req_msg_v01,
				       mode_valid),
		.ei_array   = NULL,
	},
	{
		.data_type  = QMI_UNSIGNED_4_BYTE,
		.elem_len   = 1,
		.elem_size  = sizeof(enum slimbus_mode_enum_type_v01),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x10,
		.offset     = offsetof(struct slimbus_select_inst_req_msg_v01,
				       mode),
		.ei_array   = NULL,
	},
	{
		.data_type  = QMI_EOTI,
		.elem_len   = 0,
		.elem_size  = 0,
		.array_type = NO_ARRAY,
		.tlv_type   = 0x00,
		.offset     = 0,
		.ei_array   = NULL,
	},
};

static struct qmi_elem_info slimbus_select_inst_resp_msg_v01_ei[] = {
	{
		.data_type  = QMI_STRUCT,
		.elem_len   = 1,
		.elem_size  = sizeof(struct qmi_response_type_v01),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x02,
		.offset     = offsetof(struct slimbus_select_inst_resp_msg_v01,
				       resp),
		.ei_array   = qmi_response_type_v01_ei,
	},
	{
		.data_type  = QMI_EOTI,
		.elem_len   = 0,
		.elem_size  = 0,
		.array_type = NO_ARRAY,
		.tlv_type   = 0x00,
		.offset     = 0,
		.ei_array   = NULL,
	},
};

static struct qmi_elem_info slimbus_power_req_msg_v01_ei[] = {
	{
		.data_type  = QMI_UNSIGNED_4_BYTE,
		.elem_len   = 1,
		.elem_size  = sizeof(enum slimbus_pm_enum_type_v01),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x01,
		.offset     = offsetof(struct slimbus_power_req_msg_v01,
				       pm_req),
		.ei_array   = NULL,
	},
	{
		.data_type  = QMI_OPT_FLAG,
		.elem_len   = 1,
		.elem_size  = sizeof(uint8_t),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x10,
		.offset     = offsetof(struct slimbus_power_req_msg_v01,
				       resp_type_valid),
	},
	{
		.data_type  = QMI_SIGNED_4_BYTE_ENUM,
		.elem_len   = 1,
		.elem_size  = sizeof(enum slimbus_resp_enum_type_v01),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x10,
		.offset     = offsetof(struct slimbus_power_req_msg_v01,
				       resp_type),
	},
	{
		.data_type  = QMI_EOTI,
		.elem_len   = 0,
		.elem_size  = 0,
		.array_type = NO_ARRAY,
		.tlv_type   = 0x00,
		.offset     = 0,
		.ei_array   = NULL,
	},
};

static struct qmi_elem_info slimbus_power_resp_msg_v01_ei[] = {
	{
		.data_type  = QMI_STRUCT,
		.elem_len   = 1,
		.elem_size  = sizeof(struct qmi_response_type_v01),
		.array_type = NO_ARRAY,
		.tlv_type   = 0x02,
		.offset     = offsetof(struct slimbus_power_resp_msg_v01, resp),
		.ei_array   = qmi_response_type_v01_ei,
	},
	{
		.data_type  = QMI_EOTI,
		.elem_len   = 0,
		.elem_size  = 0,
		.array_type = NO_ARRAY,
		.tlv_type   = 0x00,
		.offset     = 0,
		.ei_array   = NULL,
	},
};

static int qcom_slim_qmi_send_select_inst_req(struct qcom_slim_ngd_ctrl *ctrl,
				struct slimbus_select_inst_req_msg_v01 *req)
{
	struct slimbus_select_inst_resp_msg_v01 resp = { { 0, 0 } };
	struct qmi_txn txn;
	int rc;

	rc = qmi_txn_init(ctrl->qmi.handle, &txn,
				slimbus_select_inst_resp_msg_v01_ei, &resp);
	if (rc < 0) {
		dev_err(ctrl->dev, "QMI TXN init fail: %d\n", rc);
		return rc;
	}

	rc = qmi_send_request(ctrl->qmi.handle, NULL, &txn,
				SLIMBUS_QMI_SELECT_INSTANCE_REQ_V01,
				SLIMBUS_QMI_SELECT_INSTANCE_REQ_MAX_MSG_LEN,
				slimbus_select_inst_req_msg_v01_ei, req);
	if (rc < 0) {
		dev_err(ctrl->dev, "QMI send req fail %d\n", rc);
		qmi_txn_cancel(&txn);
		return rc;
	}

	rc = qmi_txn_wait(&txn, SLIMBUS_QMI_RESP_TOUT);
	if (rc < 0) {
		dev_err(ctrl->dev, "QMI TXN wait fail: %d\n", rc);
		return rc;
	}
	/* Check the response */
	if (resp.resp.result != QMI_RESULT_SUCCESS_V01) {
		dev_err(ctrl->dev, "QMI request failed 0x%x\n",
			resp.resp.result);
		return -EREMOTEIO;
	}

	return 0;
}

static void qcom_slim_qmi_power_resp_cb(struct qmi_handle *handle,
					struct sockaddr_qrtr *sq,
					struct qmi_txn *txn, const void *data)
{
	struct slimbus_power_resp_msg_v01 *resp;

	resp = (struct slimbus_power_resp_msg_v01 *)data;
	if (resp->resp.result != QMI_RESULT_SUCCESS_V01)
		pr_err("QMI power request failed 0x%x\n",
				resp->resp.result);

	complete(&txn->completion);
}

static int qcom_slim_qmi_send_power_request(struct qcom_slim_ngd_ctrl *ctrl,
					struct slimbus_power_req_msg_v01 *req)
{
	struct slimbus_power_resp_msg_v01 resp = { { 0, 0 } };
	struct qmi_txn txn;
	int rc;

	rc = qmi_txn_init(ctrl->qmi.handle, &txn,
				slimbus_power_resp_msg_v01_ei, &resp);

	rc = qmi_send_request(ctrl->qmi.handle, NULL, &txn,
				SLIMBUS_QMI_POWER_REQ_V01,
				SLIMBUS_QMI_POWER_REQ_MAX_MSG_LEN,
				slimbus_power_req_msg_v01_ei, req);
	if (rc < 0) {
		dev_err(ctrl->dev, "QMI send req fail %d\n", rc);
		qmi_txn_cancel(&txn);
		return rc;
	}

	rc = qmi_txn_wait(&txn, SLIMBUS_QMI_RESP_TOUT);
	if (rc < 0) {
		dev_err(ctrl->dev, "QMI TXN wait fail: %d\n", rc);
		return rc;
	}

	/* Check the response */
	if (resp.resp.result != QMI_RESULT_SUCCESS_V01) {
		dev_err(ctrl->dev, "QMI request failed 0x%x\n",
			resp.resp.result);
		return -EREMOTEIO;
	}

	return 0;
}

static struct qmi_msg_handler qcom_slim_qmi_msg_handlers[] = {
	{
		.type = QMI_RESPONSE,
		.msg_id = SLIMBUS_QMI_POWER_RESP_V01,
		.ei = slimbus_power_resp_msg_v01_ei,
		.decoded_size = sizeof(struct slimbus_power_resp_msg_v01),
		.fn = qcom_slim_qmi_power_resp_cb,
	},
	{}
};

static int qcom_slim_qmi_init(struct qcom_slim_ngd_ctrl *ctrl,
			      bool apps_is_master)
{
	struct slimbus_select_inst_req_msg_v01 req;
	struct qmi_handle *handle;
	int rc;

	handle = devm_kzalloc(ctrl->dev, sizeof(*handle), GFP_KERNEL);
	if (!handle)
		return -ENOMEM;

	rc = qmi_handle_init(handle, SLIMBUS_QMI_POWER_REQ_MAX_MSG_LEN,
				NULL, qcom_slim_qmi_msg_handlers);
	if (rc < 0) {
		dev_err(ctrl->dev, "QMI client init failed: %d\n", rc);
		goto qmi_handle_init_failed;
	}

	rc = kernel_connect(handle->sock,
				(struct sockaddr *)&ctrl->qmi.svc_info,
				sizeof(ctrl->qmi.svc_info), 0);
	if (rc < 0) {
		dev_err(ctrl->dev, "Remote Service connect failed: %d\n", rc);
		goto qmi_connect_to_service_failed;
	}

	/* Instance is 0 based */
	req.instance = (ctrl->ngd->id >> 1);
	req.mode_valid = 1;

	/* Mode indicates the role of the ADSP */
	if (apps_is_master)
		req.mode = SLIMBUS_MODE_SATELLITE_V01;
	else
		req.mode = SLIMBUS_MODE_MASTER_V01;

	ctrl->qmi.handle = handle;

	rc = qcom_slim_qmi_send_select_inst_req(ctrl, &req);
	if (rc) {
		dev_err(ctrl->dev, "failed to select h/w instance\n");
		goto qmi_select_instance_failed;
	}

	return 0;

qmi_select_instance_failed:
	ctrl->qmi.handle = NULL;
qmi_connect_to_service_failed:
	qmi_handle_release(handle);
qmi_handle_init_failed:
	devm_kfree(ctrl->dev, handle);
	return rc;
}

static void qcom_slim_qmi_exit(struct qcom_slim_ngd_ctrl *ctrl)
{
	if (!ctrl->qmi.handle)
		return;

	qmi_handle_release(ctrl->qmi.handle);
	devm_kfree(ctrl->dev, ctrl->qmi.handle);
	ctrl->qmi.handle = NULL;
}

static int qcom_slim_qmi_power_request(struct qcom_slim_ngd_ctrl *ctrl,
				       bool active)
{
	struct slimbus_power_req_msg_v01 req;

	if (active)
		req.pm_req = SLIMBUS_PM_ACTIVE_V01;
	else
		req.pm_req = SLIMBUS_PM_INACTIVE_V01;

	req.resp_type_valid = 0;

	return qcom_slim_qmi_send_power_request(ctrl, &req);
}

static u32 *qcom_slim_ngd_tx_msg_get(struct qcom_slim_ngd_ctrl *ctrl, int len,
				     struct completion *comp)
{
	struct qcom_slim_ngd_dma_desc *desc;
	unsigned long flags;

	spin_lock_irqsave(&ctrl->tx_buf_lock, flags);

	if ((ctrl->tx_tail + 1) % QCOM_SLIM_NGD_DESC_NUM == ctrl->tx_head) {
		spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
		return NULL;
	}
	desc  = &ctrl->txdesc[ctrl->tx_tail];
	desc->base = ctrl->tx_base + ctrl->tx_tail * SLIM_MSGQ_BUF_LEN;
	desc->comp = comp;
	ctrl->tx_tail = (ctrl->tx_tail + 1) % QCOM_SLIM_NGD_DESC_NUM;

	spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);

	return desc->base;
}

static void qcom_slim_ngd_tx_msg_dma_cb(void *args)
{
	struct qcom_slim_ngd_dma_desc *desc = args;
	struct qcom_slim_ngd_ctrl *ctrl = desc->ctrl;
	unsigned long flags;

	spin_lock_irqsave(&ctrl->tx_buf_lock, flags);

	if (desc->comp) {
		complete(desc->comp);
		desc->comp = NULL;
	}

	ctrl->tx_head = (ctrl->tx_head + 1) % QCOM_SLIM_NGD_DESC_NUM;
	spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
}

static int qcom_slim_ngd_tx_msg_post(struct qcom_slim_ngd_ctrl *ctrl,
				     void *buf, int len)
{
	struct qcom_slim_ngd_dma_desc *desc;
	unsigned long flags;
	int index, offset;

	spin_lock_irqsave(&ctrl->tx_buf_lock, flags);
	offset = buf - ctrl->tx_base;
	index = offset/SLIM_MSGQ_BUF_LEN;

	desc = &ctrl->txdesc[index];
	desc->phys = ctrl->tx_phys_base + offset;
	desc->base = ctrl->tx_base + offset;
	desc->ctrl = ctrl;
	len = (len + 3) & 0xfc;

	desc->desc = dmaengine_prep_slave_single(ctrl->dma_tx_channel,
						desc->phys, len,
						DMA_MEM_TO_DEV,
						DMA_PREP_INTERRUPT);
	if (!desc->desc) {
		dev_err(ctrl->dev, "unable to prepare channel\n");
		spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
		return -EINVAL;
	}

	desc->desc->callback = qcom_slim_ngd_tx_msg_dma_cb;
	desc->desc->callback_param = desc;
	desc->desc->cookie = dmaengine_submit(desc->desc);
	if (dma_submit_error(desc->desc->cookie)) {
		int ret = desc->desc->cookie;

		spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
		return ret;
	}
	dma_async_issue_pending(ctrl->dma_tx_channel);
	spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);

	return 0;
}

static void qcom_slim_ngd_rx(struct qcom_slim_ngd_ctrl *ctrl, u8 *buf)
{
	u8 mc, mt, len;

	mt = SLIM_HEADER_GET_MT(buf[0]);
	len = SLIM_HEADER_GET_RL(buf[0]);
	mc = SLIM_HEADER_GET_MC(buf[1]);
	if (ctrl->a52_legacy && (len < 4 || len > SLIM_MSGQ_BUF_LEN))
		return;

	if (mc == SLIM_USR_MC_MASTER_CAPABILITY &&
		mt == SLIM_MSG_MT_SRC_REFERRED_USER)
		queue_work(ctrl->mwq, &ctrl->m_work);

	if (mc == SLIM_MSG_MC_REPLY_INFORMATION ||
	    mc == SLIM_MSG_MC_REPLY_VALUE || (mc == SLIM_USR_MC_ADDR_REPLY &&
	    mt == SLIM_MSG_MT_SRC_REFERRED_USER) ||
		(mc == SLIM_USR_MC_GENERIC_ACK &&
		 mt == SLIM_MSG_MT_SRC_REFERRED_USER)) {
		slim_msg_response(&ctrl->ctrl, &buf[4], buf[3], len - 4);
		pm_runtime_mark_last_busy(ctrl->dev);
	}
}

static void qcom_slim_ngd_rx_msgq_cb(void *args)
{
	struct qcom_slim_ngd_dma_desc *desc = args;
	struct qcom_slim_ngd_ctrl *ctrl = desc->ctrl;

	unsigned long flags;

	if (!READ_ONCE(ctrl->rx_running))
		return;
	qcom_slim_ngd_rx(ctrl, (u8 *)desc->base);
	/* Serialize requeue with teardown; no descriptor may be queued after stop. */
	spin_lock_irqsave(&ctrl->rx_buf_lock, flags);
	if (!ctrl->rx_running)
		goto out;
	/* Add descriptor back to the queue */
	desc->desc = dmaengine_prep_slave_single(ctrl->dma_rx_channel,
					desc->phys, SLIM_MSGQ_BUF_LEN,
					DMA_DEV_TO_MEM,
					DMA_PREP_INTERRUPT);
	if (!desc->desc) {
		dev_err(ctrl->dev, "Unable to prepare rx channel\n");
		goto out;
	}

	desc->desc->callback = qcom_slim_ngd_rx_msgq_cb;
	desc->desc->callback_param = desc;
	desc->desc->cookie = dmaengine_submit(desc->desc);
	if (!dma_submit_error(desc->desc->cookie))
		dma_async_issue_pending(ctrl->dma_rx_channel);
	else
		dev_err(ctrl->dev, "RX descriptor resubmit failed\n");
out:
	spin_unlock_irqrestore(&ctrl->rx_buf_lock, flags);
}

static int qcom_slim_ngd_post_rx_msgq(struct qcom_slim_ngd_ctrl *ctrl)
{
	struct qcom_slim_ngd_dma_desc *desc;
	int i;

	for (i = 0; i < QCOM_SLIM_NGD_DESC_NUM; i++) {
		desc = &ctrl->rx_desc[i];
		desc->phys = ctrl->rx_phys_base + i * SLIM_MSGQ_BUF_LEN;
		desc->ctrl = ctrl;
		desc->base = ctrl->rx_base + i * SLIM_MSGQ_BUF_LEN;
		desc->desc = dmaengine_prep_slave_single(ctrl->dma_rx_channel,
						desc->phys, SLIM_MSGQ_BUF_LEN,
						DMA_DEV_TO_MEM,
						DMA_PREP_INTERRUPT);
		if (!desc->desc) {
			dev_err(ctrl->dev, "Unable to prepare rx channel\n");
			return -EINVAL;
		}

		desc->desc->callback = qcom_slim_ngd_rx_msgq_cb;
		desc->desc->callback_param = desc;
		desc->desc->cookie = dmaengine_submit(desc->desc);
		if (dma_submit_error(desc->desc->cookie))
			return desc->desc->cookie;
	}
	WRITE_ONCE(ctrl->rx_running, true);
	dma_async_issue_pending(ctrl->dma_rx_channel);

	return 0;
}

static int qcom_slim_ngd_exit_dma(struct qcom_slim_ngd_ctrl *ctrl);

static int qcom_slim_ngd_init_rx_msgq(struct qcom_slim_ngd_ctrl *ctrl)
{
	struct device *dev = ctrl->dev;
	int ret, size;

	ctrl->dma_rx_channel = dma_request_chan(dev, "rx");
	if (IS_ERR(ctrl->dma_rx_channel)) {
		dev_err(dev, "Failed to request RX dma channel");
		ret = PTR_ERR(ctrl->dma_rx_channel);
		ctrl->dma_rx_channel = NULL;
		return ret;
	}

	/* Reject any unexpected DMA provider, even if a filter-map name collides. */
	if (ctrl->a52_legacy &&
	    ctrl->dma_rx_channel->device->dev != dev->parent) {
		ret = -EXDEV;
		goto rel_rx;
	}

	size = QCOM_SLIM_NGD_DESC_NUM * SLIM_MSGQ_BUF_LEN;
	/* DMA payload must be mapped in the actual DMA engine's domain. */
	ctrl->rx_base = dma_alloc_coherent(ctrl->dma_rx_channel->device->dev,
					   size, &ctrl->rx_phys_base,
					   GFP_KERNEL);
	if (!ctrl->rx_base) {
		dev_err(dev, "dma_alloc_coherent failed\n");
		ret = -ENOMEM;
		goto rel_rx;
	}

	ret = qcom_slim_ngd_post_rx_msgq(ctrl);
	if (ret) {
		dev_err(dev, "post_rx_msgq() failed 0x%x\n", ret);
		goto rx_post_err;
	}

	return 0;

rx_post_err:
	qcom_slim_ngd_exit_dma(ctrl);
	return ret;
rel_rx:
	dma_release_channel(ctrl->dma_rx_channel);
	ctrl->dma_rx_channel = NULL;
	return ret;
}

static int qcom_slim_ngd_init_tx_msgq(struct qcom_slim_ngd_ctrl *ctrl)
{
	struct device *dev = ctrl->dev;
	unsigned long flags;
	int ret = 0;
	int size;

	ctrl->dma_tx_channel = dma_request_chan(dev, "tx");
	if (IS_ERR(ctrl->dma_tx_channel)) {
		dev_err(dev, "Failed to request TX dma channel");
		ret = PTR_ERR(ctrl->dma_tx_channel);
		ctrl->dma_tx_channel = NULL;
		return ret;
	}

	/* Reject any unexpected DMA provider, even if a filter-map name collides. */
	if (ctrl->a52_legacy &&
	    ctrl->dma_tx_channel->device->dev != dev->parent) {
		ret = -EXDEV;
		goto rel_tx;
	}

	size = ((QCOM_SLIM_NGD_DESC_NUM + 1) * SLIM_MSGQ_BUF_LEN);
	ctrl->tx_base = dma_alloc_coherent(ctrl->dma_tx_channel->device->dev,
					   size, &ctrl->tx_phys_base,
					   GFP_KERNEL);
	if (!ctrl->tx_base) {
		dev_err(dev, "dma_alloc_coherent failed\n");
		ret = -EINVAL;
		goto rel_tx;
	}

	spin_lock_irqsave(&ctrl->tx_buf_lock, flags);
	ctrl->tx_tail = 0;
	ctrl->tx_head = 0;
	spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);

	return 0;
rel_tx:
	dma_release_channel(ctrl->dma_tx_channel);
	ctrl->dma_tx_channel = NULL;
	return ret;
}

static int qcom_slim_ngd_init_dma(struct qcom_slim_ngd_ctrl *ctrl)
{
	int ret = 0;

	ret = qcom_slim_ngd_init_rx_msgq(ctrl);
	if (ret) {
		dev_err(ctrl->dev, "rx dma init failed\n");
		return ret;
	}

	ret = qcom_slim_ngd_init_tx_msgq(ctrl);
	if (ret) {
		dev_err(ctrl->dev, "tx dma init failed\n");
		qcom_slim_ngd_exit_dma(ctrl);
	}

	return ret;
}

static irqreturn_t qcom_slim_ngd_interrupt(int irq, void *d)
{
	struct qcom_slim_ngd_ctrl *ctrl = d;
	void __iomem *base;
	u32 stat;

	/* IRQ may arrive before child creation or after remote power-down. */
	if (!ctrl->ngd || (ctrl->a52_legacy &&
	    (!READ_ONCE(ctrl->a52_power_acked) || READ_ONCE(ctrl->a52_lost))))
		return IRQ_NONE;
	base = ctrl->ngd->base;
	if (!base)
		return IRQ_NONE;
	stat = readl(base + NGD_INT_STAT);

	if ((stat & NGD_INT_MSG_BUF_CONTE) ||
		(stat & NGD_INT_MSG_TX_INVAL) || (stat & NGD_INT_DEV_ERR) ||
		(stat & NGD_INT_TX_NACKED_2)) {
		dev_err(ctrl->dev, "Error Interrupt received 0x%x\n", stat);
	}

	writel(stat, base + NGD_INT_CLR);

	return IRQ_HANDLED;
}

/* A52 T1 needs only real capability, elemental and address messages.
 * Translate connected-port commands only after their ACK protocol is audited.
 * No false success for unsupported stream transactions.
 */
static int qcom_slim_ngd_a52_xfer(struct qcom_slim_ngd_ctrl *ctrl,
				 struct slim_msg_txn *txn)
{
	DECLARE_COMPLETION_ONSTACK(sent);
	u8 packet[SLIM_MSGQ_BUF_LEN] = {};
	u32 header, *pbuf;
	unsigned long flags;
	unsigned int pos = 3, bytes = 0, idx;
	int ret;

	if (txn->dt != SLIM_MSG_DEST_LOGICALADDR)
		return -EOPNOTSUPP;
	if (txn->mt == SLIM_MSG_MT_CORE &&
	    (txn->mc == SLIM_MSG_MC_CONNECT_SOURCE ||
	     txn->mc == SLIM_MSG_MC_CONNECT_SINK ||
	     txn->mc == SLIM_MSG_MC_DISCONNECT_PORT ||
	     (txn->mc >= SLIM_MSG_MC_BEGIN_RECONFIGURATION &&
	      txn->mc <= SLIM_MSG_MC_RECONFIGURE_NOW)))
		return -EOPNOTSUPP;
	/* Remaining length is a five-bit wire field. */
	if (txn->rl < 4 || txn->rl > 32)
		return -EINVAL;
	header = SLIM_MSG_ASM_FIRST_WORD(txn->rl - 1, txn->mt,
					txn->mc, 0, txn->la);
	packet[0] = header;
	packet[1] = header >> 8;
	packet[2] = header >> 16;
	if (slim_tid_txn(txn->mt, txn->mc))
		packet[pos++] = txn->tid;
	if (slim_ec_txn(txn->mt, txn->mc)) {
		packet[pos++] = txn->ec;
		packet[pos++] = txn->ec >> 8;
	}
	if (txn->msg && txn->msg->wbuf)
		bytes = txn->msg->num_bytes;
	if (pos + bytes > sizeof(packet) || pos + bytes != txn->rl - 1)
		return -EINVAL;
	if (bytes)
		memcpy(packet + pos, txn->msg->wbuf, bytes);
	mutex_lock(&ctrl->a52_tx_lock);
	if (READ_ONCE(ctrl->a52_lost) ||
	    !READ_ONCE(ctrl->a52_power_acked) || !ctrl->dma_tx_channel ||
	    !ctrl->tx_base) {
		ret = -EHOSTDOWN;
		goto out;
	}
	pbuf = qcom_slim_ngd_tx_msg_get(ctrl, txn->rl, &sent);
	if (!pbuf) {
		ret = -ENOSPC;
		goto out;
	}
	idx = ((void *)pbuf - ctrl->tx_base) / SLIM_MSGQ_BUF_LEN;
	memcpy(pbuf, packet, sizeof(packet));
	ret = qcom_slim_ngd_tx_msg_post(ctrl, pbuf, txn->rl - 1);
	if (ret) {
		spin_lock_irqsave(&ctrl->tx_buf_lock, flags);
		ctrl->txdesc[idx].comp = NULL;
		ctrl->tx_tail = idx; /* serialized producer, never submitted */
		spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
	} else if (!wait_for_completion_timeout(&sent, HZ)) {
		spin_lock_irqsave(&ctrl->tx_buf_lock, flags);
		if (ctrl->txdesc[idx].comp == &sent)
			ctrl->txdesc[idx].comp = NULL;
		spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
		ret = -ETIMEDOUT;
	}
out:
	mutex_unlock(&ctrl->a52_tx_lock);
	return ret;
}

static int qcom_slim_ngd_xfer_msg(struct slim_controller *sctrl,
				  struct slim_msg_txn *txn)
{
	struct qcom_slim_ngd_ctrl *ctrl = dev_get_drvdata(sctrl->dev);
	DECLARE_COMPLETION_ONSTACK(tx_sent);
	DECLARE_COMPLETION_ONSTACK(done);
	int ret, timeout, i;
	u8 wbuf[SLIM_MSGQ_BUF_LEN];
	u8 rbuf[SLIM_MSGQ_BUF_LEN];
	u32 *pbuf;
	u8 *puc;
	u8 la = txn->la;
	bool usr_msg = false;

	if (ctrl->a52_legacy)
		return qcom_slim_ngd_a52_xfer(ctrl, txn);

	if (txn->mt == SLIM_MSG_MT_CORE &&
		(txn->mc >= SLIM_MSG_MC_BEGIN_RECONFIGURATION &&
		 txn->mc <= SLIM_MSG_MC_RECONFIGURE_NOW))
		return 0;

	if (txn->dt == SLIM_MSG_DEST_ENUMADDR)
		return -EPROTONOSUPPORT;

	if (txn->msg->num_bytes > SLIM_MSGQ_BUF_LEN ||
			txn->rl > SLIM_MSGQ_BUF_LEN) {
		dev_err(ctrl->dev, "msg exceeds HW limit\n");
		return -EINVAL;
	}

	pbuf = qcom_slim_ngd_tx_msg_get(ctrl, txn->rl, &tx_sent);
	if (!pbuf) {
		dev_err(ctrl->dev, "Message buffer unavailable\n");
		return -ENOMEM;
	}

	if (txn->mt == SLIM_MSG_MT_CORE &&
		(txn->mc == SLIM_MSG_MC_CONNECT_SOURCE ||
		txn->mc == SLIM_MSG_MC_CONNECT_SINK ||
		txn->mc == SLIM_MSG_MC_DISCONNECT_PORT)) {
		txn->mt = SLIM_MSG_MT_DEST_REFERRED_USER;
		switch (txn->mc) {
		case SLIM_MSG_MC_CONNECT_SOURCE:
			txn->mc = SLIM_USR_MC_CONNECT_SRC;
			break;
		case SLIM_MSG_MC_CONNECT_SINK:
			txn->mc = SLIM_USR_MC_CONNECT_SINK;
			break;
		case SLIM_MSG_MC_DISCONNECT_PORT:
			txn->mc = SLIM_USR_MC_DISCONNECT_PORT;
			break;
		default:
			return -EINVAL;
		}

		usr_msg = true;
		i = 0;
		wbuf[i++] = txn->la;
		la = SLIM_LA_MGR;
		wbuf[i++] = txn->msg->wbuf[0];
		if (txn->mc != SLIM_USR_MC_DISCONNECT_PORT)
			wbuf[i++] = txn->msg->wbuf[1];

		txn->comp = &done;
		ret = slim_alloc_txn_tid(sctrl, txn);
		if (ret) {
			dev_err(ctrl->dev, "Unable to allocate TID\n");
			return ret;
		}

		wbuf[i++] = txn->tid;

		txn->msg->num_bytes = i;
		txn->msg->wbuf = wbuf;
		txn->msg->rbuf = rbuf;
		txn->rl = txn->msg->num_bytes + 4;
	}

	/* HW expects length field to be excluded */
	txn->rl--;
	puc = (u8 *)pbuf;
	*pbuf = 0;
	if (txn->dt == SLIM_MSG_DEST_LOGICALADDR) {
		*pbuf = SLIM_MSG_ASM_FIRST_WORD(txn->rl, txn->mt, txn->mc, 0,
				la);
		puc += 3;
	} else {
		*pbuf = SLIM_MSG_ASM_FIRST_WORD(txn->rl, txn->mt, txn->mc, 1,
				la);
		puc += 2;
	}

	if (slim_tid_txn(txn->mt, txn->mc))
		*(puc++) = txn->tid;

	if (slim_ec_txn(txn->mt, txn->mc)) {
		*(puc++) = (txn->ec & 0xFF);
		*(puc++) = (txn->ec >> 8) & 0xFF;
	}

	if (txn->msg && txn->msg->wbuf)
		memcpy(puc, txn->msg->wbuf, txn->msg->num_bytes);

	ret = qcom_slim_ngd_tx_msg_post(ctrl, pbuf, txn->rl);
	if (ret) {
		unsigned long flags;
		int index = ((void *)pbuf - ctrl->tx_base) / SLIM_MSGQ_BUF_LEN;

		spin_lock_irqsave(&ctrl->tx_buf_lock, flags);
		if (ctrl->txdesc[index].comp == &tx_sent)
			ctrl->txdesc[index].comp = NULL;
		spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
		return ret;
	}

	timeout = wait_for_completion_timeout(&tx_sent, HZ);
	if (!timeout) {
		unsigned long flags;
		int index = ((void *)pbuf - ctrl->tx_base) / SLIM_MSGQ_BUF_LEN;

		spin_lock_irqsave(&ctrl->tx_buf_lock, flags);
		if (ctrl->txdesc[index].comp == &tx_sent)
			ctrl->txdesc[index].comp = NULL;
		spin_unlock_irqrestore(&ctrl->tx_buf_lock, flags);
		dev_err(sctrl->dev, "TX timed out:MC:0x%x,mt:0x%x", txn->mc,
					txn->mt);
		return -ETIMEDOUT;
	}

	if (usr_msg) {
		timeout = wait_for_completion_timeout(&done, HZ);
		if (!timeout) {
			dev_err(sctrl->dev, "TX timed out:MC:0x%x,mt:0x%x",
				txn->mc, txn->mt);
			return -ETIMEDOUT;
		}
	}

	return 0;
}

static int qcom_slim_ngd_xfer_msg_sync(struct slim_controller *ctrl,
				       struct slim_msg_txn *txn)
{
	DECLARE_COMPLETION_ONSTACK(done);
	int ret, timeout;

	if (ctrl->a52_sync_txn) {
		ret = pm_runtime_get_sync(ctrl->dev);
		if (ret < 0) {
			pm_runtime_put_noidle(ctrl->dev);
			slim_free_txn_tid(ctrl, txn);
			return ret;
		}
		txn->comp = &done;
		txn->a52_reply_status = -ETIMEDOUT;
		ret = qcom_slim_ngd_xfer_msg(ctrl, txn);
		if (!ret && wait_for_completion_timeout(&done, HZ))
			ret = txn->a52_reply_status;
		else if (!ret)
			ret = -ETIMEDOUT;
		slim_free_txn_tid(ctrl, txn);
		txn->comp = NULL;
		pm_runtime_mark_last_busy(ctrl->dev);
		pm_runtime_put_autosuspend(ctrl->dev);
		return ret;
	}

	pm_runtime_get_sync(ctrl->dev);

	txn->comp = &done;

	ret = qcom_slim_ngd_xfer_msg(ctrl, txn);
	if (ret)
		return ret;

	timeout = wait_for_completion_timeout(&done, HZ);
	if (!timeout) {
		dev_err(ctrl->dev, "TX timed out:MC:0x%x,mt:0x%x", txn->mc,
				txn->mt);
		return -ETIMEDOUT;
	}
	return 0;
}

static int qcom_slim_ngd_enable_stream(struct slim_stream_runtime *rt)
{
	struct slim_device *sdev = rt->dev;
	struct slim_controller *ctrl = sdev->ctrl;
	struct slim_val_inf msg =  {0};
	u8 wbuf[SLIM_MSGQ_BUF_LEN];
	u8 rbuf[SLIM_MSGQ_BUF_LEN];
	struct slim_msg_txn txn = {0,};
	int i, ret;

	if (ctrl->a52_sync_txn)
		return -EOPNOTSUPP; /* T2 stream/ACK protocol is not enabled in T1. */
	txn.mt = SLIM_MSG_MT_DEST_REFERRED_USER;
	txn.dt = SLIM_MSG_DEST_LOGICALADDR;
	txn.la = SLIM_LA_MGR;
	txn.ec = 0;
	txn.msg = &msg;
	txn.msg->num_bytes = 0;
	txn.msg->wbuf = wbuf;
	txn.msg->rbuf = rbuf;

	for (i = 0; i < rt->num_ports; i++) {
		struct slim_port *port = &rt->ports[i];

		if (txn.msg->num_bytes == 0) {
			int seg_interval = SLIM_SLOTS_PER_SUPERFRAME/rt->ratem;
			int exp;

			wbuf[txn.msg->num_bytes++] = sdev->laddr;
			wbuf[txn.msg->num_bytes] = rt->bps >> 2 |
						   (port->ch.aux_fmt << 6);

			/* Data channel segment interval not multiple of 3 */
			exp = seg_interval % 3;
			if (exp)
				wbuf[txn.msg->num_bytes] |= BIT(5);

			txn.msg->num_bytes++;
			wbuf[txn.msg->num_bytes++] = exp << 4 | rt->prot;

			if (rt->prot == SLIM_PROTO_ISO)
				wbuf[txn.msg->num_bytes++] =
						port->ch.prrate |
						SLIM_CHANNEL_CONTENT_FL;
			else
				wbuf[txn.msg->num_bytes++] =  port->ch.prrate;

			ret = slim_alloc_txn_tid(ctrl, &txn);
			if (ret) {
				dev_err(&sdev->dev, "Fail to allocate TID\n");
				return -ENXIO;
			}
			wbuf[txn.msg->num_bytes++] = txn.tid;
		}
		wbuf[txn.msg->num_bytes++] = port->ch.id;
	}

	txn.mc = SLIM_USR_MC_DEF_ACT_CHAN;
	txn.rl = txn.msg->num_bytes + 4;
	ret = qcom_slim_ngd_xfer_msg_sync(ctrl, &txn);
	if (ret) {
		slim_free_txn_tid(ctrl, &txn);
		dev_err(&sdev->dev, "TX timed out:MC:0x%x,mt:0x%x", txn.mc,
				txn.mt);
		return ret;
	}

	txn.mc = SLIM_USR_MC_RECONFIG_NOW;
	txn.msg->num_bytes = 2;
	wbuf[1] = sdev->laddr;
	txn.rl = txn.msg->num_bytes + 4;

	ret = slim_alloc_txn_tid(ctrl, &txn);
	if (ret) {
		dev_err(ctrl->dev, "Fail to allocate TID\n");
		return ret;
	}

	wbuf[0] = txn.tid;
	ret = qcom_slim_ngd_xfer_msg_sync(ctrl, &txn);
	if (ret) {
		slim_free_txn_tid(ctrl, &txn);
		dev_err(&sdev->dev, "TX timed out:MC:0x%x,mt:0x%x", txn.mc,
				txn.mt);
	}

	return ret;
}

static int qcom_slim_ngd_get_laddr(struct slim_controller *ctrl,
				   struct slim_eaddr *ea, u8 *laddr)
{
	struct slim_val_inf msg =  {0};
	u8 failed_ea[6] = {0, 0, 0, 0, 0, 0};
	struct slim_msg_txn txn = {};
	u8 wbuf[10] = {0};
	u8 rbuf[10] = {0};
	int ret;

	txn.mt = SLIM_MSG_MT_DEST_REFERRED_USER;
	txn.dt = SLIM_MSG_DEST_LOGICALADDR;
	txn.la = SLIM_LA_MGR;
	txn.ec = 0;

	txn.mc = SLIM_USR_MC_ADDR_QUERY;
	txn.rl = 11;
	txn.msg = &msg;
	txn.msg->num_bytes = 7;
	txn.a52_reply_len = 7;
	txn.msg->wbuf = wbuf;
	txn.msg->rbuf = rbuf;

	ret = slim_alloc_txn_tid(ctrl, &txn);
	if (ret < 0)
		return ret;

	wbuf[0] = (u8)txn.tid;
	memcpy(&wbuf[1], ea, sizeof(*ea));

	ret = qcom_slim_ngd_xfer_msg_sync(ctrl, &txn);
	if (ret) {
		slim_free_txn_tid(ctrl, &txn);
		return ret;
	}

	if (!memcmp(rbuf, failed_ea, 6))
		return -ENXIO;
	if (ctrl->a52_sync_txn && memcmp(rbuf, ea, sizeof(*ea)))
		return -EPROTO;

	if (ctrl->a52_sync_txn && rbuf[6] == SLIM_LA_MGR)
		return -ENXIO;
	*laddr = rbuf[6];

	return ret;
}

static int qcom_slim_ngd_exit_dma(struct qcom_slim_ngd_ctrl *ctrl)
{
	unsigned long flags;
	int ret;

	/* Caller must stop hardware message queues before releasing DMA. */
	spin_lock_irqsave(&ctrl->rx_buf_lock, flags);
	ctrl->rx_running = false;
	spin_unlock_irqrestore(&ctrl->rx_buf_lock, flags);
	if (ctrl->dma_rx_channel) {
		ret = dmaengine_terminate_sync(ctrl->dma_rx_channel);
		if (ret)
			return ret;
		if (ctrl->rx_base)
			dma_free_coherent(ctrl->dma_rx_channel->device->dev,
				QCOM_SLIM_NGD_DESC_NUM * SLIM_MSGQ_BUF_LEN,
				ctrl->rx_base, ctrl->rx_phys_base);
		ctrl->rx_base = NULL;
		dma_release_channel(ctrl->dma_rx_channel);
		ctrl->dma_rx_channel = NULL;
	}

	/* RX no longer queues capability work; finish it before releasing TX. */
	if (ctrl->a52_legacy && ctrl->mwq)
		cancel_work_sync(&ctrl->m_work);
	if (ctrl->dma_tx_channel) {
		ret = dmaengine_terminate_sync(ctrl->dma_tx_channel);
		if (ret)
			return ret;
		if (ctrl->tx_base)
			dma_free_coherent(ctrl->dma_tx_channel->device->dev,
				(QCOM_SLIM_NGD_DESC_NUM + 1) * SLIM_MSGQ_BUF_LEN,
				ctrl->tx_base, ctrl->tx_phys_base);
		ctrl->tx_base = NULL;
		dma_release_channel(ctrl->dma_tx_channel);
		ctrl->dma_tx_channel = NULL;
	}
	return 0;
}

static int qcom_slim_ngd_setup(struct qcom_slim_ngd_ctrl *ctrl)
{
	u32 cfg = readl_relaxed(ctrl->ngd->base);
	int ret;

	if (ctrl->state == QCOM_SLIM_NGD_CTRL_DOWN ||
		ctrl->state == QCOM_SLIM_NGD_CTRL_ASLEEP) {
		ret = qcom_slim_ngd_init_dma(ctrl);
		if (ret)
			return ret;
	}

	/* By default enable message queues */
	cfg |= NGD_CFG_RX_MSGQ_EN;
	cfg |= NGD_CFG_TX_MSGQ_EN;

	/* Enable NGD if it's not already enabled*/
	if (!(cfg & NGD_CFG_ENABLE))
		cfg |= NGD_CFG_ENABLE;

	writel_relaxed(cfg, ctrl->ngd->base);
	return 0;
}

/* Only call after a confirmed QMI power-on. No MMIO after power-off. */
static int qcom_slim_ngd_a52_power_down(struct qcom_slim_ngd_ctrl *ctrl,
				     bool destroy_bam)
{
	u32 cfg;
	int ret;

	if (!ctrl->a52_power_acked || READ_ONCE(ctrl->a52_lost))
		return -EHOSTDOWN;
	if (ctrl->a52_irq_armed) {
		disable_irq(ctrl->a52_irq);
		ctrl->a52_irq_armed = false;
	}
	writel_relaxed(0, ctrl->ngd->base + NGD_INT_EN);
	cfg = readl_relaxed(ctrl->ngd->base + NGD_CFG);
	cfg &= ~(NGD_CFG_RX_MSGQ_EN | NGD_CFG_TX_MSGQ_EN);
	writel_relaxed(cfg, ctrl->ngd->base + NGD_CFG);
	readl_relaxed(ctrl->ngd->base + NGD_CFG);
	ret = qcom_slim_ngd_exit_dma(ctrl);
	if (ret)
		return ret; /* do not drop power with live DMA */
	if (destroy_bam)
		a52_ngd_bam_destroy(ctrl->dev, &ctrl->a52_bam);

	/* A timeout makes remote power state unknown: no further MMIO. */
	WRITE_ONCE(ctrl->a52_power_acked, false);
	ret = qcom_slim_qmi_power_request(ctrl, false);
	dev_info(ctrl->dev, "P490 NGD_QMI power=off rc=%d\n", ret);
	if (ret) {
		/* Queues are drained, but the remote vote is uncertain. */
		WRITE_ONCE(ctrl->a52_lost, true);
		a52_ngd_bam_block_mmio();
		a52_ngd_bam_quarantine(ctrl->a52_bam);
	}
	ctrl->state = QCOM_SLIM_NGD_CTRL_ASLEEP;
	return ret;
}

static int qcom_slim_ngd_power_up(struct qcom_slim_ngd_ctrl *ctrl)
{
	enum qcom_slim_ngd_state cur_state = ctrl->state;
	struct qcom_slim_ngd *ngd = ctrl->ngd;
	u32 laddr, rx_msgq;
	int timeout, ret = 0;

	if (ctrl->a52_legacy && READ_ONCE(ctrl->a52_lost))
		return -EHOSTDOWN;
	if (ctrl->state == QCOM_SLIM_NGD_CTRL_DOWN) {
		timeout = wait_for_completion_timeout(&ctrl->qmi.qmi_comp, HZ);
		if (!timeout)
			return -EREMOTEIO;
	}

	if (ctrl->state == QCOM_SLIM_NGD_CTRL_ASLEEP ||
		ctrl->state == QCOM_SLIM_NGD_CTRL_DOWN) {
		ret = qcom_slim_qmi_power_request(ctrl, true);
		if (ctrl->a52_legacy)
			dev_info(ctrl->dev, "P490 NGD_QMI power=on rc=%d\n", ret);
		if (ret) {
			dev_err(ctrl->dev, "SLIM QMI power request failed:%d\n",
					ret);
			return ret;
		}
	}

	if (ctrl->a52_legacy) {
		if (READ_ONCE(ctrl->a52_lost))
			return -EHOSTDOWN;
		WRITE_ONCE(ctrl->a52_power_acked, true);
	}
	ctrl->ver = readl_relaxed(ctrl->base);
	if (ctrl->a52_legacy)
		dev_info(ctrl->dev, "P490 NGD_HWVER=0x%x\n", ctrl->ver);
	/* Version info in 16 MSbits */
	ctrl->ver >>= 16;
	/* TG uses a different instance offset for revision zero. */
	if (ctrl->a52_legacy && !ctrl->ver) {
		WRITE_ONCE(ctrl->a52_power_acked, false);
		ret = qcom_slim_qmi_power_request(ctrl, false);
		dev_err(ctrl->dev, "P490 NGD_HWVER unsupported_zero poweroff_rc=%d\n", ret);
		return -ENODEV;
	}

	laddr = readl_relaxed(ngd->base + NGD_STATUS);
	if (ctrl->a52_legacy) {
		/* The NGD QMI client is the sole power owner. */
		if (READ_ONCE(ctrl->a52_lost))
			return -EHOSTDOWN;
		ret = a52_ngd_bam_prepare(ctrl->dev, laddr, &ctrl->a52_bam);
		if (READ_ONCE(ctrl->a52_lost))
			return -EHOSTDOWN;
		if (ret)
			goto a52_fail;
		reinit_completion(&ctrl->reconf);
	}
	/* Initial A52 bring-up must prove capability exchange, not just LADDR. */
	if ((laddr & NGD_LADDR) && (!ctrl->a52_legacy || ctrl->a52_registered)) {
		/*
		 * external MDM restart case where ADSP itself was active framer
		 * For example, modem restarted when playback was active
		 */
		if (cur_state == QCOM_SLIM_NGD_CTRL_AWAKE) {
			dev_info(ctrl->dev, "Subsys restart: ADSP active framer\n");
			return 0;
		}
		ret = qcom_slim_ngd_setup(ctrl);
		if (ret && ctrl->a52_legacy)
			goto a52_fail;
		if (!ret && ctrl->a52_legacy && !ctrl->a52_irq_armed) {
			enable_irq(ctrl->a52_irq);
			ctrl->a52_irq_armed = true;
		}
		return ret;
	}

	writel_relaxed(DEF_NGD_INT_MASK, ngd->base + NGD_INT_EN);
	rx_msgq = readl_relaxed(ngd->base + NGD_RX_MSGQ_CFG);

	writel_relaxed(rx_msgq|SLIM_RX_MSGQ_TIMEOUT_VAL,
				ngd->base + NGD_RX_MSGQ_CFG);
	ret = qcom_slim_ngd_setup(ctrl);
	if (ret) {
		if (ctrl->a52_legacy)
			goto a52_fail;
		return ret;
	}
	if (ctrl->a52_legacy && !ctrl->a52_irq_armed) {
		enable_irq(ctrl->a52_irq);
		ctrl->a52_irq_armed = true;
	}

	timeout = wait_for_completion_timeout(&ctrl->reconf, HZ);
	if (!timeout) {
		dev_err(ctrl->dev, "capability exchange timed-out\n");
		ret = -ETIMEDOUT;
		if (ctrl->a52_legacy)
			goto a52_fail;
		return ret;
	}

	return 0;
a52_fail:
	dev_err(ctrl->dev, "P490 NGD_POWER_UP rc=%d\n", ret);
	/* A failed first bring-up is terminal for T1; no blind retry. */
	qcom_slim_ngd_a52_power_down(ctrl, true);
	return ret;
}

static void qcom_slim_ngd_notify_slaves(struct qcom_slim_ngd_ctrl *ctrl)
{
	struct slim_device *sbdev;
	struct device_node *node;

	for_each_child_of_node(ctrl->ngd->pdev->dev.of_node, node) {
		sbdev = of_slim_get_device(&ctrl->ctrl, node);
		if (!sbdev)
			continue;

		if (slim_get_logical_addr(sbdev))
			dev_err(ctrl->dev, "Failed to get logical address\n");
		put_device(&sbdev->dev);
	}
}

static void qcom_slim_ngd_master_worker(struct work_struct *work)
{
	struct qcom_slim_ngd_ctrl *ctrl;
	struct slim_msg_txn txn = {};
	struct slim_val_inf msg = {0};
	int retries = 0;
	u8 wbuf[8];
	int ret = 0;

	ctrl = container_of(work, struct qcom_slim_ngd_ctrl, m_work);
	txn.dt = SLIM_MSG_DEST_LOGICALADDR;
	txn.ec = 0;
	txn.mc = SLIM_USR_MC_REPORT_SATELLITE;
	txn.mt = SLIM_MSG_MT_SRC_REFERRED_USER;
	txn.la = SLIM_LA_MGR;
	wbuf[0] = SAT_MAGIC_LSB;
	wbuf[1] = SAT_MAGIC_MSB;
	wbuf[2] = SAT_MSG_VER;
	wbuf[3] = SAT_MSG_PROT;
	txn.msg = &msg;
	txn.msg->wbuf = wbuf;
	txn.msg->num_bytes = 4;
	txn.rl = 8;

	dev_info(ctrl->dev, "SLIM SAT: Rcvd master capability\n");

capability_retry:
	ret = qcom_slim_ngd_xfer_msg(&ctrl->ctrl, &txn);
	if (!ret) {
		if (ctrl->state >= QCOM_SLIM_NGD_CTRL_ASLEEP)
			complete(&ctrl->reconf);
		else
			dev_err(ctrl->dev, "unexpected state:%d\n",
						ctrl->state);

		if (ctrl->state == QCOM_SLIM_NGD_CTRL_DOWN && !ctrl->a52_legacy)
			qcom_slim_ngd_notify_slaves(ctrl);

	} else if (ret == -EIO) {
		dev_err(ctrl->dev, "capability message NACKed, retrying\n");
		if (retries < INIT_MX_RETRIES) {
			msleep(DEF_RETRY_MS);
			retries++;
			goto capability_retry;
		}
	} else {
		dev_err(ctrl->dev, "SLIM: capability TX failed:%d\n", ret);
	}
}

static int qcom_slim_ngd_runtime_resume(struct device *dev)
{
	struct qcom_slim_ngd_ctrl *ctrl = dev_get_drvdata(dev);
	int ret = 0;

	if (!ctrl->qmi.handle || (ctrl->a52_legacy && READ_ONCE(ctrl->a52_lost)))
		return ctrl->a52_legacy ? -EHOSTDOWN : 0;

	if (ctrl->state >= QCOM_SLIM_NGD_CTRL_ASLEEP) {
		if (ctrl->a52_legacy)
			mutex_lock(&ctrl->a52_power_lock);
		ret = qcom_slim_ngd_power_up(ctrl);
		if (ctrl->a52_legacy)
			mutex_unlock(&ctrl->a52_power_lock);
	}
	if (ret) {
		/* Did SSR cause this power up failure */
		if (ctrl->state != QCOM_SLIM_NGD_CTRL_DOWN)
			ctrl->state = QCOM_SLIM_NGD_CTRL_ASLEEP;
		else
			dev_err(ctrl->dev, "HW wakeup attempt during SSR\n");
	} else {
		ctrl->state = QCOM_SLIM_NGD_CTRL_AWAKE;
	}

	return ret;
}

/* Fail closed on loss; do not recycle descriptors until reset is proven. */
static void qcom_slim_ngd_a52_quarantine(struct qcom_slim_ngd_ctrl *ctrl)
{
	unsigned long flags;

	if (xchg(&ctrl->a52_lost, true))
		return;
	WRITE_ONCE(ctrl->a52_power_acked, false);
	a52_ngd_bam_block_mmio();
	spin_lock_irqsave(&ctrl->rx_buf_lock, flags);
	ctrl->rx_running = false;
	spin_unlock_irqrestore(&ctrl->rx_buf_lock, flags);

	/* Stop new MMIO/transactions first, then serialize with power setup. */
	mutex_lock(&ctrl->a52_power_lock);
	if (ctrl->a52_irq_armed) {
		disable_irq(ctrl->a52_irq);
		ctrl->a52_irq_armed = false;
	}
	a52_ngd_bam_quarantine(ctrl->a52_bam);
	cancel_work_sync(&ctrl->m_work);
	mutex_lock(&ctrl->a52_tx_lock);
	mutex_unlock(&ctrl->a52_tx_lock);
	ctrl->state = QCOM_SLIM_NGD_CTRL_DOWN;
	mutex_unlock(&ctrl->a52_power_lock);
	dev_err(ctrl->dev, "P490 NGD_REMOTE_LOST retain_dma=1 retry=0\n");
}

static int qcom_slim_ngd_a52_ssr(struct notifier_block *nb,
				 unsigned long event, void *data)
{
	struct qcom_slim_ngd_ctrl *ctrl =
		container_of(nb, struct qcom_slim_ngd_ctrl, a52_ssr_nb);

	if (event == QCOM_SSR_BEFORE_SHUTDOWN)
		qcom_slim_ngd_a52_quarantine(ctrl);
	return NOTIFY_DONE;
}

#ifdef CONFIG_A52_NGD_LEGACY
static struct qcom_slim_ngd_ctrl *a52_ready_ctrl;
struct slim_controller *a52_ngd_get_controller(void)
{
	struct qcom_slim_ngd_ctrl *ctrl = smp_load_acquire(&a52_ready_ctrl);

	if (!ctrl || READ_ONCE(ctrl->a52_lost))
		return NULL;
	return &ctrl->ctrl;
}
#endif

static int qcom_slim_ngd_enable(struct qcom_slim_ngd_ctrl *ctrl, bool enable)
{
	if (enable) {
		int ret;

		if (ctrl->a52_legacy && (READ_ONCE(ctrl->a52_lost) ||
		    ctrl->a52_registered || ctrl->qmi.handle))
			return -EHOSTDOWN;
		ret = qcom_slim_qmi_init(ctrl, false);

		if (ret) {
			dev_err(ctrl->dev, "qmi init fail, ret:%d, state:%d\n",
				ret, ctrl->state);
			return ret;
		}
		/* controller state should be in sync with framework state */
		complete(&ctrl->qmi.qmi_comp);
		if (!pm_runtime_enabled(ctrl->ctrl.dev) ||
				!pm_runtime_suspended(ctrl->ctrl.dev))
			ret = qcom_slim_ngd_runtime_resume(ctrl->ctrl.dev);
		else
			ret = pm_runtime_resume(ctrl->ctrl.dev);
		if (ret < 0) {
			dev_err(ctrl->dev, "NGD resume failed: %d\n", ret);
			if (ctrl->a52_legacy)
				qcom_slim_ngd_a52_quarantine(ctrl);
			return ret;
		}
		if (!ctrl->a52_legacy) {
			pm_runtime_mark_last_busy(ctrl->dev);
			pm_runtime_put(ctrl->dev);
		}

		if (ctrl->a52_legacy && READ_ONCE(ctrl->a52_lost))
			return -EHOSTDOWN;
		ret = slim_register_controller(&ctrl->ctrl);
		if (ret) {
			dev_err(ctrl->dev, "error adding slim controller\n");
			if (ctrl->a52_legacy)
				qcom_slim_ngd_a52_quarantine(ctrl);
			return ret;
		}

		if (ctrl->a52_legacy) {
			ctrl->a52_registered = true;
#ifdef CONFIG_A52_NGD_LEGACY
			smp_store_release(&a52_ready_ctrl, ctrl);
#endif
			dev_info(ctrl->dev, "P490 NGD_TRANSPORT_REGISTER rc=0\n");
			pm_runtime_mark_last_busy(ctrl->ctrl.dev);
			pm_runtime_put_autosuspend(ctrl->ctrl.dev);
		}
		dev_info(ctrl->dev, "SLIM controller Registered\n");
	} else {
		if (ctrl->a52_legacy) {
			qcom_slim_ngd_a52_quarantine(ctrl);
			return 0;
		}
		qcom_slim_qmi_exit(ctrl);
		slim_unregister_controller(&ctrl->ctrl);
	}

	return 0;
}

static int qcom_slim_ngd_qmi_new_server(struct qmi_handle *hdl,
					struct qmi_service *service)
{
	struct qcom_slim_ngd_qmi *qmi =
		container_of(hdl, struct qcom_slim_ngd_qmi, svc_event_hdl);
	struct qcom_slim_ngd_ctrl *ctrl =
		container_of(qmi, struct qcom_slim_ngd_ctrl, qmi);

	qmi->svc_info.sq_family = AF_QIPCRTR;
	qmi->svc_info.sq_node = service->node;
	qmi->svc_info.sq_port = service->port;

	return qcom_slim_ngd_enable(ctrl, true);
}

static void qcom_slim_ngd_qmi_del_server(struct qmi_handle *hdl,
					 struct qmi_service *service)
{
	struct qcom_slim_ngd_qmi *qmi =
		container_of(hdl, struct qcom_slim_ngd_qmi, svc_event_hdl);
	struct qcom_slim_ngd_ctrl *ctrl =
		container_of(qmi, struct qcom_slim_ngd_ctrl, qmi);

	qmi->svc_info.sq_node = 0;
	qmi->svc_info.sq_port = 0;

	qcom_slim_ngd_enable(ctrl, false);
}

static struct qmi_ops qcom_slim_ngd_qmi_svc_event_ops = {
	.new_server = qcom_slim_ngd_qmi_new_server,
	.del_server = qcom_slim_ngd_qmi_del_server,
};

static int qcom_slim_ngd_qmi_svc_event_init(struct qcom_slim_ngd_ctrl *ctrl)
{
	struct qcom_slim_ngd_qmi *qmi = &ctrl->qmi;
	int ret;

	ret = qmi_handle_init(&qmi->svc_event_hdl, 0,
				&qcom_slim_ngd_qmi_svc_event_ops, NULL);
	if (ret < 0) {
		dev_err(ctrl->dev, "qmi_handle_init failed: %d\n", ret);
		return ret;
	}

	ret = qmi_add_lookup(&qmi->svc_event_hdl, SLIMBUS_QMI_SVC_ID,
			SLIMBUS_QMI_SVC_V1, SLIMBUS_QMI_INS_ID);
	if (ret < 0) {
		dev_err(ctrl->dev, "qmi_add_lookup failed: %d\n", ret);
		qmi_handle_release(&qmi->svc_event_hdl);
	}
	return ret;
}

static void qcom_slim_ngd_qmi_svc_event_deinit(struct qcom_slim_ngd_qmi *qmi)
{
	qmi_handle_release(&qmi->svc_event_hdl);
}

static struct platform_driver qcom_slim_ngd_driver;
#define QCOM_SLIM_NGD_DRV_NAME	"qcom,slim-ngd"

static const struct of_device_id qcom_slim_ngd_dt_match[] = {
	{
		.compatible = "qcom,slim-ngd-v1.5.0",
		.data = &ngd_v1_5_offset_info,
	},{
		.compatible = "qcom,slim-ngd-v2.1.0",
		.data = &ngd_v1_5_offset_info,
	},
	{}
};

MODULE_DEVICE_TABLE(of, qcom_slim_ngd_dt_match);

static int of_qcom_slim_ngd_register(struct device *parent,
				     struct qcom_slim_ngd_ctrl *ctrl)
{
	const struct ngd_reg_offset_data *data;
	struct qcom_slim_ngd *ngd;
	const struct of_device_id *match;
	struct device_node *node;
	u32 id;

	match = of_match_node(qcom_slim_ngd_dt_match, parent->of_node);
	data = match->data;
	for_each_available_child_of_node(parent->of_node, node) {
		if (of_property_read_u32(node, "reg", &id))
			continue;

		ngd = kzalloc(sizeof(*ngd), GFP_KERNEL);
		if (!ngd) {
			of_node_put(node);
			return -ENOMEM;
		}

		ngd->pdev = platform_device_alloc(QCOM_SLIM_NGD_DRV_NAME, id);
		if (!ngd->pdev) {
			kfree(ngd);
			of_node_put(node);
			return -ENOMEM;
		}
		ngd->id = id;
		ngd->pdev->dev.parent = parent;
		ngd->pdev->driver_override = kstrdup(QCOM_SLIM_NGD_DRV_NAME, GFP_KERNEL);
		if (!ngd->pdev->driver_override) {
			platform_device_put(ngd->pdev);
			kfree(ngd);
			of_node_put(node);
			return -ENOMEM;
		}
		ngd->pdev->dev.of_node = node;
		ngd->pdev->dev.fwnode = of_fwnode_handle(node);
		ngd->base = ctrl->base + ngd->id * data->offset +
					(ngd->id - 1) * data->size;
		ctrl->ngd = ngd;
		if (platform_device_add(ngd->pdev)) {
			ctrl->ngd = NULL;
			platform_device_put(ngd->pdev);
			kfree(ngd);
			return -ENODEV;
		}
		return 0;
	}

	return -ENODEV;
}

/* Non-OF child uses the same reviewed instance offset and QMI owner. */
static int a52_qcom_slim_ngd_register(struct device *parent,
				    struct qcom_slim_ngd_ctrl *ctrl, u32 id)
{
	struct qcom_slim_ngd *ngd;
	int ret;

	if (id != 1)
		return -EINVAL;
	ngd = kzalloc(sizeof(*ngd), GFP_KERNEL);
	if (!ngd)
		return -ENOMEM;
	ngd->pdev = platform_device_alloc(QCOM_SLIM_NGD_DRV_NAME, id);
	if (!ngd->pdev) {
		kfree(ngd);
		return -ENOMEM;
	}
	ngd->id = id;
	ngd->pdev->dev.parent = parent;
	ngd->base = ctrl->base + id * ngd_v1_5_offset_info.offset +
		    (id - 1) * ngd_v1_5_offset_info.size;
	ctrl->ngd = ngd;
	ret = platform_device_add(ngd->pdev);
	if (ret) {
		platform_device_put(ngd->pdev);
		goto fail;
	}
	if (!ngd->pdev->dev.driver) {
		platform_device_unregister(ngd->pdev);
		ret = -ENODEV;
		goto fail;
	}
	return 0;
fail:
	ctrl->ngd = NULL;
	kfree(ngd);
	return ret;
}

static int qcom_slim_ngd_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct qcom_slim_ngd_ctrl *ctrl = dev_get_drvdata(dev->parent);
	int ret;

	ctrl->ctrl.dev = dev;

	platform_set_drvdata(pdev, ctrl);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_set_autosuspend_delay(dev, QCOM_SLIM_NGD_AUTOSUSPEND);
	pm_runtime_set_suspended(dev);
	pm_runtime_enable(dev);
	pm_runtime_get_noresume(dev);
	/* QMI can call back immediately: worker must exist first. */
	INIT_WORK(&ctrl->m_work, qcom_slim_ngd_master_worker);
	ctrl->mwq = create_singlethread_workqueue("ngd_master");
	if (!ctrl->mwq) {
		dev_err(&pdev->dev, "Failed to start master worker\n");
		ret = -ENOMEM;
		goto pm_err;
	}
	if (ctrl->a52_legacy) {
		ctrl->a52_ssr_nb.notifier_call = qcom_slim_ngd_a52_ssr;
		ctrl->a52_ssr_cookie = qcom_register_ssr_notifier("lpass", &ctrl->a52_ssr_nb);
		if (IS_ERR_OR_NULL(ctrl->a52_ssr_cookie)) {
			ret = -ENODEV;
			destroy_workqueue(ctrl->mwq);
			ctrl->mwq = NULL;
			goto pm_err;
		}
	}
	ret = qcom_slim_ngd_qmi_svc_event_init(ctrl);
	if (ret) {
		if (ctrl->a52_ssr_cookie)
			qcom_unregister_ssr_notifier(ctrl->a52_ssr_cookie, &ctrl->a52_ssr_nb);
		dev_err(dev, "QMI service registration failed:%d", ret);
		destroy_workqueue(ctrl->mwq);
		ctrl->mwq = NULL;
		goto pm_err;
	}
	if (ctrl->a52_legacy)
		dev_info(dev, "P490 NGD_PROBE rc=0\n");
	return 0;
pm_err:
	pm_runtime_put_noidle(dev);
	pm_runtime_disable(dev);
	return ret;
}

static int qcom_slim_ngd_ctrl_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct qcom_slim_ngd_ctrl *ctrl;
	struct resource *res;
	struct a52_ngd_platform_data *data = dev_get_platdata(dev);
	int ret, irq;

	/* Only the one-shot wrapper may create the A52 non-OF controller. */
	if (IS_ENABLED(CONFIG_A52_NGD_LEGACY) &&
	    (!data || !data->a52_legacy || dev->of_node ||
	     data->owner != dev->parent || data->instance != 1))
		return -ENODEV;
	ctrl = devm_kzalloc(dev, sizeof(*ctrl), GFP_KERNEL);
	if (!ctrl)
		return -ENOMEM;

	dev_set_drvdata(dev, ctrl);
	ctrl->a52_legacy = IS_ENABLED(CONFIG_A52_NGD_LEGACY) && data && data->a52_legacy;
	if (ctrl->a52_legacy && !IS_ENABLED(CONFIG_A52_NGD_LEGACY))
		return -ENODEV;

	res = ctrl->a52_legacy ? data->mem :
		platform_get_resource(pdev, IORESOURCE_MEM, 0);
	ctrl->base = devm_ioremap_resource(dev, res);
	if (IS_ERR(ctrl->base))
		return PTR_ERR(ctrl->base);

	if (ctrl->a52_legacy)
		irq = data->irq;
	else {
		res = platform_get_resource(pdev, IORESOURCE_IRQ, 0);
		if (!res)
			return -ENODEV;
		irq = res->start;
	}
	if (irq <= 0)
		return -EINVAL;
	if (ctrl->a52_legacy) {
		ctrl->a52_irq = irq;
		irq_set_status_flags(ctrl->a52_irq, IRQ_NOAUTOEN);
	}
	ret = devm_request_irq(dev, irq, qcom_slim_ngd_interrupt,
			       IRQF_TRIGGER_HIGH, "slim-ngd", ctrl);
	if (ret) {
		if (ctrl->a52_legacy)
			irq_clear_status_flags(ctrl->a52_irq, IRQ_NOAUTOEN);
		dev_err(&pdev->dev, "request IRQ failed\n");
		return ret;
	}
	ctrl->dev = dev;
	ctrl->framer.rootfreq = SLIM_ROOT_FREQ >> 3;
	ctrl->framer.superfreq =
		ctrl->framer.rootfreq / SLIM_CL_PER_SUPERFRAME_DIV8;

	ctrl->ctrl.a_framer = &ctrl->framer;
	ctrl->ctrl.clkgear = SLIM_MAX_CLK_GEAR;
	ctrl->ctrl.get_laddr = qcom_slim_ngd_get_laddr;
	ctrl->ctrl.enable_stream = qcom_slim_ngd_enable_stream;
	ctrl->ctrl.xfer_msg = qcom_slim_ngd_xfer_msg;
	ctrl->ctrl.wakeup = NULL;
	ctrl->state = QCOM_SLIM_NGD_CTRL_DOWN;

	spin_lock_init(&ctrl->tx_buf_lock);
	spin_lock_init(&ctrl->rx_buf_lock);
	mutex_init(&ctrl->a52_tx_lock);
	mutex_init(&ctrl->a52_power_lock);
	ctrl->ctrl.a52_sync_txn = ctrl->a52_legacy;
	init_completion(&ctrl->reconf);
	init_completion(&ctrl->qmi.qmi_comp);

	ret = platform_driver_register(&qcom_slim_ngd_driver);
	if (ret)
		return ret;
	ret = ctrl->a52_legacy ? a52_qcom_slim_ngd_register(dev, ctrl, data->instance) :
		of_qcom_slim_ngd_register(dev, ctrl);
	if (ret) {
		platform_driver_unregister(&qcom_slim_ngd_driver);
		if (ctrl->a52_legacy) {
			devm_free_irq(dev, irq, ctrl);
			irq_clear_status_flags(irq, IRQ_NOAUTOEN);
		}
	}
	return ret;
}

static int qcom_slim_ngd_ctrl_remove(struct platform_device *pdev)
{
	platform_driver_unregister(&qcom_slim_ngd_driver);

	return 0;
}

static int qcom_slim_ngd_remove(struct platform_device *pdev)
{
	struct qcom_slim_ngd_ctrl *ctrl = platform_get_drvdata(pdev);

	pm_runtime_disable(&pdev->dev);
	qcom_slim_ngd_enable(ctrl, false);
	qcom_slim_ngd_exit_dma(ctrl);
	qcom_slim_ngd_qmi_svc_event_deinit(&ctrl->qmi);
	if (ctrl->mwq)
		destroy_workqueue(ctrl->mwq);

	kfree(ctrl->ngd);
	ctrl->ngd = NULL;
	return 0;
}

static int __maybe_unused qcom_slim_ngd_runtime_idle(struct device *dev)
{
	struct qcom_slim_ngd_ctrl *ctrl = dev_get_drvdata(dev);

	if (ctrl->state == QCOM_SLIM_NGD_CTRL_AWAKE)
		ctrl->state = QCOM_SLIM_NGD_CTRL_IDLE;
	pm_request_autosuspend(dev);
	return -EAGAIN;
}

static int __maybe_unused qcom_slim_ngd_runtime_suspend(struct device *dev)
{
	struct qcom_slim_ngd_ctrl *ctrl = dev_get_drvdata(dev);
	int ret = 0;

	if (ctrl->a52_legacy) {
		mutex_lock(&ctrl->a52_power_lock);
		ret = qcom_slim_ngd_a52_power_down(ctrl, false);
		mutex_unlock(&ctrl->a52_power_lock);
		return ret;
	}
	qcom_slim_ngd_exit_dma(ctrl);
	if (!ctrl->qmi.handle)
		return 0;

	ret = qcom_slim_qmi_power_request(ctrl, false);
	if (ret && ret != -EBUSY)
		dev_info(ctrl->dev, "slim resource not idle:%d\n", ret);
	if (!ret || ret == -ETIMEDOUT)
		ctrl->state = QCOM_SLIM_NGD_CTRL_ASLEEP;

	return ret;
}

static const struct dev_pm_ops qcom_slim_ngd_dev_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(pm_runtime_force_suspend,
				pm_runtime_force_resume)
	SET_RUNTIME_PM_OPS(
		qcom_slim_ngd_runtime_suspend,
		qcom_slim_ngd_runtime_resume,
		qcom_slim_ngd_runtime_idle
	)
};

static struct platform_driver qcom_slim_ngd_ctrl_driver = {
	.probe = qcom_slim_ngd_ctrl_probe,
	.remove = qcom_slim_ngd_ctrl_remove,
	.driver	= {
		.name = "qcom,slim-ngd-ctrl",
		.suppress_bind_attrs = IS_ENABLED(CONFIG_A52_NGD_LEGACY),
		.of_match_table = qcom_slim_ngd_dt_match,
	},
};

static struct platform_driver qcom_slim_ngd_driver = {
	.probe = qcom_slim_ngd_probe,
	.remove = qcom_slim_ngd_remove,
	.driver	= {
		.name = QCOM_SLIM_NGD_DRV_NAME,
		.suppress_bind_attrs = IS_ENABLED(CONFIG_A52_NGD_LEGACY),
		.pm = &qcom_slim_ngd_dev_pm_ops,
	},
};

#ifdef CONFIG_A52_NGD_LEGACY
int a52_ngd_register_driver(void)
{
	return platform_driver_register(&qcom_slim_ngd_ctrl_driver);
}
#else
module_platform_driver(qcom_slim_ngd_ctrl_driver);
#endif
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Qualcomm SLIMBus NGD controller");
