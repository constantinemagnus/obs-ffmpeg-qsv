/******************************************************************************
    FFmpeg Intel Quick Sync Video (AV1 / HEVC) OBS Studio Encoder Plugin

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

#include <obs-module.h>
#include <libavcodec/avcodec.h>

#include "obs-ffmpeg-qsv.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-ffmpeg-qsv", "en-US")

MODULE_EXPORT const char *obs_module_name(void)
{
	return "FFmpeg QuickSync AV1/HEVC";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "FFmpeg Intel Quick Sync Video AV1 and HEVC hardware video encoders";
}

static bool register_qsv_encoder_if_available(const struct obs_encoder_info *info, const char *ffmpeg_codec_name)
{
	const AVCodec *codec = avcodec_find_encoder_by_name(ffmpeg_codec_name);
	if (!codec) {
		blog(LOG_INFO, "[obs-ffmpeg-qsv] FFmpeg encoder '%s' not available; skipping '%s'", ffmpeg_codec_name,
		     info->id);
		return false;
	}

	obs_register_encoder(info);
	blog(LOG_INFO, "[obs-ffmpeg-qsv] Registered encoder '%s' (%s)", info->id, ffmpeg_codec_name);
	return true;
}

bool obs_module_load(void)
{
	register_qsv_encoder_if_available(&qsv_av1_encoder_info, "av1_qsv");
	register_qsv_encoder_if_available(&qsv_hevc_encoder_info, "hevc_qsv");
	return true;
}
