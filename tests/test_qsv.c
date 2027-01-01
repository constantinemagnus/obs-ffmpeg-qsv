#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <obs.h>
#include <obs-module.h>
#include <util/platform.h>
#include <util/text-lookup.h>
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>

#include "obs-ffmpeg-opts.h"
#include "obs-ffmpeg-qsv.h"

/* Stub for direct unit-test linkage (the real .so uses OBS_MODULE_USE_DEFAULT_LOCALE). */
const char *obs_module_text(const char *val)
{
	return val;
}

static int g_failures = 0;

#define CHECK(cond)                                                                      \
	do {                                                                             \
		if (!(cond)) {                                                           \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			g_failures++;                                                    \
		}                                                                        \
	} while (0)

#define CHECK_STR(a, b)                                                                                       \
	do {                                                                                                  \
		const char *_a = (a);                                                                         \
		const char *_b = (b);                                                                         \
		if (!_a || !_b || strcmp(_a, _b) != 0) {                                                      \
			fprintf(stderr, "FAIL %s:%d: '%s' != '%s'\n", __FILE__, __LINE__, _a ? _a : "(null)", \
				_b ? _b : "(null)");                                                          \
			g_failures++;                                                                         \
		}                                                                                             \
	} while (0)

static void test_options_parser(void)
{
	struct qsv_ffmpeg_options opts = qsv_parse_ffmpeg_options(NULL);
	CHECK(opts.count == 0);
	qsv_free_ffmpeg_options(&opts);

	opts = qsv_parse_ffmpeg_options("   \t  ");
	CHECK(opts.count == 0);
	qsv_free_ffmpeg_options(&opts);

	opts = qsv_parse_ffmpeg_options(
		"extbrc=1 low_power=true qsv_params=key1=val1:key2=val2 quoted=\"hello world\" malformed =empty tile_cols=2");
	CHECK(opts.count == 5);
	if (opts.count == 5) {
		CHECK_STR(opts.options[0].name, "extbrc");
		CHECK_STR(opts.options[0].value, "1");
		CHECK_STR(opts.options[1].name, "low_power");
		CHECK_STR(opts.options[1].value, "true");
		CHECK_STR(opts.options[2].name, "qsv_params");
		CHECK_STR(opts.options[2].value, "key1=val1:key2=val2");
		CHECK_STR(opts.options[3].name, "quoted");
		CHECK_STR(opts.options[3].value, "hello world");
		CHECK_STR(opts.options[4].name, "tile_cols");
		CHECK_STR(opts.options[4].value, "2");
	}
	qsv_free_ffmpeg_options(&opts);
	CHECK(opts.count == 0 && opts.options == NULL);
}

static void test_presets_and_formats(void)
{
	CHECK_STR(qsv_preset_to_ffmpeg("veryfast"), "veryfast");
	CHECK_STR(qsv_preset_to_ffmpeg("faster"), "faster");
	CHECK_STR(qsv_preset_to_ffmpeg("fast"), "fast");
	CHECK_STR(qsv_preset_to_ffmpeg("medium"), "medium");
	CHECK_STR(qsv_preset_to_ffmpeg("slow"), "slow");
	CHECK_STR(qsv_preset_to_ffmpeg("slower"), "slower");
	CHECK_STR(qsv_preset_to_ffmpeg("veryslow"), "veryslow");
	CHECK_STR(qsv_preset_to_ffmpeg("low"), "veryfast");
	CHECK_STR(qsv_preset_to_ffmpeg("high"), "veryslow");
	CHECK_STR(qsv_preset_to_ffmpeg("TU1"), "veryslow");
	CHECK_STR(qsv_preset_to_ffmpeg("TU7"), "veryfast");
	CHECK_STR(qsv_preset_to_ffmpeg(""), "medium");
	CHECK_STR(qsv_preset_to_ffmpeg(NULL), "medium");
	CHECK_STR(qsv_preset_to_ffmpeg("unknown"), "medium");

	CHECK(qsv_valid_video_format(VIDEO_FORMAT_NV12));
	CHECK(qsv_valid_video_format(VIDEO_FORMAT_P010));
	CHECK(!qsv_valid_video_format(VIDEO_FORMAT_I420));
	CHECK(!qsv_valid_video_format(VIDEO_FORMAT_RGBA));

	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_I420, false) == VIDEO_FORMAT_NV12);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_NV12, false) == VIDEO_FORMAT_NV12);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_I010, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_P010, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_I210, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_I412, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_YA2L, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_V210, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NONE, VIDEO_FORMAT_R10L, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_P010, VIDEO_FORMAT_NV12, false) == VIDEO_FORMAT_P010);
	CHECK(qsv_select_video_format(VIDEO_FORMAT_NV12, VIDEO_FORMAT_NV12, true) == VIDEO_FORMAT_P010);

	const char *err = NULL;
	CHECK(qsv_validate_input_format(VIDEO_FORMAT_NV12, VIDEO_CS_709, &err));
	CHECK(qsv_validate_input_format(VIDEO_FORMAT_P010, VIDEO_CS_2100_PQ, &err));
	CHECK(qsv_validate_input_format(VIDEO_FORMAT_I010, VIDEO_CS_2100_HLG, &err));
	CHECK(qsv_validate_input_format(VIDEO_FORMAT_I210, VIDEO_CS_2100_PQ, &err));
	CHECK(qsv_validate_input_format(VIDEO_FORMAT_I412, VIDEO_CS_2100_PQ, &err));
	CHECK(qsv_validate_input_format(VIDEO_FORMAT_YA2L, VIDEO_CS_2100_HLG, &err));
	CHECK(!qsv_validate_input_format(VIDEO_FORMAT_NV12, VIDEO_CS_2100_PQ, &err));
	CHECK_STR(err, "QSV.8bitUnsupportedHdr");
	CHECK(!qsv_validate_input_format(VIDEO_FORMAT_P216, VIDEO_CS_709, &err));
	CHECK_STR(err, "QSV.16bitUnsupported");
}

