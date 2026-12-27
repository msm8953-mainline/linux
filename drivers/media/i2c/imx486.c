// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2018 Intel Corporation
/*
 * Sony IMX486 CMOS image sensor driver
 *
 * Based on sdm660-mainline/linux's IMX486 driver by Gianluca Boiano
 * (f3636196ddcc154fb541e8b807edddd10351a931), derived from imx376.c
 * and Intel's imx258.c via https://github.com/GH4NG/meizu-m1882-mainline-linux.
 *
 * The ordered register tables come from the Xiaomi Daisy V11.0.21.0.QDLMIXM
 * factory image, /vendor/lib/libmmcamera_sakura_imx486_ofilm.so. Provenance:
 * https://github.com/maximiliandr/daisy-linux/tree/r8
 */

#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-mediabus.h>

#define IMX486_XCLK_RATE 24000000
#define IMX486_CHIP_ID 0x0486
#define IMX486_REG_CHIP_ID CCI_REG16(0x0016)
#define IMX486_REG_MODE_SELECT CCI_REG8(0x0100)
#define IMX486_MODE_STANDBY 0x00
#define IMX486_MODE_STREAMING 0x01
#define IMX486_REG_GROUP_HOLD CCI_REG8(0x0104)
#define IMX486_REG_EXPOSURE CCI_REG16(0x0202)
#define IMX486_REG_ANALOGUE_GAIN CCI_REG16(0x0204)

#define IMX486_WIDTH 2016
#define IMX486_HEIGHT 1508
#define IMX486_NATIVE_WIDTH 4032
#define IMX486_NATIVE_HEIGHT 3016
#define IMX486_LINE_LENGTH 2096
#define IMX486_FRAME_LENGTH 2670
#define IMX486_EXPOSURE_MIN 4
#define IMX486_EXPOSURE_MARGIN 10
#define IMX486_EXPOSURE_DEFAULT (IMX486_FRAME_LENGTH - IMX486_EXPOSURE_MARGIN)
#define IMX486_ANALOGUE_GAIN_MAX 480
#define IMX486_LINK_FREQ 252000000
#define IMX486_PIXEL_RATE 168000000

/* Factory initialization_0; 59 ordered byte writes. */
static const struct cci_reg_sequence imx486_initialization_0[] = {
	{ CCI_REG8(0x0136), 0x18 }, { CCI_REG8(0x0137), 0x00 },
	{ CCI_REG8(0x3040), 0x02 }, { CCI_REG8(0x3041), 0x04 },
	{ CCI_REG8(0x4340), 0x01 }, { CCI_REG8(0x4341), 0x02 },
	{ CCI_REG8(0x4342), 0x04 }, { CCI_REG8(0x4344), 0x00 },
	{ CCI_REG8(0x4345), 0x2c }, { CCI_REG8(0x4346), 0x00 },
	{ CCI_REG8(0x4347), 0x26 }, { CCI_REG8(0x434c), 0x00 },
	{ CCI_REG8(0x434d), 0x31 }, { CCI_REG8(0x434e), 0x00 },
	{ CCI_REG8(0x434f), 0x2c }, { CCI_REG8(0x4350), 0x00 },
	{ CCI_REG8(0x4351), 0x0a }, { CCI_REG8(0x4354), 0x00 },
	{ CCI_REG8(0x4355), 0x2a }, { CCI_REG8(0x4356), 0x00 },
	{ CCI_REG8(0x4357), 0x1f }, { CCI_REG8(0x435c), 0x00 },
	{ CCI_REG8(0x435d), 0x2f }, { CCI_REG8(0x435e), 0x00 },
	{ CCI_REG8(0x435f), 0x2a }, { CCI_REG8(0x4360), 0x00 },
	{ CCI_REG8(0x4361), 0x0a }, { CCI_REG8(0x4600), 0x2a },
	{ CCI_REG8(0x4601), 0x30 }, { CCI_REG8(0x4920), 0x0a },
	{ CCI_REG8(0x4926), 0x01 }, { CCI_REG8(0x4929), 0x01 },
	{ CCI_REG8(0x4938), 0x01 }, { CCI_REG8(0x4959), 0x15 },
	{ CCI_REG8(0x4a38), 0x0a }, { CCI_REG8(0x4a39), 0x05 },
	{ CCI_REG8(0x4a3c), 0x0f }, { CCI_REG8(0x4a3d), 0x05 },
	{ CCI_REG8(0x4a3e), 0x05 }, { CCI_REG8(0x4a40), 0x0f },
	{ CCI_REG8(0x4a4a), 0x01 }, { CCI_REG8(0x4a4b), 0x01 },
	{ CCI_REG8(0x4a4c), 0x01 }, { CCI_REG8(0x4a4d), 0x01 },
	{ CCI_REG8(0x4a4e), 0x01 }, { CCI_REG8(0x4a4f), 0x01 },
	{ CCI_REG8(0x4a50), 0x01 }, { CCI_REG8(0x4a51), 0x01 },
	{ CCI_REG8(0x4a76), 0x16 }, { CCI_REG8(0x4a77), 0x16 },
	{ CCI_REG8(0x4a78), 0x16 }, { CCI_REG8(0x4a79), 0x16 },
	{ CCI_REG8(0x4a7a), 0x16 }, { CCI_REG8(0x4a7b), 0x16 },
	{ CCI_REG8(0x4a7c), 0x16 }, { CCI_REG8(0x4a7d), 0x16 },
	{ CCI_REG8(0x555e), 0x01 }, { CCI_REG8(0x5563), 0x01 },
	{ CCI_REG8(0x70da), 0x02 },
};

