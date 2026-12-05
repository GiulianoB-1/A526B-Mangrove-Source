// SPDX-License-Identifier: GPL-2.0-only
/*
 * A52 WCN3990 physical codec discovery, T1 only.
 * TG 92f8a33cd07a53e0ad1680003ed0718d955a7c3b:
 * btfm_slim.c:319-543, btfm_slim_slave.c:32-65,
 * btfm_slim_codec.c:364-427. No vendor stream activation in this stage.
 */
#include <linux/module.h>
#include <linux/device.h>
#include <linux/of.h>
#include <linux/slimbus.h>
#include <linux/delay.h>
#include <linux/btfm-slim-a52.h>
#include <sound/soc.h>

enum {
	BTFM_FM_SLIM_TX = 0,
	BTFM_BT_SCO_SLIM_TX,
	BTFM_BT_SCO_A2DP_SLIM_RX,
	BTFM_BT_SPLIT_A2DP_SLIM_RX,
};

#define BTFM_HW_REV_MSB 0x01
#define BTFM_HW_REV_LSB 0x02

static DEFINE_MUTEX(a52_btfm_test_lock);
static bool a52_btfm_test_probe;

struct a52_btfm {
	struct slim_device *pgd, *ifd;
	struct mutex lock;
};

/* T1 is transport discovery only, T2 owns channel/stream operations. */
static int a52_btfm_t1_startup(struct snd_pcm_substream *substream,
			       struct snd_soc_dai *dai)
{
	return -EOPNOTSUPP;
}

static const struct snd_soc_dai_ops a52_btfm_t1_ops = {
	.startup = a52_btfm_t1_startup,
};

static struct snd_soc_dai_driver btfmslim_dai[] = {
	{	/* FM Audio data multiple channel  : FM -> qdsp */
		.name = "btfm_fm_slim_tx",
		.id = BTFM_FM_SLIM_TX,
		.capture = {
			.stream_name = "FM TX Capture",
			.rates = SNDRV_PCM_RATE_48000, /* 48 KHz */
			.formats = SNDRV_PCM_FMTBIT_S16_LE, /* 16 bits */
			.rate_max = 48000,
			.rate_min = 48000,
			.channels_min = 1,
			.channels_max = 2,
		},
		.ops = &a52_btfm_t1_ops,
	},
	{	/* Bluetooth SCO voice uplink: bt -> modem */
		.name = "btfm_bt_sco_slim_tx",
		.id = BTFM_BT_SCO_SLIM_TX,
		.capture = {
			.stream_name = "SCO TX Capture",
			/* 8 KHz or 16 KHz */
			.rates = SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000
				| SNDRV_PCM_RATE_44100 | SNDRV_PCM_RATE_48000
				| SNDRV_PCM_RATE_88200 | SNDRV_PCM_RATE_96000,
			.formats = SNDRV_PCM_FMTBIT_S16_LE, /* 16 bits */
			.rate_max = 96000,
			.rate_min = 8000,
			.channels_min = 1,
			.channels_max = 1,
		},
		.ops = &a52_btfm_t1_ops,
	},
	{	/* Bluetooth SCO voice downlink: modem -> bt or A2DP Playback */
		.name = "btfm_bt_sco_a2dp_slim_rx",
		.id = BTFM_BT_SCO_A2DP_SLIM_RX,
		.playback = {
			.stream_name = "SCO A2DP RX Playback",
			/* 8/16/44.1/48/88.2/96 Khz */
			.rates = SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000
				| SNDRV_PCM_RATE_44100 | SNDRV_PCM_RATE_48000
				| SNDRV_PCM_RATE_88200 | SNDRV_PCM_RATE_96000,
			.formats = SNDRV_PCM_FMTBIT_S16_LE, /* 16 bits */
			.rate_max = 96000,
			.rate_min = 8000,
			.channels_min = 1,
			.channels_max = 1,
		},
		.ops = &a52_btfm_t1_ops,
	},
	{	/* Bluetooth Split A2DP data: qdsp -> bt */
		.name = "btfm_bt_split_a2dp_slim_rx",
		.id = BTFM_BT_SPLIT_A2DP_SLIM_RX,
		.playback = {
			.stream_name = "SPLIT A2DP Playback",
			.rates = SNDRV_PCM_RATE_48000, /* 48 KHz */
			.formats = SNDRV_PCM_FMTBIT_S16_LE, /* 16 bits */
			.rate_max = 48000,
			.rate_min = 48000,
			.channels_min = 1,
			.channels_max = 1,
		},
		.ops = &a52_btfm_t1_ops,
	},
};

static const struct snd_soc_component_driver a52_btfm_component = {
	.name = "btfmslim_slave",
};

static int a52_btfm_match_pgd(struct device *dev, const void *data)
{
	struct slim_device *s = to_slim_device(dev);

	return !dev->of_node && s->ctrl == a52_ngd_get_controller() &&
		s->e_addr.manf_id == 0x217 && s->e_addr.prod_code == 0x220 &&
		s->e_addr.dev_index == 1 && s->e_addr.instance == 0;
}

static int a52_btfm_address(struct slim_device *s)
{
	int ret = -ENXIO, i;

	for (i = 0; i < 3; i++) {
		ret = slim_get_logical_addr(s);
		if (!ret && s->is_laddr_valid)
			break;
		if (!ret)
			ret = -ENXIO;
		if (ret == -EHOSTDOWN)
			break;
		msleep(20);
	}
	dev_info(&s->dev, "P490 SLIM_ENUM ea=%02x:%02x:%04x:%04x la=%02x rc=%d\n",
		 s->e_addr.instance, s->e_addr.dev_index,
		 s->e_addr.prod_code, s->e_addr.manf_id,
		 ret ? 0 : s->laddr, ret);
	return ret;
}