static void test_hdr_metadata_and_frame_buffer(void)
{
	AVFrame *frame = av_frame_alloc();
	CHECK(frame != NULL);
	frame->format = AV_PIX_FMT_P010LE;
	frame->width = 64;
	frame->height = 64;
	frame->color_primaries = AVCOL_PRI_BT2020;
	frame->color_trc = AVCOL_TRC_SMPTE2084;
	frame->colorspace = AVCOL_SPC_BT2020_NCL;

	CHECK(qsv_attach_hdr_pq_metadata(frame, 1200.0f));

	const AVFrameSideData *mdcv_sd = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
	const AVFrameSideData *cll_sd = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
	CHECK(mdcv_sd != NULL && cll_sd != NULL);
	if (mdcv_sd && cll_sd) {
		const AVMasteringDisplayMetadata *mdcv = (const AVMasteringDisplayMetadata *)mdcv_sd->data;
		const AVContentLightMetadata *cll = (const AVContentLightMetadata *)cll_sd->data;
		CHECK(mdcv->has_primaries == 1);
		CHECK(mdcv->has_luminance == 1);
		CHECK(mdcv->display_primaries[0][0].num == 35400 && mdcv->display_primaries[0][0].den == 50000);
		CHECK(mdcv->white_point[0].num == 15635 && mdcv->white_point[0].den == 50000);
		CHECK(mdcv->min_luminance.num == 0);
		CHECK(mdcv->max_luminance.num == 1200 && mdcv->max_luminance.den == 1);
		CHECK(cll->MaxCLL == 1200 && cll->MaxFALL == 1200);
	}

	/* Allocate initial buffer via qsv_prepare_frame_buffer */
	CHECK(qsv_prepare_frame_buffer(frame, 32) == 0);
	CHECK(frame->buf[0] != NULL && frame->data[0] != NULL);
	uint8_t *orig_ptr = frame->data[0];
	frame->data[0][0] = 0x5A;

	/* Writable frame must reuse existing buffer without realloc */
	CHECK(qsv_prepare_frame_buffer(frame, 32) == 0);
	CHECK(frame->data[0] == orig_ptr);

	/* When another reference holds the frame (as QSV async surfaces do),
	 * qsv_prepare_frame_buffer allocates fresh storage without modifying the held frame
	 * and preserves format/color/HDR side data. */
	AVFrame *held = av_frame_alloc();
	CHECK(held != NULL && av_frame_ref(held, frame) == 0);
	CHECK(!av_frame_is_writable(frame));

	CHECK(qsv_prepare_frame_buffer(frame, 32) == 0);
	CHECK(av_frame_is_writable(frame));
	CHECK(frame->data[0] != orig_ptr);
	frame->data[0][0] = 0xA5;
	CHECK(held->data[0][0] == 0x5A);
	CHECK(frame->color_trc == AVCOL_TRC_SMPTE2084);
	CHECK(av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA) != NULL);
	CHECK(av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL) != NULL);

	av_frame_free(&held);
	av_frame_free(&frame);
}

static AVCodecContext *alloc_ctx(const char *name)
{
	const AVCodec *codec = avcodec_find_encoder_by_name(name);
	CHECK(codec != NULL);
	if (!codec)
		return NULL;
	AVCodecContext *ctx = avcodec_alloc_context3(codec);
	CHECK(ctx != NULL);
	return ctx;
}