/* Factory initialization_1, one byte write. */
static const struct cci_reg_sequence imx486_initialization_1[] = {
	{ CCI_REG8(0x0101), 0x00 },
};

/* Factory mode_2; 54 ordered byte writes. */
static const struct cci_reg_sequence imx486_mode_2[] = {
	{ CCI_REG8(0x0112), 0x0a }, { CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0114), 0x03 }, { CCI_REG8(0x0342), 0x08 },
	{ CCI_REG8(0x0343), 0x30 }, { CCI_REG8(0x0340), 0x0a },
	{ CCI_REG8(0x0341), 0x6e }, { CCI_REG8(0x0344), 0x00 },
	{ CCI_REG8(0x0345), 0x00 }, { CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 }, { CCI_REG8(0x0348), 0x0f },
	{ CCI_REG8(0x0349), 0xbf }, { CCI_REG8(0x034a), 0x0b },
	{ CCI_REG8(0x034b), 0xc7 }, { CCI_REG8(0x0220), 0x00 },
	{ CCI_REG8(0x0222), 0x01 }, { CCI_REG8(0x0900), 0x01 },
	{ CCI_REG8(0x0901), 0x22 }, { CCI_REG8(0x0902), 0x00 },
	{ CCI_REG8(0x3130), 0x01 }, { CCI_REG8(0x034c), 0x07 },
	{ CCI_REG8(0x034d), 0xe0 }, { CCI_REG8(0x034e), 0x05 },
	{ CCI_REG8(0x034f), 0xe4 }, { CCI_REG8(0x0301), 0x06 },
	{ CCI_REG8(0x0303), 0x02 }, { CCI_REG8(0x0305), 0x02 },
	{ CCI_REG8(0x0306), 0x00 }, { CCI_REG8(0x0307), 0x2a },
	{ CCI_REG8(0x030b), 0x01 }, { CCI_REG8(0x030d), 0x02 },
	{ CCI_REG8(0x030e), 0x00 }, { CCI_REG8(0x030f), 0x2a },
	{ CCI_REG8(0x0310), 0x01 }, { CCI_REG8(0x0700), 0x01 },
	{ CCI_REG8(0x0701), 0x50 }, { CCI_REG8(0x0820), 0x07 },
	{ CCI_REG8(0x0821), 0xe0 }, { CCI_REG8(0x3100), 0x04 },
	{ CCI_REG8(0x7036), 0x02 }, { CCI_REG8(0x704e), 0x02 },
	{ CCI_REG8(0x0202), 0x0a }, { CCI_REG8(0x0203), 0x64 },
	{ CCI_REG8(0x0224), 0x01 }, { CCI_REG8(0x0225), 0xf4 },
	{ CCI_REG8(0x0204), 0x00 }, { CCI_REG8(0x0205), 0x00 },
	{ CCI_REG8(0x020e), 0x01 }, { CCI_REG8(0x020f), 0x00 },
	{ CCI_REG8(0x0216), 0x00 }, { CCI_REG8(0x0217), 0x00 },
	{ CCI_REG8(0x0226), 0x01 }, { CCI_REG8(0x0227), 0x00 },
};

