/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / grey windowing filter.
 *
 *  Turns 16-bit grey pictures - medical images, scientific ones - into RGB
 *  for display: masks the stored bits, extends the sign, applies a linear
 *  rescale, then a window, as DICOM defines them (PS3.3 C.11.1 Modality LUT,
 *  C.11.2 VOI LUT: LINEAR, LINEAR_EXACT and SIGMOID), and inverts for
 *  pictures whose 0 is white. The window comes from the pid; without one the
 *  picture's own range is used.
 *
 *  It reads what its source declares, as pid properties:
 *    BitsStored (uint), PixelSigned (bool), RescaleSlope, RescaleIntercept,
 *    WindowCenter, WindowWidth (double), VOILUTFunction (string),
 *    GreyInverted (bool)
 *  Its arguments, when given, take precedence over them.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <math.h>
#include <string.h>

/* one sample per pixel, 16-bit little endian, the stored value right-aligned */
#ifndef GF_PIXEL_GREY16
#define GF_PIXEL_GREY16 GF_4CC('G', 'R', '1', '6')
#endif

enum
{
	VOI_LINEAR = 0,
	VOI_LINEAR_EXACT,
	VOI_SIGMOID
};

typedef struct
{
	/* arguments: a width of 0 means "the one the source gives, or none" */
	Double wc, ww;

	GF_FilterPid *ipid, *opid;
	u32 width, height, stride, bits;
	Bool is_signed, inverted, has_window;
	Double slope, intercept, center, wwidth;
	u32 function;
} GF_GreyWinCtx;

static Double prop_double(GF_FilterPid *pid, const char *name, Double def)
{
	const GF_PropertyValue *p = gf_filter_pid_get_property_str(pid, name);
	if (!p)
		return def;
	switch (p->type)
	{
	case GF_PROP_DOUBLE: return p->value.number;
	case GF_PROP_FLOAT: return FIX2FLT(p->value.fnumber);
	case GF_PROP_UINT: return p->value.uint;
	case GF_PROP_SINT: return p->value.sint;
	default: return def;
	}
}

static Bool prop_bool(GF_FilterPid *pid, const char *name)
{
	const GF_PropertyValue *p = gf_filter_pid_get_property_str(pid, name);
	return (p && p->type == GF_PROP_BOOL) ? p->value.boolean : GF_FALSE;
}

static GF_Err greywin_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	GF_GreyWinCtx *ctx = (GF_GreyWinCtx *)gf_filter_get_udta(filter);
	const GF_PropertyValue *p;

	if (is_remove)
	{
		if (ctx->opid)
		{
			gf_filter_pid_remove(ctx->opid);
			ctx->opid = NULL;
		}
		ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;
	ctx->ipid = pid;

	p = gf_filter_pid_get_property(pid, GF_PROP_PID_WIDTH);
	ctx->width = p ? p->value.uint : 0;
	p = gf_filter_pid_get_property(pid, GF_PROP_PID_HEIGHT);
	ctx->height = p ? p->value.uint : 0;
	p = gf_filter_pid_get_property(pid, GF_PROP_PID_STRIDE);
	ctx->stride = (p && p->value.uint) ? p->value.uint : ctx->width * 2;

	ctx->bits = (u32)prop_double(pid, "BitsStored", 16);
	if (!ctx->bits || ctx->bits > 16)
		ctx->bits = 16;
	ctx->is_signed = prop_bool(pid, "PixelSigned");
	ctx->inverted = prop_bool(pid, "GreyInverted");
	ctx->slope = prop_double(pid, "RescaleSlope", 1);
	if (ctx->slope == 0)
		ctx->slope = 1;
	ctx->intercept = prop_double(pid, "RescaleIntercept", 0);
	ctx->center = prop_double(pid, "WindowCenter", 0);
	ctx->wwidth = prop_double(pid, "WindowWidth", 0);
	ctx->has_window = ctx->wwidth >= 1;
	if (ctx->ww >= 1)
	{
		ctx->center = ctx->wc;
		ctx->wwidth = ctx->ww;
		ctx->has_window = GF_TRUE;
	}
	ctx->function = VOI_LINEAR;
	p = gf_filter_pid_get_property_str(pid, "VOILUTFunction");
	if (p && p->type == GF_PROP_STRING && p->value.string)
	{
		if (!strcmp(p->value.string, "LINEAR_EXACT"))
			ctx->function = VOI_LINEAR_EXACT;
		else if (!strcmp(p->value.string, "SIGMOID"))
			ctx->function = VOI_SIGMOID;
	}

	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);
	gf_filter_pid_copy_properties(ctx->opid, pid);
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_PIXFMT, &PROP_UINT(GF_PIXEL_RGB));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STRIDE, &PROP_UINT(ctx->width * 3));
	return GF_OK;
}