static void test_codec_configuration(enum qsv_codec_type codec_type, const char *ffmpeg_name)
{
	struct video_output_info voi = {0};
	voi.format = VIDEO_FORMAT_NV12;
	voi.colorspace = VIDEO_CS_709;
	voi.range = VIDEO_RANGE_PARTIAL;
	voi.fps_num = 60000;
	voi.fps_den = 1001;

	struct video_scale_info info = {
		.format = VIDEO_FORMAT_NV12,
		.colorspace = VIDEO_CS_709,
		.range = VIDEO_RANGE_PARTIAL,
	};

	/* 1. CBR + low preset + keyint 2s + 2 B-frames */
	{
		AVCodecContext *ctx = alloc_ctx(ffmpeg_name);
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "rate_control", "CBR");
		obs_data_set_int(s, "bitrate", 8000);
		obs_data_set_string(s, "preset", "low");
		obs_data_set_int(s, "keyint_sec", 2);
		obs_data_set_int(s, "bf", 2);

		struct qsv_applied_config cfg = {0};
		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, &cfg));
		CHECK(ctx->width == 1920);
		CHECK(ctx->height == 1080);
		CHECK(ctx->time_base.num == 1 && ctx->time_base.den == 60000);
		CHECK(ctx->framerate.num == 60000 && ctx->framerate.den == 1001);
		CHECK(ctx->pix_fmt == AV_PIX_FMT_NV12);
		CHECK(ctx->bit_rate == 8000000);
		CHECK(ctx->rc_max_rate == 8000000);
		CHECK(ctx->rc_buffer_size == 8000000);
		CHECK(ctx->global_quality == 0);
		CHECK((ctx->flags & AV_CODEC_FLAG_QSCALE) == 0);
		CHECK(ctx->max_b_frames == 2);
		CHECK(ctx->gop_size == (2 * 60000 / 1001));
		CHECK((ctx->flags & AV_CODEC_FLAG_CLOSED_GOP) != 0);
		CHECK(ctx->color_primaries == AVCOL_PRI_BT709);
		CHECK(ctx->color_trc == AVCOL_TRC_BT709);
		CHECK(ctx->colorspace == AVCOL_SPC_BT709);
		CHECK(ctx->color_range == AVCOL_RANGE_MPEG);

		if (codec_type == QSV_CODEC_AV1)
			CHECK((ctx->flags & AV_CODEC_FLAG_GLOBAL_HEADER) != 0);
		else
			CHECK((ctx->flags & AV_CODEC_FLAG_GLOBAL_HEADER) == 0);

		int64_t val = -1;
		CHECK(av_opt_get_int(ctx->priv_data, "preset", 0, &val) == 0);
		CHECK(val == 7); /* veryfast */
		CHECK(av_opt_get_int(ctx->priv_data, "forced_idr", 0, &val) == 0);
		CHECK(val == 1);
		CHECK(av_opt_get_int(ctx->priv_data, "adaptive_i", 0, &val) == 0);
		CHECK(val == 0);
		CHECK(av_opt_get_int(ctx->priv_data, "profile", 0, &val) == 0);
		if (codec_type == QSV_CODEC_HEVC)
			CHECK(val == 1); /* main */
		else
			CHECK(val == 0); /* unknown/auto left untouched for av1_qsv */

		/* Custom ffmpeg_opts must still be able to override keyint_sec strict-GOP defaults */
		obs_data_set_string(s, "ffmpeg_opts", "forced_idr=0 adaptive_i=1");
		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, &cfg));
		CHECK(av_opt_get_int(ctx->priv_data, "forced_idr", 0, &val) == 0 && val == 0);
		CHECK(av_opt_get_int(ctx->priv_data, "adaptive_i", 0, &val) == 0 && val == 1);

		obs_data_release(s);
		avcodec_free_context(&ctx);
	}

	/* 1b. keyint_sec == 0 (auto) leaves closed GOP, forced_idr, and adaptive_i at defaults */
	{
		AVCodecContext *ctx = alloc_ctx(ffmpeg_name);
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "rate_control", "CBR");
		obs_data_set_int(s, "bitrate", 8000);
		obs_data_set_int(s, "keyint_sec", 0);

		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, NULL));
		CHECK((ctx->flags & AV_CODEC_FLAG_CLOSED_GOP) == 0);

		int64_t val = -99;
		CHECK(av_opt_get_int(ctx->priv_data, "forced_idr", 0, &val) == 0 && val == 0);
		CHECK(av_opt_get_int(ctx->priv_data, "adaptive_i", 0, &val) == 0 && val == -1);

		obs_data_release(s);
		avcodec_free_context(&ctx);
	}

	/* 2. VBR + high preset + valid max_bitrate and <= bitrate fallback */
	{
		AVCodecContext *ctx = alloc_ctx(ffmpeg_name);
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "rate_control", "VBR");
		obs_data_set_int(s, "bitrate", 6000);
		obs_data_set_int(s, "max_bitrate", 12000);
		obs_data_set_string(s, "preset", "high");
		obs_data_set_int(s, "bf", 4);

		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 2560, 1440, NULL));
		CHECK(ctx->bit_rate == 6000000);
		CHECK(ctx->rc_max_rate == 12000000);
		CHECK(ctx->rc_buffer_size == 12000000);
		CHECK(ctx->global_quality == 0);
		CHECK((ctx->flags & AV_CODEC_FLAG_QSCALE) == 0);
		CHECK(ctx->max_b_frames == 4);

		int64_t val = -1;
		CHECK(av_opt_get_int(ctx->priv_data, "preset", 0, &val) == 0);
		CHECK(val == 1); /* veryslow */

		/* Guard when max_bitrate <= bitrate in VBR: must NOT silently become CBR */
		obs_data_set_int(s, "max_bitrate", 6000);
		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 2560, 1440, NULL));
		CHECK(ctx->bit_rate == 6000000);
		CHECK(ctx->rc_max_rate == 0);
		CHECK(ctx->rc_buffer_size == 6000000);

		/* Dynamic bitrate update must preserve initial rc_buffer_size for MFXVideoENCODE_Reset */
		obs_data_set_int(s, "bitrate", 7500);
		obs_data_set_int(s, "max_bitrate", 15000);
		CHECK(qsv_apply_dynamic_bitrate(ctx, s));
		CHECK(ctx->bit_rate == 7500000);
		CHECK(ctx->rc_max_rate == 15000000);
		CHECK(ctx->rc_buffer_size == 6000000);

		/* Negative max_bitrate and clamp-to-equal VBR guard */
		obs_data_set_int(s, "bitrate", 6000);
		obs_data_set_int(s, "max_bitrate", -500);
		CHECK(qsv_apply_dynamic_bitrate(ctx, s));
		CHECK(ctx->bit_rate == 6000000);
		CHECK(ctx->rc_max_rate == 0);
		CHECK(ctx->rc_buffer_size == 6000000);

		obs_data_set_int(s, "bitrate", 300000);
		obs_data_set_int(s, "max_bitrate", 400000);
		CHECK(qsv_apply_dynamic_bitrate(ctx, s));
		CHECK(ctx->bit_rate == 300000000);
		CHECK(ctx->rc_max_rate == 0);
		CHECK(ctx->rc_buffer_size == 6000000);

		/* Deprecated cbr=true must stay CBR across both create and dynamic update, preserving rc_buffer_size */
		obs_data_set_bool(s, "cbr", true);
		obs_data_set_string(s, "rate_control", "VBR");
		obs_data_set_int(s, "bitrate", 5000);
		obs_data_set_int(s, "max_bitrate", 12000);
		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, NULL));
		CHECK(ctx->bit_rate == 5000000 && ctx->rc_max_rate == 5000000 && ctx->rc_buffer_size == 5000000);
		obs_data_set_int(s, "bitrate", 8500);
		CHECK(qsv_apply_dynamic_bitrate(ctx, s));
		CHECK(ctx->bit_rate == 8500000 && ctx->rc_max_rate == 8500000 && ctx->rc_buffer_size == 5000000);

		obs_data_release(s);
		avcodec_free_context(&ctx);
	}

	/* 3. CQP mode (AV1 scaled x4 * FF_QP2LAMBDA, HEVC direct * FF_QP2LAMBDA, QSCALE set) */
	{
		AVCodecContext *ctx = alloc_ctx(ffmpeg_name);
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "rate_control", "CQP");
		obs_data_set_int(s, "cqp", 28);
		obs_data_set_string(s, "preset", "medium");

		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, NULL));
		CHECK((ctx->flags & AV_CODEC_FLAG_QSCALE) != 0);
		CHECK(ctx->bit_rate == 0);
		CHECK(ctx->rc_max_rate == 0);
		CHECK(ctx->rc_buffer_size == 0);
		int expected_qp = (codec_type == QSV_CODEC_AV1) ? (28 * 4) : 28;
		CHECK(ctx->global_quality == expected_qp * FF_QP2LAMBDA);

		int64_t val = -1;
		CHECK(av_opt_get_int(ctx->priv_data, "preset", 0, &val) == 0);
		CHECK(val == 4); /* medium */

		/* Dynamic update on a CQP session must not mutate bit_rate */
		obs_data_set_string(s, "rate_control", "CBR");
		obs_data_set_int(s, "bitrate", 8000);
		CHECK(qsv_apply_dynamic_bitrate(ctx, s));
		CHECK(ctx->bit_rate == 0 && ctx->rc_max_rate == 0 && ctx->rc_buffer_size == 0);

		obs_data_release(s);
		avcodec_free_context(&ctx);
	}

	/* 4. ICQ mode (direct global_quality 1..51, NO QSCALE, bit_rate/rc_max_rate == 0) */
	{
		AVCodecContext *ctx = alloc_ctx(ffmpeg_name);
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "rate_control", "ICQ");
		obs_data_set_int(s, "icq_quality", 24);
		obs_data_set_string(s, "preset", "medium");

		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, NULL));
		CHECK((ctx->flags & AV_CODEC_FLAG_QSCALE) == 0);
		CHECK(ctx->bit_rate == 0);
		CHECK(ctx->rc_max_rate == 0);
		CHECK(ctx->rc_buffer_size == 0);
		CHECK(ctx->global_quality == 24);

		obs_data_release(s);
		avcodec_free_context(&ctx);
	}

	/* 5. 10-bit P010 HDR Rec. 2100 PQ profile & color metadata */
	{
		AVCodecContext *ctx = alloc_ctx(ffmpeg_name);
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "rate_control", "CBR");
		obs_data_set_int(s, "bitrate", 10000);

		struct video_scale_info hdr_info = {
			.format = VIDEO_FORMAT_P010,
			.colorspace = VIDEO_CS_2100_PQ,
			.range = VIDEO_RANGE_PARTIAL,
		};
		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &hdr_info, 3840, 2160, NULL));
		CHECK(ctx->pix_fmt == AV_PIX_FMT_P010LE);
		CHECK(ctx->color_primaries == AVCOL_PRI_BT2020);
		CHECK(ctx->color_trc == AVCOL_TRC_SMPTE2084);
		CHECK(ctx->colorspace == AVCOL_SPC_BT2020_NCL);
		CHECK(ctx->chroma_sample_location == AVCHROMA_LOC_TOPLEFT);

		int64_t prof = -1;
		CHECK(av_opt_get_int(ctx->priv_data, "profile", 0, &prof) == 0);
		if (codec_type == QSV_CODEC_HEVC)
			CHECK(prof == 2); /* main10 */
		else
			CHECK(prof == 0); /* unknown/auto left untouched for av1_qsv */

		if (codec_type == QSV_CODEC_HEVC) {
			/* Explicit main10 profile selection */
			obs_data_set_string(s, "profile", "main10");
			CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &hdr_info, 3840, 2160, NULL));
			CHECK(av_opt_get_int(ctx->priv_data, "profile", 0, &prof) == 0 && prof == 2);

			/* Explicit main profile on 8-bit NV12 */
			obs_data_set_string(s, "profile", "main");
			CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, NULL));
			CHECK(av_opt_get_int(ctx->priv_data, "profile", 0, &prof) == 0 && prof == 1);
		}

		obs_data_release(s);
		avcodec_free_context(&ctx);
	}

	/* 6. Custom FFmpeg options override both priv_data and AVCodecContext options */
	{
		AVCodecContext *ctx = alloc_ctx(ffmpeg_name);
		obs_data_t *s = obs_data_create();
		obs_data_set_string(s, "rate_control", "CBR");
		obs_data_set_int(s, "bitrate", 6000);
		if (codec_type == QSV_CODEC_AV1) {
			obs_data_set_string(
				s, "ffmpeg_opts",
				"async_depth=2 extbrc=1 look_ahead_depth=30 low_power=1 forced_idr=1 "
				"b_strategy=1 adaptive_i=1 adaptive_b=1 low_delay_brc=1 max_frame_size=50000 "
				"tile_cols=2 tile_rows=2 preset=fast qsv_params=foo=bar:baz=1 refs=3");
		} else {
			obs_data_set_string(
				s, "ffmpeg_opts",
				"async_depth=2 extbrc=1 look_ahead_depth=25 rdo=1 mbbrc=1 scenario=livestreaming "
				"profile=rext tier=main gpb=0 aud=1 pic_timing_sei=0 tile_cols=2 tile_rows=2 "
				"idr_interval=begin_only preset=faster qsv_params=alpha=1:beta=2 refs=3");
		}

		CHECK(qsv_configure_codec_context(ctx, codec_type, s, &voi, &info, 1920, 1080, NULL));

		int64_t val = -999;
		CHECK(av_opt_get_int(ctx->priv_data, "async_depth", 0, &val) == 0 && val == 2);
		CHECK(av_opt_get_int(ctx->priv_data, "extbrc", 0, &val) == 0 && val == 1);
		CHECK(av_opt_get_int(ctx->priv_data, "tile_cols", 0, &val) == 0 && val == 2);
		CHECK(av_opt_get_int(ctx->priv_data, "tile_rows", 0, &val) == 0 && val == 2);
		CHECK(ctx->refs == 3);

		AVDictionary *dict = NULL;
		CHECK(av_opt_get_dict_val(ctx->priv_data, "qsv_params", 0, &dict) == 0);
		CHECK(dict != NULL);
		if (codec_type == QSV_CODEC_AV1) {
			CHECK(av_opt_get_int(ctx->priv_data, "look_ahead_depth", 0, &val) == 0 && val == 30);
			CHECK(av_opt_get_int(ctx->priv_data, "low_power", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "forced_idr", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "b_strategy", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "adaptive_i", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "adaptive_b", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "low_delay_brc", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "max_frame_size", 0, &val) == 0 && val == 50000);
			CHECK(av_opt_get_int(ctx->priv_data, "preset", 0, &val) == 0 && val == 5); /* fast */
			AVDictionaryEntry *e = av_dict_get(dict, "foo", NULL, 0);
			CHECK(e && strcmp(e->value, "bar") == 0);
		} else {
			CHECK(av_opt_get_int(ctx->priv_data, "look_ahead_depth", 0, &val) == 0 && val == 25);
			CHECK(av_opt_get_int(ctx->priv_data, "rdo", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "mbbrc", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "scenario", 0, &val) == 0 && val == 4); /* livestreaming */
			CHECK(av_opt_get_int(ctx->priv_data, "profile", 0, &val) == 0 && val == 4);  /* rext */
			CHECK(av_opt_get_int(ctx->priv_data, "tier", 0, &val) == 0 && val == 0);     /* main */
			CHECK(av_opt_get_int(ctx->priv_data, "gpb", 0, &val) == 0 && val == 0);
			CHECK(av_opt_get_int(ctx->priv_data, "aud", 0, &val) == 0 && val == 1);
			CHECK(av_opt_get_int(ctx->priv_data, "pic_timing_sei", 0, &val) == 0 && val == 0);
			CHECK(av_opt_get_int(ctx->priv_data, "idr_interval", 0, &val) == 0 && val == -1);
			CHECK(av_opt_get_int(ctx->priv_data, "preset", 0, &val) == 0 && val == 6); /* faster */
			AVDictionaryEntry *e = av_dict_get(dict, "alpha", NULL, 0);
			CHECK(e && strcmp(e->value, "1") == 0);
		}
		av_dict_free(&dict);

		obs_data_release(s);
		avcodec_free_context(&ctx);
	}
}