/* Supplies must be enabled in this order and disabled in reverse. */
static const struct {
	const char *name;
	unsigned int delay_us;
} imx486_supply_sequence[] = {
	{ "dovdd", 1000 },
	{ "avdd", 1000 },
	{ "dvdd", 1000 },
	{ "vaf", 5000 },
};

static const struct v4l2_mbus_config imx486_bus_config = {
	.type = V4L2_MBUS_CSI2_DPHY,
	.link_freq = IMX486_LINK_FREQ,
	.bus.mipi_csi2 = {
		.clock_lane = 0,
		.num_data_lanes = 4,
		.data_lanes = { 1, 2, 3, 4 },
	},
};

static const struct v4l2_mbus_framefmt imx486_format = {
	.width = IMX486_WIDTH,
	.height = IMX486_HEIGHT,
	.code = MEDIA_BUS_FMT_SRGGB10_1X10,
	.field = V4L2_FIELD_NONE,
	.colorspace = V4L2_COLORSPACE_RAW,
	.ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT,
	.quantization = V4L2_QUANTIZATION_FULL_RANGE,
	.xfer_func = V4L2_XFER_FUNC_NONE,
};

static const struct v4l2_fract imx486_frame_interval = {
	.numerator = IMX486_LINE_LENGTH * IMX486_FRAME_LENGTH,
	.denominator = IMX486_PIXEL_RATE,
};

struct imx486 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct regmap *regmap;
	struct v4l2_ctrl_handler ctrl_handler;
	/* Exposure and analogue gain share a group-hold transaction. */
	struct v4l2_ctrl *image_controls[2];

	struct regulator_bulk_data supplies[ARRAY_SIZE(imx486_supply_sequence)];
	unsigned long supplies_enabled;
	struct clk *xclk;
	struct gpio_desc *reset;
	bool clock_enabled;
};

static inline struct imx486 *to_imx486(struct v4l2_subdev *sd)
{
	return container_of(sd, struct imx486, sd);
}

static int imx486_power_off(struct device *dev)
{
	struct imx486 *imx486 = to_imx486(dev_get_drvdata(dev));
	bool failed = false;
	int i, ret;

	if (!imx486->supplies_enabled)
		return 0;

	if (imx486->clock_enabled) {
		clk_disable_unprepare(imx486->xclk);
		imx486->clock_enabled = false;
		usleep_range(1000, 2000);
	}

	ret = gpiod_set_value_cansleep(imx486->reset, 1);
	if (ret) {
		dev_err(dev, "failed to assert reset: %d\n", ret);
		failed = true;
	}
	usleep_range(5000, 6000);

	for (i = ARRAY_SIZE(imx486->supplies) - 1; i >= 0; i--) {
		unsigned int delay = imx486_supply_sequence[i].delay_us;

		if (!(imx486->supplies_enabled & BIT(i)))
			continue;

		/* Even a failed disable may have dropped our consumer reference. */
		imx486->supplies_enabled &= ~BIT(i);
		ret = regulator_disable(imx486->supplies[i].consumer);
		if (ret) {
			dev_err(dev, "failed to disable %s: %d\n",
				imx486->supplies[i].supply, ret);
			failed = true;
		}
		usleep_range(delay, delay + 1000);
	}

	/* A partially powered sensor cannot continue as runtime active. */
	return failed ? -EIO : 0;
}

