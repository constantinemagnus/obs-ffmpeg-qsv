/******************************************************************************
    FFmpeg Intel Quick Sync Video (AV1 / HEVC) OBS Studio Encoder Plugin
    Based on OBS Studio plugins/obs-ffmpeg reference implementation.

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
******************************************************************************/

#include "obs-ffmpeg-qsv.h"
#include "obs-ffmpeg-formats.h"
#include "obs-ffmpeg-opts.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include <obs-hevc.h>
#include <util/base.h>
#include <util/darray.h>
#include <util/dstr.h>
#include <util/platform.h>

#include <libavutil/buffer.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>

#define do_log(level, format, ...) \
	blog(level, "[%s encoder: '%s'] " format, enc->enc_name, obs_encoder_get_name(enc->encoder), ##__VA_ARGS__)

#define error(format, ...) do_log(LOG_ERROR, format, ##__VA_ARGS__)
#define warn(format, ...) do_log(LOG_WARNING, format, ##__VA_ARGS__)
#define info(format, ...) do_log(LOG_INFO, format, ##__VA_ARGS__)
#define debug(format, ...) do_log(LOG_DEBUG, format, ##__VA_ARGS__)

#define SEC_TO_NSEC 1000000000LL
#define TIMEOUT_MAX_SEC 5
#define TIMEOUT_MAX_NSEC (TIMEOUT_MAX_SEC * SEC_TO_NSEC)

struct qsv_encoder {
	obs_encoder_t *encoder;
	enum qsv_codec_type codec;
	const char *enc_name;

	const AVCodec *avcodec;
	AVCodecContext *context;
	AVFrame *vframe;
	AVPacket *pkt;

	DARRAY(uint8_t) buffer;
	DARRAY(uint8_t) header;
	DARRAY(uint8_t) sei;
	struct dstr qsv_device;

	int height;
	int64_t start_ts;
	int64_t first_pts;
	bool has_first_pts;
	bool first_packet;
	bool initialized;
	bool hevc_main10;
};

static inline int clamp_int(int val, int lo, int hi)
{
	if (val < lo)
		return lo;
	if (val > hi)
		return hi;
	return val;
}

const char *qsv_preset_to_ffmpeg(const char *preset)
{
	if (!preset || !*preset)
		return "medium";
	if (astrcmpi(preset, "veryfast") == 0 || astrcmpi(preset, "low") == 0 || astrcmpi(preset, "TU7") == 0)
		return "veryfast";
	if (astrcmpi(preset, "faster") == 0 || astrcmpi(preset, "TU6") == 0)
		return "faster";
	if (astrcmpi(preset, "fast") == 0 || astrcmpi(preset, "TU5") == 0)
		return "fast";
	if (astrcmpi(preset, "medium") == 0 || astrcmpi(preset, "TU4") == 0)
		return "medium";
	if (astrcmpi(preset, "slow") == 0 || astrcmpi(preset, "TU3") == 0)
		return "slow";
	if (astrcmpi(preset, "slower") == 0 || astrcmpi(preset, "TU2") == 0)
		return "slower";
	if (astrcmpi(preset, "veryslow") == 0 || astrcmpi(preset, "high") == 0 || astrcmpi(preset, "TU1") == 0)
		return "veryslow";
	return "medium";
}

static bool qsv_is_high_bit_depth_format(enum video_format format)
{
	switch (format) {
	case VIDEO_FORMAT_P010:
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_YA2L:
	case VIDEO_FORMAT_V210:
	case VIDEO_FORMAT_R10L:
		return true;
	default:
		return false;
	}
}

bool qsv_valid_video_format(enum video_format format)
{
	return format == VIDEO_FORMAT_NV12 || format == VIDEO_FORMAT_P010;
}

enum video_format qsv_select_video_format(enum video_format preferred, enum video_format current, bool force_p010)
{
	if (force_p010)
		return VIDEO_FORMAT_P010;
	if (qsv_valid_video_format(preferred))
		return preferred;
	if (qsv_is_high_bit_depth_format(current))
		return VIDEO_FORMAT_P010;
	return VIDEO_FORMAT_NV12;
}

bool qsv_validate_input_format(enum video_format format, enum video_colorspace colorspace, const char **error_key)
{
	if (format == VIDEO_FORMAT_P216 || format == VIDEO_FORMAT_P416) {
		if (error_key)
			*error_key = "QSV.16bitUnsupported";
		return false;
	}

	if (!qsv_is_high_bit_depth_format(format)) {
		if (colorspace == VIDEO_CS_2100_PQ || colorspace == VIDEO_CS_2100_HLG) {
			if (error_key)
				*error_key = "QSV.8bitUnsupportedHdr";
			return false;
		}
	}

	return true;
}

bool qsv_attach_hdr_pq_metadata(AVFrame *frame, float hdr_nominal_peak_level)
{
	if (!frame)
		return false;

	if (!(hdr_nominal_peak_level > 0.0f))
		hdr_nominal_peak_level = 1000.0f;
	else if (hdr_nominal_peak_level > 10000.0f)
		hdr_nominal_peak_level = 10000.0f;

	const int peak_nits = (int)(hdr_nominal_peak_level + 0.5f);

	AVMasteringDisplayMetadata *mdcv = av_mastering_display_metadata_create_side_data(frame);
	if (!mdcv)
		return false;

	/* Rec. 2020 primaries + D65 white point (SMPTE ST 2086 1/50000 units), matching OBS Studio. */
	mdcv->display_primaries[0][0] = (AVRational){35400, 50000}; /* Red x = 0.708 */
	mdcv->display_primaries[0][1] = (AVRational){14600, 50000}; /* Red y = 0.292 */
	mdcv->display_primaries[1][0] = (AVRational){8500, 50000};  /* Green x = 0.170 */
	mdcv->display_primaries[1][1] = (AVRational){39850, 50000}; /* Green y = 0.797 */
	mdcv->display_primaries[2][0] = (AVRational){6550, 50000};  /* Blue x = 0.131 */
	mdcv->display_primaries[2][1] = (AVRational){2300, 50000};  /* Blue y = 0.046 */
	mdcv->white_point[0] = (AVRational){15635, 50000};          /* D65 x = 0.3127 */
	mdcv->white_point[1] = (AVRational){16450, 50000};          /* D65 y = 0.3290 */
	mdcv->min_luminance = (AVRational){0, 1};
	mdcv->max_luminance = (AVRational){peak_nits, 1};
	mdcv->has_primaries = 1;
	mdcv->has_luminance = 1;

	AVContentLightMetadata *cll = av_content_light_metadata_create_side_data(frame);
	if (!cll)
		return false;

	cll->MaxCLL = (unsigned)peak_nits;
	cll->MaxFALL = (unsigned)peak_nits;
	return true;
}

int qsv_prepare_frame_buffer(AVFrame *frame, int align)
{
	if (!frame)
		return AVERROR(EINVAL);

	if (frame->buf[0] && av_frame_is_writable(frame))
		return 0;

	/* Drop buffers still referenced by QSV and allocate fresh storage directly,
	 * avoiding av_frame_make_writable()'s full-frame memcpy of stale pixels
	 * while preserving format, color metadata, and HDR side data. */
	for (int i = 0; i < AV_NUM_DATA_POINTERS; i++) {
		av_buffer_unref(&frame->buf[i]);
		frame->data[i] = NULL;
		frame->linesize[i] = 0;
	}
	for (int i = 0; i < frame->nb_extended_buf; i++)
		av_buffer_unref(&frame->extended_buf[i]);
	av_freep(&frame->extended_buf);
	frame->nb_extended_buf = 0;
	frame->extended_data = frame->data;

	return av_frame_get_buffer(frame, align);
}

static void apply_color_metadata(AVCodecContext *ctx, const struct video_scale_info *info, enum AVPixelFormat pix_fmt)
{
	ctx->color_range = info->range == VIDEO_RANGE_FULL ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;

	enum AVColorSpace colorspace = AVCOL_SPC_UNSPECIFIED;
	switch (info->colorspace) {
	case VIDEO_CS_601:
		ctx->color_primaries = AVCOL_PRI_SMPTE170M;
		ctx->color_trc = AVCOL_TRC_SMPTE170M;
		colorspace = AVCOL_SPC_SMPTE170M;
		break;
	case VIDEO_CS_DEFAULT:
	case VIDEO_CS_709:
		ctx->color_primaries = AVCOL_PRI_BT709;
		ctx->color_trc = AVCOL_TRC_BT709;
		colorspace = AVCOL_SPC_BT709;
		break;
	case VIDEO_CS_SRGB:
		ctx->color_primaries = AVCOL_PRI_BT709;
		ctx->color_trc = AVCOL_TRC_IEC61966_2_1;
		colorspace = AVCOL_SPC_BT709;
		break;
	case VIDEO_CS_2100_PQ:
		ctx->color_primaries = AVCOL_PRI_BT2020;
		ctx->color_trc = AVCOL_TRC_SMPTE2084;
		colorspace = AVCOL_SPC_BT2020_NCL;
		break;
	case VIDEO_CS_2100_HLG:
		ctx->color_primaries = AVCOL_PRI_BT2020;
		ctx->color_trc = AVCOL_TRC_ARIB_STD_B67;
		colorspace = AVCOL_SPC_BT2020_NCL;
		break;
	default:
		break;
	}

	ctx->colorspace = colorspace;
	ctx->chroma_sample_location = determine_chroma_location(pix_fmt, colorspace);
}

static void apply_custom_ffmpeg_opts(AVCodecContext *ctx, const char *ffmpeg_opts)
{
	if (!ffmpeg_opts || !*ffmpeg_opts)
		return;

	struct qsv_ffmpeg_options opts = qsv_parse_ffmpeg_options(ffmpeg_opts);
	for (size_t i = 0; i < opts.count; i++) {
		struct qsv_ffmpeg_option *opt = &opts.options[i];
		int ret = AVERROR_OPTION_NOT_FOUND;

		/* Try encoder private options first so codec-specific options like
		 * 'profile' or 'preset' hit QSV priv_data rather than AVCodecContext. */
		if (ctx->priv_data)
			ret = av_opt_set(ctx->priv_data, opt->name, opt->value, 0);
		if (ret == AVERROR_OPTION_NOT_FOUND)
			ret = av_opt_set(ctx, opt->name, opt->value, 0);

		if (ret < 0) {
			blog(LOG_WARNING, "[FFmpeg QSV] Failed to set custom option '%s=%s': %s", opt->name, opt->value,
			     av_err2str(ret));
		}
	}
	qsv_free_ffmpeg_options(&opts);
}

static const char *qsv_resolve_rate_control(obs_data_t *settings, bool log_deprecated)
{
	const char *rc = obs_data_get_string(settings, "rate_control");
	if (!rc || !*rc)
		rc = "CBR";

	if (obs_data_get_bool(settings, "cbr")) {
		if (log_deprecated)
			blog(LOG_WARNING, "[FFmpeg QSV] Deprecated \"cbr\" setting detected; forcing CBR rate control.");
		rc = "CBR";
	}
	return rc;
}

static void qsv_apply_bitrate_rc(AVCodecContext *ctx, bool is_vbr, int bitrate, int max_bitrate, bool log_warnings,
				 bool set_buffer_size, int *out_bitrate, int *out_max_bitrate)
{
	bitrate = bitrate > 0 ? clamp_int(bitrate, 50, 300000) : 6000;
	if (is_vbr) {
		if (max_bitrate > 300000)
			max_bitrate = 300000;
		if (max_bitrate < 0) {
			max_bitrate = 0;
		} else if (max_bitrate > 0 && max_bitrate <= bitrate) {
			if (log_warnings) {
				blog(LOG_WARNING,
				     "[FFmpeg QSV] VBR max_bitrate (%d Kbps) must exceed bitrate (%d Kbps); "
				     "letting QSV choose default max bitrate.",
				     max_bitrate, bitrate);
			}
			max_bitrate = 0;
		}

		/* FFmpeg qsvenc.c selects MFX_RATECONTROL_VBR when bit_rate > 0,
		 * rc_max_rate != bit_rate, and global_quality == 0. */
		const int64_t rate = (int64_t)bitrate * 1000;
		const int64_t max_rate = (int64_t)max_bitrate * 1000;
		ctx->flags &= ~AV_CODEC_FLAG_QSCALE;
		ctx->global_quality = 0;
		ctx->bit_rate = rate;
		ctx->rc_max_rate = max_rate;
		if (set_buffer_size)
			ctx->rc_buffer_size = max_rate > 0 ? max_rate : rate;
	} else {
		max_bitrate = bitrate;

		/* FFmpeg qsvenc.c selects MFX_RATECONTROL_CBR when bit_rate > 0
		 * and rc_max_rate == bit_rate. */
		const int64_t rate = (int64_t)bitrate * 1000;
		ctx->flags &= ~AV_CODEC_FLAG_QSCALE;
		ctx->global_quality = 0;
		ctx->bit_rate = rate;
		ctx->rc_max_rate = rate;
		if (set_buffer_size)
			ctx->rc_buffer_size = rate;
	}

	if (out_bitrate)
		*out_bitrate = bitrate;
	if (out_max_bitrate)
		*out_max_bitrate = max_bitrate;
}

bool qsv_configure_codec_context(AVCodecContext *ctx, enum qsv_codec_type codec, obs_data_t *settings,
				 const struct video_output_info *voi, const struct video_scale_info *info,
				 uint32_t width, uint32_t height, struct qsv_applied_config *out_cfg)
{
	if (!ctx || !settings || !voi || !info)
		return false;

	const char *rc = qsv_resolve_rate_control(settings, true);

	int bitrate = (int)obs_data_get_int(settings, "bitrate");
	int max_bitrate = (int)obs_data_get_int(settings, "max_bitrate");
	int cqp = (int)obs_data_get_int(settings, "cqp");
	int icq_quality = (int)obs_data_get_int(settings, "icq_quality");
	int keyint_sec = (int)obs_data_get_int(settings, "keyint_sec");
	int bf = clamp_int((int)obs_data_get_int(settings, "bf"), 0, 7);
	const char *preset = obs_data_get_string(settings, "preset");
	if (!preset || !*preset)
		preset = "medium";
	const char *ffmpeg_preset = qsv_preset_to_ffmpeg(preset);
	const char *ffmpeg_opts = obs_data_get_string(settings, "ffmpeg_opts");

	const enum AVPixelFormat pix_fmt = obs_to_ffmpeg_video_format(info->format);
	if (pix_fmt == AV_PIX_FMT_NONE)
		return false;

	ctx->width = (int)width;
	ctx->height = (int)height;
	/* OBS supplies video frame->pts in units of 1/fps_num (stepping by fps_den
	 * per frame, e.g. 0, 1001, 2002... at 59.94 fps). FFmpeg qsvenc.c uses
	 * ctx->framerate for MFX FrameRateExtN/D and rescales pts/dts between
	 * ctx->time_base and 90 kHz, so time_base must be {1, fps_num}. */
	ctx->time_base = (AVRational){1, (int)voi->fps_num};
	ctx->framerate = (AVRational){(int)voi->fps_num, (int)voi->fps_den};
	ctx->pix_fmt = pix_fmt;
	ctx->max_b_frames = bf;

	apply_color_metadata(ctx, info, pix_fmt);

	if (keyint_sec > 0 && voi->fps_den > 0) {
		int64_t gop = ((int64_t)keyint_sec * (int64_t)voi->fps_num) / (int64_t)voi->fps_den;
		if (gop < 1)
			gop = 1;
		else if (gop > INT_MAX)
			gop = INT_MAX;
		ctx->gop_size = (int)gop;
		/* Enforce closed GOP boundaries so QSV does not reference across keyframes. */
		ctx->flags |= AV_CODEC_FLAG_CLOSED_GOP;
	} else {
		ctx->flags &= ~AV_CODEC_FLAG_CLOSED_GOP;
	}

	const char *profile = NULL;
	if (codec == QSV_CODEC_HEVC) {
		profile = "main";
		const char *profile_setting = obs_data_get_string(settings, "profile");
		if (profile_setting && astrcmpi(profile_setting, "main10") == 0) {
			profile = "main10";
		} else if (info->format == VIDEO_FORMAT_P010) {
			blog(LOG_WARNING, "[FFmpeg QSV] Forcing main10 profile for 10-bit P010 video.");
			profile = "main10";
		}
	}

	if (ctx->priv_data) {
		if (profile)
			av_opt_set(ctx->priv_data, "profile", profile, 0);
		av_opt_set(ctx->priv_data, "preset", ffmpeg_preset, 0);
		if (keyint_sec > 0) {
			/* Lock fixed keyframe spacing when keyint_sec is explicitly requested
			 * (can still be overridden via custom ffmpeg_opts below). */
			av_opt_set_int(ctx->priv_data, "forced_idr", 1, 0);
			av_opt_set_int(ctx->priv_data, "adaptive_i", 0, 0);
		}
	}

	int effective_qp = 0;
	const char *canonical_rc = "CBR";

	if (astrcmpi(rc, "CQP") == 0) {
		canonical_rc = "CQP";
		int max_cqp = (codec == QSV_CODEC_AV1) ? 63 : 51;
		cqp = clamp_int(cqp > 0 ? cqp : 23, 1, max_cqp);
		effective_qp = (codec == QSV_CODEC_AV1) ? (cqp * 4) : cqp;
		bitrate = 0;
		max_bitrate = 0;
		icq_quality = 0;

		/* FFmpeg qsvenc.c selects MFX_RATECONTROL_CQP when AV_CODEC_FLAG_QSCALE
		 * is set, dividing global_quality by FF_QP2LAMBDA. */
		ctx->flags |= AV_CODEC_FLAG_QSCALE;
		ctx->global_quality = effective_qp * FF_QP2LAMBDA;
		ctx->bit_rate = 0;
		ctx->rc_max_rate = 0;
		ctx->rc_buffer_size = 0;
	} else if (astrcmpi(rc, "ICQ") == 0) {
		canonical_rc = "ICQ";
		icq_quality = clamp_int(icq_quality > 0 ? icq_quality : 23, 1, 51);
		bitrate = 0;
		max_bitrate = 0;
		cqp = 0;

		/* FFmpeg qsvenc.c selects MFX_RATECONTROL_ICQ when global_quality > 0,
		 * AV_CODEC_FLAG_QSCALE is NOT set, and rc_max_rate == 0.
		 * ICQQuality is clipped directly to 1..51 (not scaled by FF_QP2LAMBDA). */
		ctx->flags &= ~AV_CODEC_FLAG_QSCALE;
		ctx->global_quality = icq_quality;
		ctx->bit_rate = 0;
		ctx->rc_max_rate = 0;
		ctx->rc_buffer_size = 0;
	} else if (astrcmpi(rc, "VBR") == 0) {
		canonical_rc = "VBR";
		cqp = 0;
		icq_quality = 0;
		qsv_apply_bitrate_rc(ctx, true, bitrate, max_bitrate, true, true, &bitrate, &max_bitrate);
	} else {
		canonical_rc = "CBR";
		cqp = 0;
		icq_quality = 0;
		qsv_apply_bitrate_rc(ctx, false, bitrate, max_bitrate, true, true, &bitrate, &max_bitrate);
	}

	if (codec == QSV_CODEC_AV1) {
		/* Enables qsvenc_av1.c's extract_extradata BSF so the first packet
		 * carries AV_PKT_DATA_NEW_EXTRADATA with the AV1 Sequence Header OBU. */
		ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}

	/* Apply custom FFmpeg options last so users can tune or override any setting. */
	apply_custom_ffmpeg_opts(ctx, ffmpeg_opts);

	if (out_cfg) {
		out_cfg->rate_control = canonical_rc;
		out_cfg->preset = preset;
		out_cfg->ffmpeg_preset = ffmpeg_preset;
		out_cfg->profile = profile;
		out_cfg->bitrate = bitrate;
		out_cfg->max_bitrate = max_bitrate;
		out_cfg->cqp = cqp;
		out_cfg->effective_qp = effective_qp;
		out_cfg->icq_quality = icq_quality;
		out_cfg->keyint_sec = keyint_sec;
		out_cfg->bf = bf;
	}

	return true;
}

bool qsv_apply_dynamic_bitrate(AVCodecContext *ctx, obs_data_t *settings)
{
	if (!ctx || !settings)
		return false;

	/* Ignore live updates if the active session was not opened in CBR/VBR mode
	 * (e.g. CQP/ICQ), since MFXVideoENCODE_Reset rejects RateControlMethod changes. */
	if (ctx->bit_rate <= 0)
		return true;

	const char *rc = qsv_resolve_rate_control(settings, false);
	const bool cbr = astrcmpi(rc, "CBR") == 0;
	const bool vbr = astrcmpi(rc, "VBR") == 0;
	if (!cbr && !vbr)
		return true;

	int bitrate = (int)obs_data_get_int(settings, "bitrate");
	if (bitrate <= 0)
		return true;

	int max_bitrate = (int)obs_data_get_int(settings, "max_bitrate");

	/* Intel oneVPL (vpl-gpu-rt) MFXVideoENCODE_Reset requires BufferSizeInKB
	 * and InitialDelayInKB to remain unchanged across live bitrate resets
	 * (otherwise returning MFX_ERR_INCOMPATIBLE_VIDEO_PARAM / EINVAL).
	 * Keep ctx->rc_buffer_size constant and update only bit_rate / rc_max_rate. */
	qsv_apply_bitrate_rc(ctx, vbr, bitrate, max_bitrate, false, false, NULL, NULL);
	return true;
}

static const char *qsv_av1_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegQSVAV1");
}