static void verify_encoder_ui(const char *id, const char *expected_name, const char *expected_codec, int max_cqp)
{
	CHECK_STR(obs_encoder_get_display_name(id), expected_name);
	CHECK_STR(obs_get_encoder_codec(id), expected_codec);
	CHECK((obs_get_encoder_caps(id) & OBS_ENCODER_CAP_DYN_BITRATE) != 0);

	obs_data_t *defaults = obs_encoder_defaults(id);
	CHECK(defaults != NULL);
	CHECK_STR(obs_data_get_string(defaults, "rate_control"), "CBR");
	CHECK(obs_data_get_int(defaults, "bitrate") == 6000);
	CHECK(obs_data_get_int(defaults, "max_bitrate") == 9000);
	CHECK(obs_data_get_int(defaults, "cqp") == 23);
	CHECK(obs_data_get_int(defaults, "icq_quality") == 23);
	CHECK_STR(obs_data_get_string(defaults, "preset"), "medium");
	CHECK(obs_data_get_int(defaults, "keyint_sec") == 0);
	CHECK(obs_data_get_int(defaults, "bf") == 3);
	CHECK_STR(obs_data_get_string(defaults, "qsv_device"), "auto");
	CHECK_STR(obs_data_get_string(defaults, "ffmpeg_opts"), "");

	obs_properties_t *props = obs_get_encoder_properties(id);
	CHECK(props != NULL);

	obs_property_t *rc_p = obs_properties_get(props, "rate_control");
	obs_property_t *br_p = obs_properties_get(props, "bitrate");
	obs_property_t *mbr_p = obs_properties_get(props, "max_bitrate");
	obs_property_t *cqp_p = obs_properties_get(props, "cqp");
	obs_property_t *icq_p = obs_properties_get(props, "icq_quality");
	obs_property_t *preset_p = obs_properties_get(props, "preset");
	obs_property_t *keyint_p = obs_properties_get(props, "keyint_sec");
	obs_property_t *bf_p = obs_properties_get(props, "bf");
	obs_property_t *dev_p = obs_properties_get(props, "qsv_device");
	obs_property_t *opts_p = obs_properties_get(props, "ffmpeg_opts");

	CHECK(rc_p && br_p && mbr_p && cqp_p && icq_p && preset_p && keyint_p && bf_p && dev_p && opts_p);
	CHECK(obs_property_list_item_count(rc_p) == 4);
	CHECK(obs_property_list_item_count(preset_p) == 7);
	CHECK_STR(obs_property_list_item_string(preset_p, 0), "veryslow");
	CHECK_STR(obs_property_list_item_string(preset_p, 1), "slower");
	CHECK_STR(obs_property_list_item_string(preset_p, 2), "slow");
	CHECK_STR(obs_property_list_item_string(preset_p, 3), "medium");
	CHECK_STR(obs_property_list_item_string(preset_p, 4), "fast");
	CHECK_STR(obs_property_list_item_string(preset_p, 5), "faster");
	CHECK_STR(obs_property_list_item_string(preset_p, 6), "veryfast");
	CHECK(obs_property_int_max(cqp_p) == max_cqp);
	CHECK(obs_property_int_max(icq_p) == 51);

	obs_data_t *settings = obs_data_create();
	obs_data_apply(settings, defaults);

	/* CBR */
	obs_data_set_string(settings, "rate_control", "CBR");
	obs_properties_apply_settings(props, settings);
	CHECK(obs_property_visible(br_p));
	CHECK(!obs_property_visible(mbr_p));
	CHECK(!obs_property_visible(cqp_p));
	CHECK(!obs_property_visible(icq_p));

	/* VBR */
	obs_data_set_string(settings, "rate_control", "VBR");
	obs_properties_apply_settings(props, settings);
	CHECK(obs_property_visible(br_p));
	CHECK(obs_property_visible(mbr_p));
	CHECK(!obs_property_visible(cqp_p));
	CHECK(!obs_property_visible(icq_p));

	/* CQP */
	obs_data_set_string(settings, "rate_control", "CQP");
	obs_properties_apply_settings(props, settings);
	CHECK(!obs_property_visible(br_p));
	CHECK(!obs_property_visible(mbr_p));
	CHECK(obs_property_visible(cqp_p));
	CHECK(!obs_property_visible(icq_p));

	/* ICQ */
	obs_data_set_string(settings, "rate_control", "ICQ");
	obs_properties_apply_settings(props, settings);
	CHECK(!obs_property_visible(br_p));
	CHECK(!obs_property_visible(mbr_p));
	CHECK(!obs_property_visible(cqp_p));
	CHECK(obs_property_visible(icq_p));

	obs_data_release(settings);
	obs_properties_destroy(props);
	obs_data_release(defaults);
}