static int imx486_power_on(struct device *dev)
{
	struct imx486 *imx486 = to_imx486(dev_get_drvdata(dev));
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(imx486->supplies); i++) {
		unsigned int delay = imx486_supply_sequence[i].delay_us;

		ret = regulator_enable(imx486->supplies[i].consumer);
		if (ret) {
			dev_err(dev, "failed to enable %s: %d\n",
				imx486->supplies[i].supply, ret);
			goto power_off;
		}
		imx486->supplies_enabled |= BIT(i);
		usleep_range(delay, delay + 1000);
	}

	/* Preserve the factory reset and clock sequencing. */
	ret = gpiod_set_value_cansleep(imx486->reset, 1);
	if (ret)
		goto power_off;
	usleep_range(5000, 6000);

	ret = gpiod_set_value_cansleep(imx486->reset, 0);
	if (ret)
		goto power_off;
	usleep_range(10000, 11000);

	ret = clk_prepare_enable(imx486->xclk);
	if (ret)
		goto power_off;
	imx486->clock_enabled = true;
	usleep_range(10000, 11000);

	return 0;

power_off:
	imx486_power_off(dev);
	return ret;
}

static int imx486_identify(struct imx486 *imx486)
{
	u64 id;
	int ret;

	ret = cci_read(imx486->regmap, IMX486_REG_CHIP_ID, &id, NULL);
	if (ret)
		return ret;

	if (id != IMX486_CHIP_ID)
		return dev_err_probe(imx486->sd.dev, -ENODEV,
				     "unexpected chip ID %#04llx\n", id);

	return 0;
}

static int imx486_apply_image_controls(struct imx486 *imx486)
{
	int ret = 0, release_ret;

	lockdep_assert_held(imx486->ctrl_handler.lock);

	cci_write(imx486->regmap, IMX486_REG_GROUP_HOLD, 1, &ret);
	cci_write(imx486->regmap, IMX486_REG_EXPOSURE,
		  imx486->image_controls[0]->val, &ret);
	cci_write(imx486->regmap, IMX486_REG_ANALOGUE_GAIN,
		  imx486->image_controls[1]->val, &ret);

	/* A failed write may have reached the sensor; always release hold. */
	release_ret = cci_write(imx486->regmap, IMX486_REG_GROUP_HOLD, 0, NULL);

	return ret ?: release_ret;
}

static int imx486_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx486 *imx486 =
		container_of(ctrl->handler, struct imx486, ctrl_handler);

	/* The common state/control lock protects the stream's PM reference. */
	if (!v4l2_subdev_is_streaming(&imx486->sd))
		return 0;

	return imx486_apply_image_controls(imx486);
}

static const struct v4l2_ctrl_ops imx486_ctrl_ops = {
	.s_ctrl = imx486_set_ctrl,
};

static int imx486_start_streaming(struct imx486 *imx486)
{
	int ret = 0;

	cci_multi_reg_write(imx486->regmap, imx486_initialization_0,
			    ARRAY_SIZE(imx486_initialization_0), &ret);
	cci_multi_reg_write(imx486->regmap, imx486_initialization_1,
			    ARRAY_SIZE(imx486_initialization_1), &ret);
	cci_multi_reg_write(imx486->regmap, imx486_mode_2,
			    ARRAY_SIZE(imx486_mode_2), &ret);
	if (ret)
		return ret;

	/* The factory table already programs the default exposure and gain. */
	if (imx486->image_controls[0]->val != IMX486_EXPOSURE_DEFAULT ||
	    imx486->image_controls[1]->val) {
		ret = imx486_apply_image_controls(imx486);
		if (ret)
			return ret;
	}

	return cci_write(imx486->regmap, IMX486_REG_MODE_SELECT,
			 IMX486_MODE_STREAMING, NULL);
}

static void imx486_stop_streaming(struct imx486 *imx486)
{
	cci_write(imx486->regmap, IMX486_REG_MODE_SELECT, IMX486_MODE_STANDBY,
		  NULL);
	/* Reset before the next start even if standby did not take effect. */
	pm_runtime_put_sync_suspend(imx486->sd.dev);
}

