#include "obs-ffmpeg-opts.h"

#include <ctype.h>
#include <stdbool.h>
#include <string.h>
#include <util/bmem.h>
#include <util/darray.h>
#include <util/dstr.h>

static void skip_spaces(const char **p)
{
	while (**p && isspace((unsigned char)**p))
		(*p)++;
}

static bool read_token(const char **p, struct dstr *out, bool stop_on_equals)
{
	dstr_resize(out, 0);

	char quote = 0;
	bool saw_any = false;

	while (**p) {
		char c = **p;

		if (quote) {
			if (c == '\\' && (*p)[1] != '\0') {
				(*p)++;
				dstr_cat_ch(out, **p);
				(*p)++;
				saw_any = true;
				continue;
			}
			if (c == quote) {
				quote = 0;
				(*p)++;
				saw_any = true;
				continue;
			}
			dstr_cat_ch(out, c);
			(*p)++;
			saw_any = true;
			continue;
		}

		if (isspace((unsigned char)c))
			break;
		if (stop_on_equals && c == '=')
			break;

		if (c == '\'' || c == '"') {
			quote = c;
			(*p)++;
			saw_any = true;
			continue;
		}

		if (c == '\\' && (*p)[1] != '\0') {
			(*p)++;
			dstr_cat_ch(out, **p);
			(*p)++;
			saw_any = true;
			continue;
		}

		dstr_cat_ch(out, c);
		(*p)++;
		saw_any = true;
	}

	return saw_any;
}

struct qsv_ffmpeg_options qsv_parse_ffmpeg_options(const char *opts_str)
{
	struct qsv_ffmpeg_options result = {0};
	if (!opts_str || !*opts_str)
		return result;

	DARRAY(struct qsv_ffmpeg_option) list;
	da_init(list);

	struct dstr name = {0};
	struct dstr value = {0};
	const char *p = opts_str;

	while (*p) {
		skip_spaces(&p);
		if (!*p)
			break;

		read_token(&p, &name, true);

		if (*p != '=') {
			/* Skip malformed token without '=' */
			while (*p && !isspace((unsigned char)*p))
				p++;
			continue;
		}

		/* Consume '=' */
		p++;

		if (name.len == 0) {
			/* Skip empty key '=value' */
			read_token(&p, &value, false);
			continue;
		}

		read_token(&p, &value, false);

		struct qsv_ffmpeg_option opt = {
			.name = bstrdup(name.array ? name.array : ""),
			.value = bstrdup(value.array ? value.array : ""),
		};
		da_push_back(list, &opt);
	}

	dstr_free(&name);
	dstr_free(&value);

	result.options = list.array;
	result.count = list.num;
	return result;
}

void qsv_free_ffmpeg_options(struct qsv_ffmpeg_options *opts)
{
	if (!opts)
		return;

	for (size_t i = 0; i < opts->count; i++) {
		bfree(opts->options[i].name);
		bfree(opts->options[i].value);
	}
	bfree(opts->options);
	opts->options = NULL;
	opts->count = 0;
}
