#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <obs-module.h>
#include <media-io/video-io.h>
#include <libavcodec/avcodec.h>

enum qsv_codec_type {
	QSV_CODEC_AV1,
	QSV_CODEC_HEVC,
};

struct qsv_applied_config {
	const char *rate_control;
	const char *preset;
	const char *ffmpeg_preset;
	const char *profile;
	int bitrate;
	int max_bitrate;
	int cqp;
	int effective_qp;
	int icq_quality;
	int keyint_sec;
	int bf;
};

extern struct obs_encoder_info qsv_av1_encoder_info;
extern struct obs_encoder_info qsv_hevc_encoder_info;

const char *qsv_preset_to_ffmpeg(const char *preset);
bool qsv_valid_video_format(enum video_format format);
enum video_format qsv_select_video_format(enum video_format preferred, enum video_format current, bool force_p010);
bool qsv_validate_input_format(enum video_format format, enum video_colorspace colorspace, const char **error_key);

bool qsv_configure_codec_context(AVCodecContext *ctx, enum qsv_codec_type codec, obs_data_t *settings,
				 const struct video_output_info *voi, const struct video_scale_info *info,
				 uint32_t width, uint32_t height, struct qsv_applied_config *out_cfg);

bool qsv_apply_dynamic_bitrate(AVCodecContext *ctx, obs_data_t *settings);
bool qsv_attach_hdr_pq_metadata(AVFrame *frame, float hdr_nominal_peak_level);
int qsv_prepare_frame_buffer(AVFrame *frame, int align);
bool qsv_av1_keyframe(const uint8_t *data, size_t size);