static const char *qsv_hevc_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FFmpegQSVHEVC");
}

static void qsv_video_info(void *data, struct video_scale_info *info)
{
	struct qsv_encoder *enc = data;
	enum video_format pref_format = obs_encoder_get_preferred_video_format(enc->encoder);
	info->format = qsv_select_video_format(pref_format, info->format, enc->hevc_main10);
}

static void qsv_destroy(void *data)
{
	struct qsv_encoder *enc = data;
	if (!enc)
		return;

	if (enc->initialized && enc->context && enc->pkt) {
		avcodec_send_frame(enc->context, NULL);
		while (avcodec_receive_packet(enc->context, enc->pkt) == 0)
			av_packet_unref(enc->pkt);
	}

	av_packet_free(&enc->pkt);
	avcodec_free_context(&enc->context);
	if (enc->vframe) {
		av_frame_unref(enc->vframe);
		av_frame_free(&enc->vframe);
	}
	da_free(enc->buffer);
	da_free(enc->header);
	da_free(enc->sei);
	dstr_free(&enc->qsv_device);
	bfree(enc);
}

static bool qsv_is_impl_name(const char *dev)
{
	return astrcmpi(dev, "auto_any") == 0 || astrcmpi(dev, "hw") == 0 || astrcmpi(dev, "hw_any") == 0 ||
	       astrcmpi(dev, "hw2") == 0 || astrcmpi(dev, "hw3") == 0 || astrcmpi(dev, "hw4") == 0 ||
	       astrcmpi(dev, "sw") == 0;
}