static void test_plugin_exports_and_locale(void)
{
	/* Verify compiled plugin loads cleanly and exports every required OBS module symbol */
	void *handle = os_dlopen(QSV_TEST_PLUGIN_PATH);
	CHECK(handle != NULL);
	if (handle) {
		uint32_t (*mod_ver)(void) = NULL;
		const char *(*mod_name)(void) = NULL;
		const char *(*mod_desc)(void) = NULL;
		*(void **)(&mod_ver) = os_dlsym(handle, "obs_module_ver");
		*(void **)(&mod_name) = os_dlsym(handle, "obs_module_name");
		*(void **)(&mod_desc) = os_dlsym(handle, "obs_module_description");

		CHECK(mod_ver != NULL);
		CHECK(os_dlsym(handle, "obs_module_set_pointer") != NULL);
		CHECK(os_dlsym(handle, "obs_module_load") != NULL);
		CHECK(os_dlsym(handle, "obs_module_set_locale") != NULL);
		CHECK(os_dlsym(handle, "obs_module_free_locale") != NULL);
		CHECK(mod_name != NULL);
		CHECK(mod_desc != NULL);

		if (mod_ver)
			CHECK(mod_ver() == LIBOBS_API_VER);
		if (mod_name)
			CHECK_STR(mod_name(), "FFmpeg QuickSync AV1/HEVC");

		os_dlclose(handle);
	}

	/* Verify en-US.ini parses cleanly and contains all required keys */
	char locale_path[512];
	snprintf(locale_path, sizeof(locale_path), "%s/locale/en-US.ini", QSV_TEST_DATA_DIR);
	lookup_t *lookup = text_lookup_create(locale_path);
	CHECK(lookup != NULL);
	if (lookup) {
		const char *out = NULL;
		CHECK(text_lookup_getstr(lookup, "FFmpegQSVAV1", &out) && strcmp(out, "FFmpeg QuickSync AV1") == 0);
		CHECK(text_lookup_getstr(lookup, "FFmpegQSVHEVC", &out) && strcmp(out, "FFmpeg QuickSync HEVC") == 0);
		CHECK(text_lookup_getstr(lookup, "RateControl", &out));
		CHECK(text_lookup_getstr(lookup, "Bitrate", &out));
		CHECK(text_lookup_getstr(lookup, "MaxBitrate", &out));
		CHECK(text_lookup_getstr(lookup, "CQPQuality", &out));
		CHECK(text_lookup_getstr(lookup, "CQPQuality.ToolTip.AV1", &out));
		CHECK(text_lookup_getstr(lookup, "CQPQuality.ToolTip.HEVC", &out));
		CHECK(text_lookup_getstr(lookup, "ICQQuality", &out));
		CHECK(text_lookup_getstr(lookup, "ICQQuality.ToolTip", &out));
		CHECK(text_lookup_getstr(lookup, "Preset", &out));
		CHECK(text_lookup_getstr(lookup, "Preset.VerySlow", &out));
		CHECK(text_lookup_getstr(lookup, "Preset.Slower", &out));
		CHECK(text_lookup_getstr(lookup, "Preset.Slow", &out));
		CHECK(text_lookup_getstr(lookup, "Preset.Medium", &out));
		CHECK(text_lookup_getstr(lookup, "Preset.Fast", &out));
		CHECK(text_lookup_getstr(lookup, "Preset.Faster", &out));
		CHECK(text_lookup_getstr(lookup, "Preset.VeryFast", &out));
		CHECK(text_lookup_getstr(lookup, "Profile", &out));
		CHECK(text_lookup_getstr(lookup, "Profile.Main", &out));
		CHECK(text_lookup_getstr(lookup, "Profile.Main10", &out));
		CHECK(text_lookup_getstr(lookup, "KeyframeIntervalSec", &out));
		CHECK(text_lookup_getstr(lookup, "BFrames", &out));
		CHECK(text_lookup_getstr(lookup, "QSVDevice", &out));
		CHECK(text_lookup_getstr(lookup, "QSVDevice.ToolTip", &out));
		CHECK(text_lookup_getstr(lookup, "FFmpegOpts", &out));
		CHECK(text_lookup_getstr(lookup, "FFmpegOpts.ToolTip.AV1", &out));
		CHECK(text_lookup_getstr(lookup, "FFmpegOpts.ToolTip.HEVC", &out));
		CHECK(text_lookup_getstr(lookup, "Encoder.Error", &out));
		CHECK(text_lookup_getstr(lookup, "Encoder.Timeout", &out));
		CHECK(text_lookup_getstr(lookup, "QSV.8bitUnsupportedHdr", &out));
		CHECK(text_lookup_getstr(lookup, "QSV.16bitUnsupported", &out));
		text_lookup_destroy(lookup);
	}
}