static int a52_btfm_verify(struct a52_btfm *bt)
{
	int ret, msb, lsb;

	mutex_lock(&bt->lock);
	ret = a52_btfm_address(bt->pgd);
	if (ret)
		goto out;
	ret = a52_btfm_address(bt->ifd);
	if (ret)
		goto out;
	if (bt->pgd->laddr == bt->ifd->laddr) {
		ret = -EPROTO;
		goto out;
	}
	/* Real native SLIM element reads; propagate errors. */
	msb = slim_readb(bt->ifd, BTFM_HW_REV_MSB);
	if (msb < 0) {
		ret = msb;
		goto out;
	}
	lsb = slim_readb(bt->ifd, BTFM_HW_REV_LSB);
	if (lsb < 0) {
		ret = lsb;
		goto out;
	}
	dev_info(&bt->pgd->dev, "P490 BTFM_HW_REV msb=0x%02x lsb=0x%02x rc=0\n",
		 msb, lsb);
	ret = 0;
out:
	mutex_unlock(&bt->lock);
	return ret;
}

static void a52_btfm_put_ifd(void *data)
{
	struct slim_device *s = data;

	put_device(&s->dev);
}

static int a52_btfm_probe(struct slim_device *pgd)
{
	struct slim_eaddr pgd_ea, ifd_ea;
	struct device *dev = &pgd->dev;
	struct a52_btfm *bt;
	int ret;

	/* Explicit SLIM_TEST is the only trigger; no deferred boot traffic. */
	if (!READ_ONCE(a52_btfm_test_probe) || !a52_bt_power_is_on())
		return -ENODEV;
	if (!a52_btfm_match_pgd(dev, NULL))
		return -ENODEV;
	ret = a52_bt_get_eaddrs(&pgd_ea, &ifd_ea);
	if (ret)
		return ret;
	bt = devm_kzalloc(dev, sizeof(*bt), GFP_KERNEL);
	if (!bt)
		return -ENOMEM;
	bt->pgd = pgd;
	bt->ifd = slim_get_device(pgd->ctrl, &ifd_ea);
	if (IS_ERR(bt->ifd))
		return PTR_ERR(bt->ifd);
	ret = devm_add_action_or_reset(dev, a52_btfm_put_ifd, bt->ifd);
	if (ret)
		return ret;
	if (bt->ifd->e_addr.manf_id != 0x217 ||
	    bt->ifd->e_addr.prod_code != 0x220 ||
	    bt->ifd->e_addr.dev_index != 0 || bt->ifd->e_addr.instance != 0)
		return -ENODEV;
	mutex_init(&bt->lock);
	ret = a52_btfm_verify(bt);
	dev_info(dev, "P490 BTFM_PROBE rc=%d\n", ret);
	if (ret)
		return ret; /* no deferred-probe retry loop in T1 */
	ret = devm_snd_soc_register_component(dev, &a52_btfm_component,
					      btfmslim_dai, ARRAY_SIZE(btfmslim_dai));
	dev_info(dev, "P490 BTFM_CODEC_REGISTER rc=%d\n", ret);
	if (!ret)
		slim_set_devicedata(pgd, bt);
	return ret;
}

static const struct slim_device_id a52_btfm_id[] = {
	{ .manf_id = 0x217, .prod_code = 0x220, .dev_index = 1, .instance = 0 },
	{}
};
MODULE_DEVICE_TABLE(slim, a52_btfm_id);

static struct slim_driver a52_btfm_driver = {
	.probe = a52_btfm_probe,
	.id_table = a52_btfm_id,
	.driver = {
		.name = "btfmslim_slave",
		.suppress_bind_attrs = true,
	},
};

/* Existing P473 BT_CMD_SLIM_TEST invokes this only after power-on. */
int a52_btfm_slim_test(void)
{
	struct device *dev;
	struct slim_controller *ctrl;
	struct slim_device *pgd, *ifd;
	struct slim_eaddr pgd_ea, ifd_ea;
	struct a52_btfm *bt;
	int ret;

	if (!a52_bt_t1_enabled() || !a52_bt_power_is_on())
		return -EHOSTDOWN;
	mutex_lock(&a52_btfm_test_lock);
	ctrl = a52_ngd_get_controller();
	ret = a52_bt_get_eaddrs(&pgd_ea, &ifd_ea);
	if (!ctrl || ret) {
		ret = -ENODEV;
		goto out_unlock;
	}
	/* IFD is created first; only PGD matches the codec driver. */
	ifd = slim_get_device(ctrl, &ifd_ea);
	if (IS_ERR(ifd)) {
		ret = PTR_ERR(ifd);
		goto out_unlock;
	}
	put_device(&ifd->dev);
	pgd = slim_get_device(ctrl, &pgd_ea);
	if (IS_ERR(pgd)) {
		ret = PTR_ERR(pgd);
		goto out_unlock;
	}
	dev = &pgd->dev;
	WRITE_ONCE(a52_btfm_test_probe, true);
	ret = device_attach(dev);
	WRITE_ONCE(a52_btfm_test_probe, false);
	if (ret <= 0) {
		ret = ret < 0 ? ret : -ENODEV;
		goto out;
	}
	device_lock(dev);
	if (dev->driver != &a52_btfm_driver.driver) {
		ret = -ENODEV;
	} else {
		bt = slim_get_devicedata(to_slim_device(dev));
		ret = bt ? a52_btfm_verify(bt) : -ENODEV;
	}
	device_unlock(dev);
out:
	put_device(dev);
out_unlock:
	mutex_unlock(&a52_btfm_test_lock);
	return ret;
}

int a52_btfm_register_driver(void)
{
	return slim_driver_register(&a52_btfm_driver);
}
MODULE_LICENSE("GPL");