static bool qsv_init_codec(struct qsv_encoder *enc)
{
	if (enc->qsv_device.len > 0 && astrcmpi(enc->qsv_device.array, "auto") != 0) {
		AVBufferRef *hw_device_ctx = NULL;
		AVDictionary *hw_opts = NULL;
		const char *device_arg = NULL;

		if (qsv_is_impl_name(enc->qsv_device.array))
			device_arg = enc->qsv_device.array;
		else
			av_dict_set(&hw_opts, "child_device", enc->qsv_device.array, 0);

		int hw_ret = av_hwdevice_ctx_create(&hw_device_ctx, AV_HWDEVICE_TYPE_QSV, device_arg, hw_opts, 0);
		av_dict_free(&hw_opts);
		if (hw_ret < 0) {
			warn("Failed to create QSV hardware device '%s': %s", enc->qsv_device.array,
			     av_err2str(hw_ret));
			if (!obs_encoder_get_last_error(enc->encoder)) {
				struct dstr error_message = {0};
				dstr_copy(&error_message, obs_module_text("Encoder.Error"));
				dstr_replace(&error_message, "%1", enc->enc_name);
				dstr_replace(&error_message, "%2", av_err2str(hw_ret));
				obs_encoder_set_last_error(enc->encoder, error_message.array);
				dstr_free(&error_message);
			}
			return false;
		}
		enc->context->hw_device_ctx = hw_device_ctx;
	}

	int ret = avcodec_open2(enc->context, enc->avcodec, NULL);
	if (ret < 0) {
		warn("Failed to open %s codec: %s", enc->avcodec->name, av_err2str(ret));
		if (!obs_encoder_get_last_error(enc->encoder)) {
			struct dstr error_message = {0};
			dstr_copy(&error_message, obs_module_text("Encoder.Error"));
			dstr_replace(&error_message, "%1", enc->enc_name);
			dstr_replace(&error_message, "%2", av_err2str(ret));
			obs_encoder_set_last_error(enc->encoder, error_message.array);
			dstr_free(&error_message);
		}
		return false;
	}

	if (enc->context->extradata && enc->context->extradata_size > 0)
		da_copy_array(enc->header, enc->context->extradata, (size_t)enc->context->extradata_size);

	enc->vframe = av_frame_alloc();
	if (!enc->vframe) {
		warn("Failed to allocate video frame");
		return false;
	}

	enc->vframe->format = enc->context->pix_fmt;
	enc->vframe->width = enc->context->width;
	enc->vframe->height = enc->context->height;
	enc->vframe->color_range = enc->context->color_range;
	enc->vframe->color_primaries = enc->context->color_primaries;
	enc->vframe->color_trc = enc->context->color_trc;
	enc->vframe->colorspace = enc->context->colorspace;
	enc->vframe->chroma_location = enc->context->chroma_sample_location;

	if (enc->vframe->color_trc == AVCOL_TRC_SMPTE2084) {
		if (!qsv_attach_hdr_pq_metadata(enc->vframe, obs_get_video_hdr_nominal_peak_level()))
			warn("Failed to attach HDR10 PQ mastering display metadata");
	}

	ret = av_frame_get_buffer(enc->vframe, (int)base_get_alignment());
	if (ret < 0) {
		warn("Failed to allocate frame buffer: %s", av_err2str(ret));
		return false;
	}

	enc->pkt = av_packet_alloc();
	if (!enc->pkt) {
		warn("Failed to allocate AVPacket");
		return false;
	}

	enc->initialized = true;
	return true;
}