static int imx486_enable_streams(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state, u32 pad,
				 u64 streams_mask)
{
	struct imx486 *imx486 = to_imx486(sd);
	int ret;

	ret = pm_runtime_resume_and_get(sd->dev);
	if (ret)
		return ret;

	ret = imx486_start_streaming(imx486);
	if (ret)
		imx486_stop_streaming(imx486);

	return ret;
}

static int imx486_disable_streams(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state, u32 pad,
				  u64 streams_mask)
{
	imx486_stop_streaming(to_imx486(sd));

	/* The PM reference is dropped; let the core clear its stream state. */
	return 0;
}

static int imx486_init_state(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *state)
{
	*v4l2_subdev_state_get_format(state, 0) = imx486_format;

	return 0;
}

static int imx486_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index)
		return -EINVAL;

	code->code = imx486_format.code;

	return 0;
}

static int imx486_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index || fse->code != imx486_format.code)
		return -EINVAL;

	fse->min_width = fse->max_width = IMX486_WIDTH;
	fse->min_height = fse->max_height = IMX486_HEIGHT;

	return 0;
}

static int imx486_set_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_format *fmt)
{
	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE &&
	    v4l2_subdev_is_streaming(sd))
		return -EBUSY;

	fmt->format = imx486_format;
	*v4l2_subdev_state_get_format(state, 0) = fmt->format;

	return 0;
}

static int imx486_get_selection(struct v4l2_subdev *sd,
				struct v4l2_subdev_state *state,
				struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_NATIVE_SIZE:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
		sel->r = (struct v4l2_rect){
			.width = IMX486_NATIVE_WIDTH,
			.height = IMX486_NATIVE_HEIGHT,
		};
		return 0;
	default:
		return -EINVAL;
	}
}

static int imx486_get_frame_interval(struct v4l2_subdev *sd,
				     struct v4l2_subdev_state *state,
				     struct v4l2_subdev_frame_interval *fi)
{
	fi->interval = imx486_frame_interval;

	return 0;
}

static int
imx486_enum_frame_interval(struct v4l2_subdev *sd,
			   struct v4l2_subdev_state *state,
			   struct v4l2_subdev_frame_interval_enum *fie)
{
	if (fie->index || fie->code != imx486_format.code ||
	    fie->width != IMX486_WIDTH || fie->height != IMX486_HEIGHT)
		return -EINVAL;

	fie->interval = imx486_frame_interval;

	return 0;
}

static int imx486_get_mbus_config(struct v4l2_subdev *sd, unsigned int pad,
				  struct v4l2_mbus_config *config)
{
	*config = imx486_bus_config;

	return 0;
}

static const struct v4l2_subdev_video_ops imx486_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_pad_ops imx486_pad_ops = {
	.enum_mbus_code = imx486_enum_mbus_code,
	.enum_frame_size = imx486_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = imx486_set_pad_format,
	.get_selection = imx486_get_selection,
	.get_frame_interval = imx486_get_frame_interval,
	.enum_frame_interval = imx486_enum_frame_interval,
	.get_mbus_config = imx486_get_mbus_config,
	.enable_streams = imx486_enable_streams,
	.disable_streams = imx486_disable_streams,
};

static const struct v4l2_subdev_ops imx486_subdev_ops = {
	.video = &imx486_video_ops,
	.pad = &imx486_pad_ops,
};

static const struct v4l2_subdev_internal_ops imx486_internal_ops = {
	.init_state = imx486_init_state,
};

static void imx486_add_fixed_control(struct v4l2_ctrl_handler *handler, u32 id,
				     s64 value)
{
	struct v4l2_ctrl *ctrl;

	ctrl = v4l2_ctrl_new_std(handler, NULL, id, value, value, 1, value);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
}

