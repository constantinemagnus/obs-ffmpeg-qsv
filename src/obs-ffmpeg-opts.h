#pragma once

#include <stddef.h>

struct qsv_ffmpeg_option {
	char *name;
	char *value;
};

struct qsv_ffmpeg_options {
	struct qsv_ffmpeg_option *options;
	size_t count;
};

struct qsv_ffmpeg_options qsv_parse_ffmpeg_options(const char *opts_str);
void qsv_free_ffmpeg_options(struct qsv_ffmpeg_options *opts);