static bool qsv_update_initial(struct qsv_encoder *enc, obs_data_t *settings)
{
	video_t *video = obs_encoder_video(enc->encoder);
	const struct video_output_info *voi = video_output_get_info(video);
	struct video_scale_info info;

	info.format = voi->format;
	info.colorspace = voi->colorspace;
	info.range = voi->range;

	qsv_video_info(enc, &info);

	uint32_t width = obs_encoder_get_width(enc->encoder);
	uint32_t height = obs_encoder_get_height(enc->encoder);
	struct qsv_applied_config cfg = {0};

	if (!qsv_configure_codec_context(enc->context, enc->codec, settings, voi, &info, width, height, &cfg)) {
		warn("Failed to configure codec context");
		return false;
	}

	enc->height = enc->context->height;

	const char *qsv_device = obs_data_get_string(settings, "qsv_device");
	dstr_copy(&enc->qsv_device, qsv_device ? qsv_device : "");
	dstr_depad(&enc->qsv_device);

	const char *ffmpeg_opts = obs_data_get_string(settings, "ffmpeg_opts");
	info("settings:\n"
	     "\tencoder:      %s (%s)\n"
	     "\tdevice:       %s\n"
	     "\trate_control: %s\n"
	     "\tbitrate:      %d\n"
	     "\tmax_bitrate:  %d\n"
	     "\tcqp:          %d (effective qp: %d)\n"
	     "\ticq_quality:  %d\n"
	     "\tpreset:       %s (%s)\n"
	     "\tprofile:      %s\n"
	     "\tkeyint:       %d\n"
	     "\tb-frames:     %d\n"
	     "\twidth:        %d\n"
	     "\theight:       %d\n"
	     "\tfps:          %u/%u\n"
	     "\tffmpeg opts:  %s",
	     enc->enc_name, enc->avcodec->name, enc->qsv_device.len ? enc->qsv_device.array : "auto", cfg.rate_control,
	     cfg.bitrate, cfg.max_bitrate, cfg.cqp, cfg.effective_qp, cfg.icq_quality, cfg.preset, cfg.ffmpeg_preset,
	     cfg.profile ? cfg.profile : "auto", enc->context->gop_size, enc->context->max_b_frames,
	     enc->context->width, enc->context->height, voi->fps_num, voi->fps_den, ffmpeg_opts ? ffmpeg_opts : "");

	return qsv_init_codec(enc);
}