static int imx486_init_controls(struct imx486 *imx486)
{
	struct v4l2_ctrl_handler *handler = &imx486->ctrl_handler;
	struct v4l2_fwnode_device_properties props;
	int ret;

	ret = v4l2_fwnode_device_parse(imx486->sd.dev, &props);
	if (ret)
		return ret;

	ret = v4l2_ctrl_handler_init(handler, 9);
	if (ret)
		goto free_controls;

	imx486_add_fixed_control(handler, V4L2_CID_PIXEL_RATE,
				 IMX486_PIXEL_RATE);
	imx486_add_fixed_control(handler, V4L2_CID_HBLANK,
				 IMX486_LINE_LENGTH - IMX486_WIDTH);
	imx486_add_fixed_control(handler, V4L2_CID_VBLANK,
				 IMX486_FRAME_LENGTH - IMX486_HEIGHT);
	imx486_add_fixed_control(handler, V4L2_CID_HFLIP, 0);
	imx486_add_fixed_control(handler, V4L2_CID_VFLIP, 0);
	imx486->image_controls[0] =
		v4l2_ctrl_new_std(handler, &imx486_ctrl_ops, V4L2_CID_EXPOSURE,
				  IMX486_EXPOSURE_MIN, IMX486_EXPOSURE_DEFAULT,
				  1, IMX486_EXPOSURE_DEFAULT);
	imx486->image_controls[1] = v4l2_ctrl_new_std(handler, &imx486_ctrl_ops,
						      V4L2_CID_ANALOGUE_GAIN, 0,
						      IMX486_ANALOGUE_GAIN_MAX,
						      1, 0);
	if (handler->error) {
		ret = handler->error;
		goto free_controls;
	}
	v4l2_ctrl_cluster(ARRAY_SIZE(imx486->image_controls),
			  imx486->image_controls);

	ret = v4l2_ctrl_new_fwnode_properties(handler, NULL, &props);
	if (ret)
		goto free_controls;

	imx486->sd.ctrl_handler = handler;

	return 0;

free_controls:
	v4l2_ctrl_handler_free(handler);
	return ret;
}

static int imx486_check_endpoint(struct device *dev)
{
	const struct v4l2_mbus_config_mipi_csi2 *expected =
		&imx486_bus_config.bus.mipi_csi2;
	struct v4l2_fwnode_endpoint ep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *endpoint;
	int ret;

	endpoint = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!endpoint)
		return dev_err_probe(dev, -EINVAL, "missing CSI-2 endpoint\n");

	ret = v4l2_fwnode_endpoint_alloc_parse(endpoint, &ep);
	fwnode_handle_put(endpoint);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to parse CSI-2 endpoint\n");

	if (ep.bus.mipi_csi2.num_data_lanes != expected->num_data_lanes ||
	    ep.bus.mipi_csi2.clock_lane != expected->clock_lane ||
	    ep.bus.mipi_csi2.flags != expected->flags ||
	    memcmp(ep.bus.mipi_csi2.data_lanes, expected->data_lanes,
		   expected->num_data_lanes) ||
	    ep.nr_of_link_frequencies != 1 ||
	    ep.link_frequencies[0] != IMX486_LINK_FREQ)
		ret = dev_err_probe(
			dev, -EINVAL,
			"expected four CSI-2 data lanes at 252 MHz\n");

	v4l2_fwnode_endpoint_free(&ep);

	return ret;
}

static int imx486_get_resources(struct imx486 *imx486)
{
	struct device *dev = imx486->sd.dev;
	unsigned int i;
	int ret;

	imx486->xclk = devm_v4l2_sensor_clk_get(dev, "xclk");
	if (IS_ERR(imx486->xclk))
		return dev_err_probe(dev, PTR_ERR(imx486->xclk),
				     "failed to get xclk\n");
	if (clk_get_rate(imx486->xclk) != IMX486_XCLK_RATE)
		return dev_err_probe(dev, -EINVAL, "xclk must be 24 MHz\n");

	for (i = 0; i < ARRAY_SIZE(imx486->supplies); i++)
		imx486->supplies[i].supply = imx486_supply_sequence[i].name;

	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(imx486->supplies),
				      imx486->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get supplies\n");

	imx486->reset = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(imx486->reset))
		return dev_err_probe(dev, PTR_ERR(imx486->reset),
				     "failed to get reset GPIO\n");
	if (!gpiod_is_active_low(imx486->reset))
		return dev_err_probe(dev, -EINVAL,
				     "reset must be active low\n");

	ret = gpiod_direction_output(imx486->reset, 1);
	if (ret)
		return dev_err_probe(dev, ret, "failed to assert reset\n");

	return 0;
}