static void verify_encoder_info_ui(const struct obs_encoder_info *info, const char *expected_id,
				   const char *expected_codec, int max_cqp)
{
	CHECK_STR(info->id, expected_id);
	CHECK(info->type == OBS_ENCODER_VIDEO);
	CHECK_STR(info->codec, expected_codec);
	CHECK((info->caps & OBS_ENCODER_CAP_DYN_BITRATE) != 0);
	CHECK(info->get_name != NULL);
	CHECK(info->create != NULL);
	CHECK(info->destroy != NULL);
	CHECK(info->encode != NULL);
	CHECK(info->update != NULL);
	CHECK(info->get_defaults != NULL);
	CHECK(info->get_properties != NULL);
	CHECK(info->get_extra_data != NULL);
	CHECK(info->get_video_info != NULL);

	obs_data_t *defaults = obs_data_create();
	info->get_defaults(defaults);
	CHECK_STR(obs_data_get_string(defaults, "rate_control"), "CBR");
	CHECK(obs_data_get_int(defaults, "bitrate") == 6000);
	CHECK(obs_data_get_int(defaults, "max_bitrate") == 9000);
	CHECK(obs_data_get_int(defaults, "cqp") == 23);
	CHECK(obs_data_get_int(defaults, "icq_quality") == 23);
	CHECK_STR(obs_data_get_string(defaults, "preset"), "medium");
	CHECK(obs_data_get_int(defaults, "keyint_sec") == 0);
	CHECK(obs_data_get_int(defaults, "bf") == 3);
	CHECK_STR(obs_data_get_string(defaults, "qsv_device"), "auto");
	CHECK_STR(obs_data_get_string(defaults, "ffmpeg_opts"), "");

	obs_properties_t *props = info->get_properties(NULL);
	CHECK(props != NULL);

	obs_property_t *rc_p = obs_properties_get(props, "rate_control");
	obs_property_t *br_p = obs_properties_get(props, "bitrate");
	obs_property_t *mbr_p = obs_properties_get(props, "max_bitrate");
	obs_property_t *cqp_p = obs_properties_get(props, "cqp");
	obs_property_t *icq_p = obs_properties_get(props, "icq_quality");
	obs_property_t *preset_p = obs_properties_get(props, "preset");
	obs_property_t *keyint_p = obs_properties_get(props, "keyint_sec");
	obs_property_t *bf_p = obs_properties_get(props, "bf");
	obs_property_t *dev_p = obs_properties_get(props, "qsv_device");
	obs_property_t *opts_p = obs_properties_get(props, "ffmpeg_opts");

	CHECK(rc_p && br_p && mbr_p && cqp_p && icq_p && preset_p && keyint_p && bf_p && dev_p && opts_p);
	CHECK(obs_property_list_item_count(dev_p) >= 1);
	CHECK_STR(obs_property_list_item_string(dev_p, 0), "auto");
	CHECK(obs_property_list_item_count(rc_p) == 4);
	CHECK_STR(obs_property_list_item_string(rc_p, 0), "CBR");
	CHECK_STR(obs_property_list_item_string(rc_p, 1), "VBR");
	CHECK_STR(obs_property_list_item_string(rc_p, 2), "CQP");
	CHECK_STR(obs_property_list_item_string(rc_p, 3), "ICQ");
	CHECK(obs_property_list_item_count(preset_p) == 7);
	CHECK_STR(obs_property_list_item_string(preset_p, 0), "veryslow");
	CHECK_STR(obs_property_list_item_string(preset_p, 1), "slower");
	CHECK_STR(obs_property_list_item_string(preset_p, 2), "slow");
	CHECK_STR(obs_property_list_item_string(preset_p, 3), "medium");
	CHECK_STR(obs_property_list_item_string(preset_p, 4), "fast");
	CHECK_STR(obs_property_list_item_string(preset_p, 5), "faster");
	CHECK_STR(obs_property_list_item_string(preset_p, 6), "veryfast");
	CHECK(obs_property_int_max(cqp_p) == max_cqp);
	CHECK(obs_property_int_max(icq_p) == 51);
	CHECK(obs_property_int_min(bf_p) == 0 && obs_property_int_max(bf_p) == 7);
	CHECK(obs_property_int_min(keyint_p) == 0 && obs_property_int_max(keyint_p) == 20);

	obs_property_t *profile_p = obs_properties_get(props, "profile");
	if (strcmp(expected_codec, "hevc") == 0) {
		CHECK_STR(obs_data_get_string(defaults, "profile"), "main");
		CHECK(profile_p != NULL);
		CHECK(obs_property_list_item_count(profile_p) == 2);
		CHECK_STR(obs_property_list_item_string(profile_p, 0), "main");
		CHECK_STR(obs_property_list_item_string(profile_p, 1), "main10");
	} else {
		CHECK(profile_p == NULL);
	}

	obs_data_t *settings = obs_data_create();
	obs_data_apply(settings, defaults);

	/* CBR */
	obs_data_set_string(settings, "rate_control", "CBR");
	obs_properties_apply_settings(props, settings);
	CHECK(obs_property_visible(br_p));
	CHECK(!obs_property_visible(mbr_p));
	CHECK(!obs_property_visible(cqp_p));
	CHECK(!obs_property_visible(icq_p));

	/* VBR */
	obs_data_set_string(settings, "rate_control", "VBR");
	obs_properties_apply_settings(props, settings);
	CHECK(obs_property_visible(br_p));
	CHECK(obs_property_visible(mbr_p));
	CHECK(!obs_property_visible(cqp_p));
	CHECK(!obs_property_visible(icq_p));

	/* CQP */
	obs_data_set_string(settings, "rate_control", "CQP");
	obs_properties_apply_settings(props, settings);
	CHECK(!obs_property_visible(br_p));
	CHECK(!obs_property_visible(mbr_p));
	CHECK(obs_property_visible(cqp_p));
	CHECK(!obs_property_visible(icq_p));

	/* ICQ */
	obs_data_set_string(settings, "rate_control", "ICQ");
	obs_properties_apply_settings(props, settings);
	CHECK(!obs_property_visible(br_p));
	CHECK(!obs_property_visible(mbr_p));
	CHECK(!obs_property_visible(cqp_p));
	CHECK(obs_property_visible(icq_p));

	obs_data_release(settings);
	obs_properties_destroy(props);
	obs_data_release(defaults);
}