static void *qsv_create_internal(obs_data_t *settings, obs_encoder_t *encoder, enum qsv_codec_type codec)
{
	const char *enc_lib = (codec == QSV_CODEC_AV1) ? "av1_qsv" : "hevc_qsv";
	const char *enc_name = (codec == QSV_CODEC_AV1) ? "FFmpeg QuickSync AV1" : "FFmpeg QuickSync HEVC";

	video_t *video = obs_encoder_video(encoder);
	const struct video_output_info *voi = video_output_get_info(video);
	const char *error_key = NULL;
	if (!qsv_validate_input_format(voi->format, voi->colorspace, &error_key)) {
		const char *const text = obs_module_text(error_key);
		obs_encoder_set_last_error(encoder, text);
		blog(LOG_ERROR, "[%s] %s", enc_name, text);
		return NULL;
	}

	struct qsv_encoder *enc = bzalloc(sizeof(*enc));
	enc->encoder = encoder;
	enc->codec = codec;
	enc->enc_name = enc_name;
	enc->first_packet = true;
	if (codec == QSV_CODEC_HEVC) {
		const char *profile_setting = obs_data_get_string(settings, "profile");
		enc->hevc_main10 = profile_setting && astrcmpi(profile_setting, "main10") == 0;
	}

	blog(LOG_INFO, "---------------------------------");

	enc->avcodec = avcodec_find_encoder_by_name(enc_lib);
	if (!enc->avcodec) {
		struct dstr error_message = {0};
		dstr_printf(&error_message, "Couldn't find FFmpeg encoder: %s", enc_lib);
		obs_encoder_set_last_error(encoder, error_message.array);
		dstr_free(&error_message);
		warn("Couldn't find encoder: '%s'", enc_lib);
		goto fail;
	}

	enc->context = avcodec_alloc_context3(enc->avcodec);
	if (!enc->context) {
		warn("Failed to allocate codec context");
		goto fail;
	}

	if (!qsv_update_initial(enc, settings))
		goto fail;

	return enc;

fail:
	qsv_destroy(enc);
	return NULL;
}