static int imx486_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct imx486 *imx486;
	int ret;

	ret = imx486_check_endpoint(dev);
	if (ret)
		return ret;

	imx486 = devm_kzalloc(dev, sizeof(*imx486), GFP_KERNEL);
	if (!imx486)
		return -ENOMEM;

	v4l2_i2c_subdev_init(&imx486->sd, client, &imx486_subdev_ops);
	imx486->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(imx486->regmap))
		return dev_err_probe(dev, PTR_ERR(imx486->regmap),
				     "failed to initialize CCI regmap\n");

	ret = imx486_get_resources(imx486);
	if (ret)
		return ret;

	ret = imx486_power_on(dev);
	if (ret)
		return dev_err_probe(dev, ret, "failed to power on sensor\n");

	ret = imx486_identify(imx486);
	if (ret)
		goto power_off;

	ret = imx486_init_controls(imx486);
	if (ret)
		goto power_off;

	imx486->sd.internal_ops = &imx486_internal_ops;
	imx486->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	imx486->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	imx486->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&imx486->sd.entity, 1, &imx486->pad);
	if (ret)
		goto free_controls;

	imx486->sd.state_lock = imx486->ctrl_handler.lock;
	ret = v4l2_subdev_init_finalize(&imx486->sd);
	if (ret)
		goto clean_entity;

	ret = pm_runtime_set_active(dev);
	if (ret)
		goto clean_subdev;
	pm_runtime_get_noresume(dev);
	pm_runtime_enable(dev);

	ret = v4l2_async_register_subdev_sensor(&imx486->sd);
	if (ret)
		goto disable_pm;

	pm_runtime_put_sync_suspend(dev);

	return 0;

disable_pm:
	pm_runtime_disable(dev);
	pm_runtime_put_noidle(dev);
	pm_runtime_set_suspended(dev);
clean_subdev:
	v4l2_subdev_cleanup(&imx486->sd);
clean_entity:
	media_entity_cleanup(&imx486->sd.entity);
free_controls:
	v4l2_ctrl_handler_free(&imx486->ctrl_handler);
power_off:
	imx486_power_off(dev);
	return ret;
}

static void imx486_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx486 *imx486 = to_imx486(sd);
	struct device *dev = &client->dev;

	v4l2_async_unregister_subdev(sd);
	pm_runtime_disable(dev);
	if (v4l2_subdev_is_streaming(sd))
		pm_runtime_put_noidle(dev);
	imx486_power_off(dev);
	pm_runtime_set_suspended(dev);

	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&imx486->ctrl_handler);
}

static const struct dev_pm_ops imx486_pm_ops = {
	.runtime_suspend = imx486_power_off,
	.runtime_resume = imx486_power_on,
};

static const struct of_device_id imx486_of_match[] = {
	{ .compatible = "sony,imx486" },
	{}
};
MODULE_DEVICE_TABLE(of, imx486_of_match);

static struct i2c_driver imx486_i2c_driver = {
	.driver = {
		.name = "imx486",
		.of_match_table = imx486_of_match,
		.pm = pm_ptr(&imx486_pm_ops),
	},
	.probe = imx486_probe,
	.remove = imx486_remove,
};
module_i2c_driver(imx486_i2c_driver);

MODULE_AUTHOR("Gianluca Boiano <morf3089@gmail.com>");
MODULE_AUTHOR("Yeh, Andy");
MODULE_AUTHOR("Chiang, Alan");
MODULE_AUTHOR("Chen, Jason");
MODULE_AUTHOR("Daisy lab adaptation");
MODULE_DESCRIPTION("Sony IMX486 CMOS image sensor driver");
MODULE_LICENSE("GPL");
