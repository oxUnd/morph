#include "settings.h"
#include <nb/cleanup.h>
#include <inttypes.h>
#include <locale.h>
#include <math.h>
#include <string.h>

static int settings_string(nb_buf *out, nb_str value)
{
	nb_buf_append_char(out, '"');
	for (size_t i = 0; i < value.len; i++) {
		unsigned char byte = (unsigned char)value.ptr[i];
		if (byte == '"' || byte == '\\') {
			nb_buf_append_char(out, '\\');
			nb_buf_append_char(out, (char)byte);
		} else if (byte < 0x20 || byte == 0x7f) {
			nb_buf_printf(out, "\\u%04x", (unsigned int)byte);
		} else {
			nb_buf_append_char(out, (char)byte);
		}
	}

	nb_buf_append_char(out, '"');
	return nb_buf_status(out);
}

static int settings_datetime(nb_buf *out, const nb_toml_value *value, bool json)
{
	nb_toml_datetime date = {0};
	nb_buf text NB_CLEANUP(nb_buf_destroy) = {0};

	if (!nb_toml_get_datetime(value, &date))
		return NB_ERR_INVAL;

	if (date.kind != NB_TOML_LOCAL_TIME)
		nb_buf_printf(&text, "%04d-%02d-%02d", date.year, date.month, date.day);

	if (date.kind != NB_TOML_LOCAL_DATE) {
		if (date.kind != NB_TOML_LOCAL_TIME)
			nb_buf_append_char(&text, 'T');

		nb_buf_printf(&text, "%02d:%02d:%02d.%09u", date.hour, date.minute,
			      date.second, date.nanosecond);
	}

	if (date.kind == NB_TOML_OFFSET_DATETIME) {
		int offset = date.offset_minutes;
		int magnitude = offset < 0 ? -offset : offset;

		nb_buf_printf(&text, "%c%02d:%02d", offset < 0 ? '-' : '+',
			      magnitude / 60, magnitude % 60);
	}

	if (!nb_buf_ok(&text))
		return nb_buf_status(&text);

	if (json)
		return settings_string(out, nb_buf_str(&text));

	nb_buf_append(out, text.ptr, text.len);
	return nb_buf_status(out);
}

static int settings_value(nb_buf *out, const nb_toml_value *defaults,
			  const nb_toml_value *overrides, bool json);

static int settings_float(nb_buf *out, double number, bool json)
{
	nb_buf formatted NB_CLEANUP(nb_buf_destroy) = {0};

	if (!isfinite(number)) {
		if (json)
			return NB_ERR_UNSUPPORTED;

		nb_buf_append_cstr(out, isnan(number) ? "nan" : signbit(number) ? "-inf" : "inf");
		return nb_buf_status(out);
	}

	nb_buf_printf(&formatted, "%.17e", number);
	if (!nb_buf_ok(&formatted))
		return nb_buf_status(&formatted);

	/* The CLI selects the user's locale; TOML and JSON always need a dot. */
	const char *decimal = localeconv()->decimal_point;
	const char *point = decimal[0] ? strstr(nb_buf_cstr(&formatted), decimal) : NULL;
	if (point) {
		nb_buf_append(out, formatted.ptr, (size_t)(point - formatted.ptr));
		nb_buf_append_char(out, '.');
		nb_buf_append_cstr(out, point + strlen(decimal));
	} else {
		nb_buf_append(out, formatted.ptr, formatted.len);
	}

	return nb_buf_status(out);
}

static int settings_member(nb_buf *out, nb_str key, const nb_toml_value *defaults,
			   const nb_toml_value *overrides, bool json, bool *first)
{
	if (!*first)
		nb_buf_append_char(out, ',');

	*first = false;
	int rc = settings_string(out, key);
	if (rc != NB_OK)
		return rc;

	nb_buf_append_char(out, json ? ':' : '=');
	return settings_value(out, defaults, overrides, json);
}

static int settings_table(nb_buf *out, const nb_toml_value *defaults,
			  const nb_toml_value *overrides, bool json)
{
	bool first = true;

	nb_buf_append_char(out, '{');
	for (size_t i = 0; i < nb_toml_table_size(defaults); i++) {
		nb_str key = nb_toml_table_key_at(defaults, i);
		int rc = settings_member(out, key, nb_toml_table_value_at(defaults, i),
			nb_toml_table_get(overrides, key), json, &first);
		if (rc != NB_OK)
			return rc;
	}

	for (size_t i = 0; i < nb_toml_table_size(overrides); i++) {
		nb_str key = nb_toml_table_key_at(overrides, i);
		if (nb_toml_table_get(defaults, key))
			continue;

		int rc = settings_member(out, key, NULL,
			nb_toml_table_value_at(overrides, i), json, &first);
		if (rc != NB_OK)
			return rc;
	}

	nb_buf_append_char(out, '}');
	return nb_buf_status(out);
}

static int settings_value(nb_buf *out, const nb_toml_value *defaults,
			  const nb_toml_value *overrides, bool json)
{
	const nb_toml_value *value = overrides ? overrides : defaults;

	switch (nb_toml_type_of(value)) {
	case NB_TOML_TABLE:
		return settings_table(out,
			nb_toml_type_of(defaults) == NB_TOML_TABLE ? defaults : NULL,
			nb_toml_type_of(overrides) == NB_TOML_TABLE ? overrides : NULL, json);
	case NB_TOML_ARRAY:
		nb_buf_append_char(out, '[');
		for (size_t i = 0; i < nb_toml_array_size(value); i++) {
			if (i)
				nb_buf_append_char(out, ',');

			int rc = settings_value(out, nb_toml_array_get(value, i), NULL, json);
			if (rc != NB_OK)
				return rc;
		}

		nb_buf_append_char(out, ']');
		break;
	case NB_TOML_STRING:
		return settings_string(out, nb_toml_string(value));
	case NB_TOML_INTEGER:
		nb_buf_printf(out, "%" PRId64, nb_toml_integer(value));
		break;
	case NB_TOML_FLOAT:
		return settings_float(out, nb_toml_float(value), json);
	case NB_TOML_BOOLEAN:
		nb_buf_append_cstr(out, nb_toml_boolean(value) ? "true" : "false");
		break;
	case NB_TOML_DATETIME:
		return settings_datetime(out, value, json);
	default:
		return NB_ERR_INVAL;
	}

	return nb_buf_status(out);
}

int config_settings_append(nb_buf *out, const nb_toml_value *defaults,
			   const nb_toml_value *overrides)
{
	if (!out)
		return NB_ERR_INVAL;

	return settings_value(out, defaults, overrides, false);
}

int config_settings_json_append(nb_buf *out, const nb_toml_value *settings)
{
	if (!out)
		return NB_ERR_INVAL;

	return settings_value(out, settings, NULL, true);
}