static void *qsv_av1_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return qsv_create_internal(settings, encoder, QSV_CODEC_AV1);
}

static void *qsv_hevc_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	return qsv_create_internal(settings, encoder, QSV_CODEC_HEVC);
}

static bool qsv_reconfigure(void *data, obs_data_t *settings)
{
	struct qsv_encoder *enc = data;
	if (!enc || !enc->context)
		return false;

	return qsv_apply_dynamic_bitrate(enc->context, settings);
}

static inline void copy_frame_data(AVFrame *pic, const struct encoder_frame *frame, int height,
				   enum AVPixelFormat format)
{
	int h_chroma_shift = 0;
	int v_chroma_shift = 0;
	av_pix_fmt_get_chroma_sub_sample(format, &h_chroma_shift, &v_chroma_shift);

	for (int plane = 0; plane < MAX_AV_PLANES; plane++) {
		if (!frame->data[plane] || !pic->data[plane])
			continue;

		int frame_rowsize = (int)frame->linesize[plane];
		int pic_rowsize = pic->linesize[plane];
		int bytes = frame_rowsize < pic_rowsize ? frame_rowsize : pic_rowsize;
		int plane_height = plane ? ((height + (1 << v_chroma_shift) - 1) >> v_chroma_shift) : height;

		for (int y = 0; y < plane_height; y++) {
			memcpy(pic->data[plane] + (size_t)y * (size_t)pic_rowsize,
			       frame->data[plane] + (size_t)y * (size_t)frame_rowsize, (size_t)bytes);
		}
	}
}

bool qsv_av1_keyframe(const uint8_t *data, size_t size)
{
	if (!data || size == 0)
		return false;

	bool reduced_still_picture = false;
	size_t pos = 0;

	while (pos < size) {
		const uint8_t hdr = data[pos++];
		if (hdr & 0x80) /* obu_forbidden_bit must be 0 */
			return false;

		const uint8_t obu_type = (hdr >> 3) & 0x0f;
		const bool has_ext = (hdr >> 2) & 1;
		const bool has_size = (hdr >> 1) & 1;

		if (has_ext) {
			if (pos >= size)
				return false;
			pos++;
		}

		size_t obu_size = size - pos;
		if (has_size) {
			uint64_t val = 0;
			bool terminated = false;
			for (unsigned int i = 0; i < 8 && pos < size; i++) {
				const uint8_t b = data[pos++];
				val |= (uint64_t)(b & 0x7f) << (i * 7);
				if (!(b & 0x80)) {
					terminated = true;
					break;
				}
			}
			if (!terminated || val > (uint64_t)(size - pos))
				return false;
			obu_size = (size_t)val;
		}

		if (obu_type == 1 /* OBU_SEQUENCE_HEADER */ && obu_size >= 1) {
			/* seq_profile(3) | still_picture(1) | reduced_still_picture_header(1) */
			reduced_still_picture = ((data[pos] >> 3) & 1) != 0;
		} else if ((obu_type == 3 /* OBU_FRAME_HEADER */ || obu_type == 6 /* OBU_FRAME */) && obu_size >= 1) {
			if (reduced_still_picture)
				return true;
			const uint8_t b0 = data[pos];
			const bool show_existing_frame = (b0 & 0x80) != 0;
			if (!show_existing_frame) {
				const uint8_t frame_type = (b0 >> 5) & 0x03;
				const bool show_frame = ((b0 >> 4) & 1) != 0;
				if (frame_type == 0 /* KEY_FRAME */ && show_frame)
					return true;
			}
		}

		pos += obu_size;
	}

	return false;
}

static void handle_first_packet(struct qsv_encoder *enc, AVPacket *av_pkt)
{
	if (enc->codec == QSV_CODEC_AV1) {
		for (int i = 0; i < av_pkt->side_data_elems; i++) {
			AVPacketSideData *sd = &av_pkt->side_data[i];
			if (sd->type == AV_PKT_DATA_NEW_EXTRADATA && sd->size > 0) {
				da_copy_array(enc->header, sd->data, sd->size);
				break;
			}
		}
		if (enc->header.num == 0 && enc->context->extradata && enc->context->extradata_size > 0)
			da_copy_array(enc->header, enc->context->extradata, (size_t)enc->context->extradata_size);

		da_copy_array(enc->buffer, av_pkt->data, (size_t)av_pkt->size);
	} else {
		uint8_t *new_packet = NULL;
		size_t new_size = 0;
		uint8_t *header = NULL;
		size_t header_size = 0;
		uint8_t *sei = NULL;
		size_t sei_size = 0;

		obs_extract_hevc_headers(av_pkt->data, (size_t)av_pkt->size, &new_packet, &new_size, &header,
					 &header_size, &sei, &sei_size);

		if (header && header_size > 0)
			da_copy_array(enc->header, header, header_size);
		if (sei && sei_size > 0)
			da_copy_array(enc->sei, sei, sei_size);
		if (new_packet && new_size > 0)
			da_copy_array(enc->buffer, new_packet, new_size);
		else
			da_copy_array(enc->buffer, av_pkt->data, (size_t)av_pkt->size);

		bfree(new_packet);
		bfree(header);
		bfree(sei);
	}
}