/* the modality value of a stored one */
static Double modality(const GF_GreyWinCtx *ctx, u16 raw)
{
	u32 mask = (ctx->bits == 16) ? 0xFFFF : ((1u << ctx->bits) - 1);
	s32 v = (s32)(raw & mask);
	if (ctx->is_signed && (v & (1 << (ctx->bits - 1))))
		v -= (s32)(1u << ctx->bits);
	return v * ctx->slope + ctx->intercept;
}

/* PS3.3 C.11.2.1.2 and C.11.2.1.3, to 0..255, or 255..0 for a picture
 * whose 0 is white. LINEAR is computed as a slope from the left border,
 * truncated, as DCMTK does: the standard leaves the rounding open, and the
 * two then give the same pixels. */
static u8 voi(const GF_GreyWinCtx *ctx, Double x, Double c, Double w)
{
	Double lo = ctx->inverted ? 255 : 0, hi = ctx->inverted ? 0 : 255, y;
	switch (ctx->function)
	{
	case VOI_SIGMOID:
		y = lo + (hi - lo) / (1 + exp(-4 * (x - c) / w));
		break;
	case VOI_LINEAR_EXACT:
		if (x <= c - w / 2)
			return (u8)lo;
		if (x > c + w / 2)
			return (u8)hi;
		y = lo + ((x - c) / w + 0.5) * (hi - lo);
		break;
	default:
	{
		Double left = c - 0.5 - (w - 1) / 2, right = c - 0.5 + (w - 1) / 2;
		if (x <= left)
			return (u8)lo;
		if (x > right)
			return (u8)hi;
		if (w <= 1)
			return (u8)hi;
		y = lo + (x - left) * ((hi - lo) / (w - 1));
		break;
	}
	}
	return y <= 0 ? 0 : y >= 255 ? 255 : (u8)y;
}

static GF_Err greywin_process(GF_Filter *filter)
{
	GF_GreyWinCtx *ctx = (GF_GreyWinCtx *)gf_filter_get_udta(filter);
	GF_FilterPacket *pck, *dst;
	const u8 *data;
	u8 *out, *lut;
	u32 size, x, y;
	Double c = ctx->center, w = ctx->wwidth;
	s32 lo = 0x7FFFFFFF, hi = -0x7FFFFFFF;
	u32 i;

	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (gf_filter_pid_is_eos(ctx->ipid))
		{
			gf_filter_pid_set_eos(ctx->opid);
			return GF_EOS;
		}
		return GF_OK;
	}
	data = gf_filter_pck_get_data(pck, &size);
	if (!data || !ctx->width || !ctx->height || size < ctx->stride * (ctx->height - 1) + ctx->width * 2)
	{
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[GreyWin] Picture of %u bytes for %ux%u\n", size, ctx->width, ctx->height));
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_NON_COMPLIANT_BITSTREAM;
	}

	/* every stored value goes through the same chain: a table of 65536 */
	lut = (u8 *)gf_malloc(65536);
	if (!lut)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_OUT_OF_MEM;
	}
	if (!ctx->has_window)
	{
		/* the range of the picture, as DICOM viewers do without a window:
		 * centre and width of the min-max window, in modality values */
		Double mlo, mhi;
		for (y = 0; y < ctx->height; y++)
		{
			const u8 *row = data + y * ctx->stride;
			for (x = 0; x < ctx->width; x++)
			{
				u32 mask = (ctx->bits == 16) ? 0xFFFF : ((1u << ctx->bits) - 1);
				s32 v = (s32)((row[2 * x] | (row[2 * x + 1] << 8)) & mask);
				if (ctx->is_signed && (v & (1 << (ctx->bits - 1))))
					v -= (s32)(1u << ctx->bits);
				if (v < lo) lo = v;
				if (v > hi) hi = v;
			}
		}
		mlo = lo * ctx->slope + ctx->intercept;
		mhi = hi * ctx->slope + ctx->intercept;
		if (mlo > mhi)
		{
			Double t = mlo;
			mlo = mhi;
			mhi = t;
		}
		c = (mlo + mhi + 1) / 2;
		w = mhi - mlo + 1;
	}
	for (i = 0; i < 65536; i++)
		lut[i] = voi(ctx, modality(ctx, (u16)i), c, w);

	dst = gf_filter_pck_new_alloc(ctx->opid, ctx->width * 3 * ctx->height, &out);
	if (!dst)
	{
		gf_free(lut);
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_OUT_OF_MEM;
	}
	for (y = 0; y < ctx->height; y++)
	{
		const u8 *row = data + y * ctx->stride;
		u8 *o = out + y * ctx->width * 3;
		for (x = 0; x < ctx->width; x++, o += 3)
			o[0] = o[1] = o[2] = lut[row[2 * x] | (row[2 * x + 1] << 8)];
	}
	gf_free(lut);
	gf_filter_pck_merge_properties(pck, dst);
	gf_filter_pck_send(dst);
	gf_filter_pid_drop_packet(ctx->ipid);
	return GF_OK;
}