static void test_libobs_plugin_loading(void)
{
	/* Always verify encoder UI callbacks directly (works headless too). */
	verify_encoder_info_ui(&qsv_av1_encoder_info, "ffmpeg_qsv_av1", "av1", 63);
	verify_encoder_info_ui(&qsv_hevc_encoder_info, "ffmpeg_qsv_hevc", "hevc", 51);

	/* Full libobs module load test when a display server is available. */
	if (!obs_startup("en-US", NULL, NULL)) {
		printf("NOTE: skipping full obs_startup module registration test (no display server)\n");
		return;
	}

	obs_module_t *mod = NULL;
	int ret = obs_open_module(&mod, QSV_TEST_PLUGIN_PATH, QSV_TEST_DATA_DIR);
	CHECK(ret == MODULE_SUCCESS);
	CHECK(mod != NULL);

	if (mod) {
		CHECK(obs_init_module(mod));
		verify_encoder_ui("ffmpeg_qsv_av1", "FFmpeg QuickSync AV1", "av1", 63);
		verify_encoder_ui("ffmpeg_qsv_hevc", "FFmpeg QuickSync HEVC", "hevc", 51);
	}

	obs_shutdown();
}

static void test_av1_keyframe_parser(void)
{
	/* Null / empty */
	CHECK(!qsv_av1_keyframe(NULL, 0));
	const uint8_t empty = 0;
	CHECK(!qsv_av1_keyframe(&empty, 0));

	/* OBU_TEMPORAL_DELIMITER (type=2, size=0) + OBU_SEQUENCE_HEADER (type=1, size=2) +
	 * OBU_FRAME (type=6, size=2, show_existing=0, frame_type=KEY(0), show_frame=1 => 0x10) */
	const uint8_t seq_plus_key[] = {0x12, 0x00, 0x0a, 0x02, 0x00, 0x00, 0x32, 0x02, 0x10, 0x00};
	CHECK(qsv_av1_keyframe(seq_plus_key, sizeof(seq_plus_key)));

	/* OBU_FRAME_HEADER (type=3, has_size=1, size=1, KEY + show=1 => 0x10) */
	const uint8_t fh_key[] = {0x1a, 0x01, 0x10};
	CHECK(qsv_av1_keyframe(fh_key, sizeof(fh_key)));

	/* OBU_FRAME (type=6, INTER(1) + show=1 => 0x30) */
	const uint8_t inter_frame[] = {0x32, 0x02, 0x30, 0x00};
	CHECK(!qsv_av1_keyframe(inter_frame, sizeof(inter_frame)));

	/* OBU_FRAME (type=6, KEY(0) + show=0 => 0x00): unshown reference-only keyframe */
	const uint8_t unshown_key[] = {0x32, 0x02, 0x00, 0x00};
	CHECK(!qsv_av1_keyframe(unshown_key, sizeof(unshown_key)));

	/* OBU_FRAME (type=6, show_existing_frame=1 => 0x80) */
	const uint8_t show_existing[] = {0x32, 0x01, 0x80};
	CHECK(!qsv_av1_keyframe(show_existing, sizeof(show_existing)));

	/* OBU_SEQUENCE_HEADER with reduced_still_picture_header=1 (bit 3 => 0x08) + OBU_FRAME */
	const uint8_t reduced_still[] = {0x0a, 0x01, 0x08, 0x32, 0x01, 0xff};
	CHECK(qsv_av1_keyframe(reduced_still, sizeof(reduced_still)));

	/* OBU_FRAME with has_size=0 (extends to end of buffer) and extension header (has_ext=1) */
	const uint8_t no_size_ext_key[] = {0x34, 0x00, 0x10, 0xab};
	CHECK(qsv_av1_keyframe(no_size_ext_key, sizeof(no_size_ext_key)));

	/* Malformed: forbidden bit set (0x80), truncated size, or size exceeding buffer */
	const uint8_t forbidden[] = {0xb2, 0x01, 0x10};
	CHECK(!qsv_av1_keyframe(forbidden, sizeof(forbidden)));
	const uint8_t trunc_leb[] = {0x32, 0x80};
	CHECK(!qsv_av1_keyframe(trunc_leb, sizeof(trunc_leb)));
	const uint8_t oob_size[] = {0x32, 0x10, 0x10};
	CHECK(!qsv_av1_keyframe(oob_size, sizeof(oob_size)));
}

int main(void)
{
	test_options_parser();
	test_presets_and_formats();
	test_hdr_metadata_and_frame_buffer();
	test_av1_keyframe_parser();
	test_codec_configuration(QSV_CODEC_AV1, "av1_qsv");
	test_codec_configuration(QSV_CODEC_HEVC, "hevc_qsv");
	test_plugin_exports_and_locale();
	test_libobs_plugin_loading();

	if (g_failures > 0) {
		fprintf(stderr, "TOTAL FAILURES: %d\n", g_failures);
		return 1;
	}

	printf("ALL QSV AV1 & HEVC TESTS PASSED!\n");
	return 0;
}