static bool qsv_encode(void *data, struct encoder_frame *frame, struct encoder_packet *packet, bool *received_packet)
{
	struct qsv_encoder *enc = data;
	const int64_t cur_ts = (int64_t)os_gettime_ns();
	const int64_t pause_offset = (int64_t)obs_encoder_get_pause_offset(enc->encoder);
	bool timeout = false;
	int ret;

	*received_packet = false;

	if (!enc->start_ts)
		enc->start_ts = cur_ts;
	if (!enc->has_first_pts) {
		enc->first_pts = frame->pts;
		enc->has_first_pts = true;
	}

	ret = qsv_prepare_frame_buffer(enc->vframe, (int)base_get_alignment());
	if (ret < 0) {
		warn("Failed to allocate writable video frame buffer: %s", av_err2str(ret));
		return false;
	}

	copy_frame_data(enc->vframe, frame, enc->height, enc->context->pix_fmt);
	enc->vframe->pts = frame->pts;

	bool got_packet = false;
	ret = avcodec_send_frame(enc->context, enc->vframe);
	if (ret == AVERROR(EAGAIN)) {
		/* Drain one output packet before retrying frame submission. */
		int recv_ret = avcodec_receive_packet(enc->context, enc->pkt);
		if (recv_ret == 0) {
			got_packet = true;
		} else if (recv_ret != AVERROR(EAGAIN) && recv_ret != AVERROR_EOF) {
			warn("Error receiving packet before retry: %s", av_err2str(recv_ret));
			return false;
		}

		ret = avcodec_send_frame(enc->context, enc->vframe);
	}

	if (ret < 0) {
		av_packet_unref(enc->pkt);
		warn("Error sending frame to encoder: %s", av_err2str(ret));
		return false;
	}

	if (!got_packet) {
		ret = avcodec_receive_packet(enc->context, enc->pkt);
		if (ret == 0) {
			got_packet = true;
		} else if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
			warn("Error encoding frame: %s", av_err2str(ret));
			return false;
		}
	}

	if (got_packet && enc->pkt->size > 0) {
		if (enc->first_packet) {
			handle_first_packet(enc, enc->pkt);
			enc->first_packet = false;
		} else {
			da_copy_array(enc->buffer, enc->pkt->data, (size_t)enc->pkt->size);
		}

		packet->pts = enc->pkt->pts;
		packet->dts = (enc->pkt->dts != AV_NOPTS_VALUE) ? enc->pkt->dts : enc->pkt->pts;
		packet->data = enc->buffer.array;
		packet->size = enc->buffer.num;
		packet->type = OBS_ENCODER_VIDEO;

		if (enc->codec == QSV_CODEC_HEVC) {
			packet->keyframe = obs_hevc_keyframe(packet->data, packet->size) ||
					   !!(enc->pkt->flags & AV_PKT_FLAG_KEY);
		} else {
			packet->keyframe = qsv_av1_keyframe(packet->data, packet->size) ||
					   !!(enc->pkt->flags & AV_PKT_FLAG_KEY);
		}

		*received_packet = true;

		if (enc->pkt->pts != AV_NOPTS_VALUE && enc->context->time_base.den > 0) {
			int64_t rel_pts = enc->pkt->pts - enc->first_pts;
			if (rel_pts >= 0) {
				const uint64_t num = (uint64_t)rel_pts * (uint64_t)enc->context->time_base.num;
				const int64_t recv_ts_nsec =
					(int64_t)util_mul_div64(num, (uint64_t)SEC_TO_NSEC,
								(uint64_t)enc->context->time_base.den) +
					enc->start_ts;

				if ((cur_ts - recv_ts_nsec - pause_offset) > TIMEOUT_MAX_NSEC) {
					char timeout_str[16];
					snprintf(timeout_str, sizeof(timeout_str), "%d", TIMEOUT_MAX_SEC);

					struct dstr error_text = {0};
					dstr_copy(&error_text, obs_module_text("Encoder.Timeout"));
					dstr_replace(&error_text, "%1", enc->enc_name);
					dstr_replace(&error_text, "%2", timeout_str);
					obs_encoder_set_last_error(enc->encoder, error_text.array);
					dstr_free(&error_text);

					error("Encoding queue duration surpassed %d seconds, terminating encoder",
					      TIMEOUT_MAX_SEC);
					timeout = true;
				}
			}
		}
	}

	av_packet_unref(enc->pkt);
	return !timeout;
}

static bool qsv_extra_data(void *data, uint8_t **extra_data, size_t *size)
{
	struct qsv_encoder *enc = data;
	if (!enc)
		return false;

	*extra_data = enc->header.array;
	*size = enc->header.num;
	return true;
}

static bool qsv_sei_data(void *data, uint8_t **sei_data, size_t *size)
{
	struct qsv_encoder *enc = data;
	if (!enc)
		return false;

	*sei_data = enc->sei.array;
	*size = enc->sei.num;
	return true;
}

static void qsv_defaults_internal(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "rate_control", "CBR");
	obs_data_set_default_int(settings, "bitrate", 6000);
	obs_data_set_default_int(settings, "max_bitrate", 9000);
	obs_data_set_default_int(settings, "cqp", 23);
	obs_data_set_default_int(settings, "icq_quality", 23);
	obs_data_set_default_string(settings, "preset", "medium");
	obs_data_set_default_int(settings, "keyint_sec", 0);
	obs_data_set_default_int(settings, "bf", 3);
	obs_data_set_default_string(settings, "qsv_device", "auto");
	obs_data_set_default_string(settings, "ffmpeg_opts", "");
}

static void qsv_av1_defaults(obs_data_t *settings)
{
	qsv_defaults_internal(settings);
}

static void qsv_hevc_defaults(obs_data_t *settings)
{
	qsv_defaults_internal(settings);
	obs_data_set_default_string(settings, "profile", "main");
}