/* the output is RGB and nothing else: confirm it, refuse the rest */
static GF_Err greywin_reconfigure_output(GF_Filter *filter, GF_FilterPid *pid)
{
	const GF_PropertyValue *p;
	GF_GreyWinCtx *ctx = (GF_GreyWinCtx *)gf_filter_get_udta(filter);

	if (ctx->opid != pid)
		return GF_BAD_PARAM;
	p = gf_filter_pid_caps_query(pid, GF_PROP_PID_PIXFMT);
	if (p && p->value.uint != GF_PIXEL_RGB)
		return GF_NOT_SUPPORTED;
	p = gf_filter_pid_caps_query(pid, GF_PROP_PID_CODECID);
	if (p && p->value.uint != GF_CODECID_RAW)
		return GF_NOT_SUPPORTED;
	return GF_OK;
}

static const GF_FilterCapability GreyWinCaps[] =
	{
		CAP_UINT(GF_CAPS_INPUT_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_VISUAL),
		CAP_UINT(GF_CAPS_INPUT_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
		/* RECONFIG lets the session load this filter by itself between a
		 * source of 16-bit grey and a sink that wants RGB */
		{GF_PROP_PID_PIXFMT, {GF_PROP_UINT, {.uint = GF_PIXEL_GREY16}}, NULL,
		 GF_CAPFLAG_IN_BUNDLE | GF_CAPFLAG_INPUT | GF_CAPFLAG_RECONFIG},
		{GF_PROP_PID_PIXFMT, {GF_PROP_UINT, {.uint = GF_PIXEL_RGB}}, NULL,
		 GF_CAPFLAG_IN_BUNDLE | GF_CAPFLAG_OUTPUT | GF_CAPFLAG_RECONFIG},
};

#define OFFS(_n) #_n, offsetof(GF_GreyWinCtx, _n)
static const GF_FilterArgs GreyWinArgs[] =
	{
		{OFFS(wc), "window centre, in rescaled values; used with ww", GF_PROP_DOUBLE, "0", NULL, 0},
		{OFFS(ww), "window width, in rescaled values; 0 takes the window of the source or, without one, the range of the picture", GF_PROP_DOUBLE, "0", NULL, 0},
		{0}};

GF_FilterRegister GreyWinRegister = {
	.name = "greywin",
	GF_FS_SET_DESCRIPTION("16-bit grey windowing")
		GF_FS_SET_HELP("This filter turns 16-bit grey pictures into RGB for display: it masks the stored bits, extends the sign, applies the rescale and the window its source declares - DICOM's Modality and VOI LUTs: LINEAR, LINEAR_EXACT, SIGMOID - and inverts MONOCHROME1 pictures. Without a window, the range of the picture is shown.")
			.private_size = sizeof(GF_GreyWinCtx),
	.args = GreyWinArgs,
	SETCAPS(GreyWinCaps),
	.configure_pid = greywin_configure_pid,
	.reconfigure_output = greywin_reconfigure_output,
	.process = greywin_process,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE greywin_register(GF_FilterSession *session)
{
	return &GreyWinRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_greywin(void)
{
	gf_filter_auto_register("greywin", greywin_register);
}