static bool rate_control_modified(obs_properties_t *ppts, obs_property_t *p, obs_data_t *settings)
{
	UNUSED_PARAMETER(p);

	const char *rc = obs_data_get_string(settings, "rate_control");
	const bool vbr = astrcmpi(rc, "VBR") == 0;
	const bool cqp = astrcmpi(rc, "CQP") == 0;
	const bool icq = astrcmpi(rc, "ICQ") == 0;
	const bool cbr = !vbr && !cqp && !icq;

	obs_property_t *prop;

	prop = obs_properties_get(ppts, "bitrate");
	if (prop)
		obs_property_set_visible(prop, cbr || vbr);

	prop = obs_properties_get(ppts, "max_bitrate");
	if (prop)
		obs_property_set_visible(prop, vbr);

	prop = obs_properties_get(ppts, "cqp");
	if (prop)
		obs_property_set_visible(prop, cqp);

	prop = obs_properties_get(ppts, "icq_quality");
	if (prop)
		obs_property_set_visible(prop, icq);

	return true;
}

static obs_properties_t *qsv_properties_internal(enum qsv_codec_type codec)
{
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p;

	p = obs_properties_add_list(props, "rate_control", obs_module_text("RateControl"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "CBR", "CBR");
	obs_property_list_add_string(p, "VBR", "VBR");
	obs_property_list_add_string(p, "CQP", "CQP");
	obs_property_list_add_string(p, "ICQ", "ICQ");
	obs_property_set_modified_callback(p, rate_control_modified);

	p = obs_properties_add_int(props, "bitrate", obs_module_text("Bitrate"), 50, 300000, 50);
	obs_property_int_set_suffix(p, " Kbps");

	p = obs_properties_add_int(props, "max_bitrate", obs_module_text("MaxBitrate"), 50, 300000, 50);
	obs_property_int_set_suffix(p, " Kbps");

	int max_cqp = (codec == QSV_CODEC_AV1) ? 63 : 51;
	p = obs_properties_add_int(props, "cqp", obs_module_text("CQPQuality"), 1, max_cqp, 1);
	obs_property_set_long_description(
		p, obs_module_text(codec == QSV_CODEC_AV1 ? "CQPQuality.ToolTip.AV1" : "CQPQuality.ToolTip.HEVC"));

	p = obs_properties_add_int(props, "icq_quality", obs_module_text("ICQQuality"), 1, 51, 1);
	obs_property_set_long_description(p, obs_module_text("ICQQuality.ToolTip"));

	p = obs_properties_add_list(props, "preset", obs_module_text("Preset"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, obs_module_text("Preset.VerySlow"), "veryslow");
	obs_property_list_add_string(p, obs_module_text("Preset.Slower"), "slower");
	obs_property_list_add_string(p, obs_module_text("Preset.Slow"), "slow");
	obs_property_list_add_string(p, obs_module_text("Preset.Medium"), "medium");
	obs_property_list_add_string(p, obs_module_text("Preset.Fast"), "fast");
	obs_property_list_add_string(p, obs_module_text("Preset.Faster"), "faster");
	obs_property_list_add_string(p, obs_module_text("Preset.VeryFast"), "veryfast");

	if (codec == QSV_CODEC_HEVC) {
		p = obs_properties_add_list(props, "profile", obs_module_text("Profile"), OBS_COMBO_TYPE_LIST,
					    OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("Profile.Main"), "main");
		obs_property_list_add_string(p, obs_module_text("Profile.Main10"), "main10");
	}

	p = obs_properties_add_int(props, "keyint_sec", obs_module_text("KeyframeIntervalSec"), 0, 20, 1);
	obs_property_int_set_suffix(p, " s");

	obs_properties_add_int(props, "bf", obs_module_text("BFrames"), 0, 7, 1);

	p = obs_properties_add_list(props, "qsv_device", obs_module_text("QSVDevice"), OBS_COMBO_TYPE_EDITABLE,
				    OBS_COMBO_FORMAT_STRING);
	obs_property_set_long_description(p, obs_module_text("QSVDevice.ToolTip"));
	obs_property_list_add_string(p, "auto", "auto");
#if defined(__linux__) || defined(__FreeBSD__)
	os_glob_t *glob = NULL;
	if (os_glob("/dev/dri/renderD*", 0, &glob) == 0 && glob) {
		for (size_t i = 0; i < glob->gl_pathc; i++) {
			const char *path = glob->gl_pathv[i].path;
			if (path && *path)
				obs_property_list_add_string(p, path, path);
		}
		os_globfree(glob);
	}
#endif

	p = obs_properties_add_text(props, "ffmpeg_opts", obs_module_text("FFmpegOpts"), OBS_TEXT_DEFAULT);
	obs_property_set_long_description(
		p, obs_module_text(codec == QSV_CODEC_AV1 ? "FFmpegOpts.ToolTip.AV1" : "FFmpegOpts.ToolTip.HEVC"));

	return props;
}

static obs_properties_t *qsv_av1_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	return qsv_properties_internal(QSV_CODEC_AV1);
}

static obs_properties_t *qsv_hevc_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	return qsv_properties_internal(QSV_CODEC_HEVC);
}

struct obs_encoder_info qsv_av1_encoder_info = {
	.id = "ffmpeg_qsv_av1",
	.type = OBS_ENCODER_VIDEO,
	.codec = "av1",
	.get_name = qsv_av1_getname,
	.create = qsv_av1_create,
	.destroy = qsv_destroy,
	.encode = qsv_encode,
	.update = qsv_reconfigure,
	.get_defaults = qsv_av1_defaults,
	.get_properties = qsv_av1_properties,
	.get_extra_data = qsv_extra_data,
	.get_video_info = qsv_video_info,
	.caps = OBS_ENCODER_CAP_DYN_BITRATE,
};

struct obs_encoder_info qsv_hevc_encoder_info = {
	.id = "ffmpeg_qsv_hevc",
	.type = OBS_ENCODER_VIDEO,
	.codec = "hevc",
	.get_name = qsv_hevc_getname,
	.create = qsv_hevc_create,
	.destroy = qsv_destroy,
	.encode = qsv_encode,
	.update = qsv_reconfigure,
	.get_defaults = qsv_hevc_defaults,
	.get_properties = qsv_hevc_properties,
	.get_extra_data = qsv_extra_data,
	.get_sei_data = qsv_sei_data,
	.get_video_info = qsv_video_info,
	.caps = OBS_ENCODER_CAP_DYN_BITRATE,
};
