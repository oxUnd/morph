#include "tool_arguments.h"
#include <nb/buf.h>
#include <nb/utf8.h>
#include <math.h>
#include <string.h>

/* Validate the common JSON tool vocabulary. Domain constraints remain with
 * the tool. Never include argument values except safe pagination counts. */
struct argument_check {
	nb_buf path;
	nb_buf error;
	bool builtin;
};

static void argument_check_cleanup(struct argument_check *check)
{
	nb_buf_destroy(&check->path);
	nb_buf_destroy(&check->error);
}

static const cJSON *field(const cJSON *object, const char *key)
{
	return cJSON_GetObjectItemCaseSensitive(object, key);
}

static int reject(struct argument_check *check, const char *reason)
{
	if (!nb_buf_printf(&check->error, "%s %s.", check->path.len ?
			   nb_buf_cstr(&check->path) : "arguments", reason))
		return NB_ERR_NOMEM;

	return NB_ERR_INVAL;
}

static bool matches_type(const cJSON *type, const cJSON *value)
{
	if (cJSON_IsArray(type)) {
		for (const cJSON *item = type->child; item; item = item->next) {
			if (matches_type(item, value))
				return true;
		}

		return false;
	}

	const char *name = cJSON_GetStringValue(type);
	if (!name)
		return true;

	if (!strcmp(name, "integer"))
		return cJSON_IsNumber(value) && isfinite(value->valuedouble) &&
			trunc(value->valuedouble) == value->valuedouble;

	if (!strcmp(name, "number"))
		return cJSON_IsNumber(value) && isfinite(value->valuedouble);

	if (!strcmp(name, "object"))
		return cJSON_IsObject(value);

	if (!strcmp(name, "array"))
		return cJSON_IsArray(value);

	if (!strcmp(name, "string"))
		return cJSON_IsString(value);

	if (!strcmp(name, "boolean"))
		return cJSON_IsBool(value);

	return strcmp(name, "null") || cJSON_IsNull(value);
}

static int bounds(struct argument_check *check, const cJSON *schema, double value,
		  const char *low, const char *high, const char *unit)
{
	const cJSON *min = field(schema, low);
	const cJSON *max = field(schema, high);
	if ((!cJSON_IsNumber(min) || value >= min->valuedouble) &&
	    (!cJSON_IsNumber(max) || value <= max->valuedouble))
		return NB_OK;

	nb_buf *error = &check->error;
	const char *path = nb_buf_cstr(&check->path);
	nb_buf_printf(error, "%s must have %s", path, unit);
	if (cJSON_IsNumber(min) && cJSON_IsNumber(max))
		nb_buf_printf(error, " between %g and %g", min->valuedouble, max->valuedouble);
	else if (cJSON_IsNumber(min))
		nb_buf_printf(error, " of at least %g", min->valuedouble);
	else
		nb_buf_printf(error, " of at most %g", max->valuedouble);

	if (!strcmp(high, "maxItems") && cJSON_IsNumber(max) && value > max->valuedouble)
		nb_buf_printf(error, " (received %.0f, maximum %.0f)", value, max->valuedouble);

	if (check->builtin && (!strcmp(path, "limit") || !strcmp(path, "offset")))
		nb_buf_printf(error, " (received %g)", value);

	nb_buf_append_char(error, '.');
	const char *hint = cJSON_GetStringValue(field(schema, "description"));
	if (check->builtin && hint && strlen(hint) <= 200)
		nb_buf_printf(error, " %s", hint);

	return nb_buf_ok(error) ? NB_ERR_INVAL : NB_ERR_NOMEM;
}

static int validate(struct argument_check *check, const cJSON *schema, const cJSON *value);

static int object_fields(struct argument_check *check, const cJSON *schema, const cJSON *value)
{
	const cJSON *props = field(schema, "properties");
	const cJSON *required = field(schema, "required");
	size_t length = check->path.len;
	for (const cJSON *key = required ? required->child : NULL; key; key = key->next) {
		const char *name = cJSON_GetStringValue(key);
		if (name && !field(value, name)) {
			if (!nb_buf_printf(&check->path, "%s%s", length ? "." : "", name))
				return NB_ERR_NOMEM;

			return reject(check, "is required");
		}
	}

	const cJSON *extra = field(schema, "additionalProperties");
	for (const cJSON *item = value->child; item; item = item->next) {
		const cJSON *rule = field(props, item->string);
		if (!rule && field(schema, "patternProperties"))
			continue;

		if (!rule && cJSON_IsFalse(extra)) {
			int rc = reject(check, "contains an unknown field");
			if (rc != NB_ERR_INVAL)
				return rc;

			nb_buf_append_cstr(&check->error, " Remove undeclared fields.");
			if (check->builtin && props && props->child) {
				nb_buf_append_cstr(&check->error, " Allowed fields:");
				for (const cJSON *key = props->child; key; key = key->next)
					nb_buf_printf(&check->error, " %s", key->string);
			}

			return nb_buf_ok(&check->error) ? NB_ERR_INVAL : NB_ERR_NOMEM;
		}

		if (!rule && !cJSON_IsObject(extra))
			continue;

		if (!nb_buf_printf(&check->path, "%s%s", length ? "." : "",
				   rule ? rule->string : "*"))
			return NB_ERR_NOMEM;

		int rc = validate(check, rule ? rule : extra, item);
		if (rc)
			return rc;

		nb_buf_truncate(&check->path, length);
	}

	return NB_OK;
}

static int array_items(struct argument_check *check, const cJSON *schema, const cJSON *value)
{
	int rc = bounds(check, schema, cJSON_GetArraySize(value), "minItems", "maxItems",
			"an item count");
	const cJSON *items = field(schema, "items");
	if (rc || !cJSON_IsObject(items))
		return rc;

	size_t length = check->path.len;
	int index = 0;
	for (const cJSON *item = value->child; item; item = item->next) {
		if (!nb_buf_printf(&check->path, "[%d]", index++))
			return NB_ERR_NOMEM;

		rc = validate(check, items, item);
		if (rc)
			return rc;

		nb_buf_truncate(&check->path, length);
	}

	return NB_OK;
}

static int alternatives(struct argument_check *check, const cJSON *choices, const cJSON *value)
{
	/* When exactly one alternative names this tag, preserve its field error
	 * if no branch matches. Other branches may still accept the object. */
	const cJSON *tagged = NULL;
	int matches = 0;
	size_t length = check->path.len;
	for (const cJSON *choice = choices->child; choice; choice = choice->next) {
		int rc = validate(check, choice, value);
		if (rc != NB_ERR_INVAL)
			return rc;

		const cJSON *props = field(choice, "properties");
		for (const cJSON *prop = props ? props->child : NULL; prop; prop = prop->next) {
			const cJSON *tags = field(prop, "enum");
			if (cJSON_GetArraySize(tags) == 1 &&
			    cJSON_Compare(tags->child, field(value, prop->string), true)) {
				tagged = choice;
				matches++;
				break;
			}
		}

		nb_buf_truncate(&check->path, length);
		nb_buf_truncate(&check->error, 0);
	}

	if (matches == 1)
		return validate(check, tagged, value);

	return reject(check, "must match one of the declared alternatives");
}

static int validate(struct argument_check *check, const cJSON *schema, const cJSON *value)
{
	const cJSON *type = field(schema, "type");
	if (!matches_type(type, value)) {
		const char *name = cJSON_GetStringValue(type);
		if (!nb_buf_printf(&check->error, "%s must be of type %s.",
				   check->path.len ? nb_buf_cstr(&check->path) : "arguments",
				   name ? name : "one of the declared types"))
			return NB_ERR_NOMEM;

		const char *hint = cJSON_GetStringValue(field(schema, "description"));
		if (check->builtin && hint && strlen(hint) <= 200 &&
		    !nb_buf_printf(&check->error, " %s", hint))
			return NB_ERR_NOMEM;

		return NB_ERR_INVAL;
	}

	const cJSON *options = field(schema, "enum");
	if (cJSON_IsArray(options)) {
		const cJSON *item = options->child;
		while (item && !cJSON_Compare(item, value, true))
			item = item->next;

		if (!item)
			return reject(check, "must be one of the declared enum values");
	}

	const cJSON *constant = field(schema, "const");
	if (constant && !cJSON_Compare(constant, value, true))
		return reject(check, "must match the declared constant");

	const cJSON *choices = field(schema, "anyOf");
	if (cJSON_IsArray(choices)) {
		int rc = alternatives(check, choices, value);
		if (rc)
			return rc;
	}

	if (cJSON_IsObject(value))
		return object_fields(check, schema, value);

	if (cJSON_IsArray(value))
		return array_items(check, schema, value);

	if (cJSON_IsNumber(value))
		return bounds(check, schema, value->valuedouble, "minimum", "maximum", "a value");

	if (cJSON_IsString(value) && (field(schema, "minLength") || field(schema, "maxLength"))) {
		size_t count = nb_utf8_count(nb_str_from_cstr(value->valuestring));
		if (count == SIZE_MAX)
			return reject(check, "must be a valid UTF-8 string");

		return bounds(check, schema, (double)count, "minLength", "maxLength",
			      "a character count");
	}

	return NB_OK;
}

int tool_arguments_check(const struct tool_handle *handle, const char *name, const char *args,
			 struct tool_result *result)
{
	if (!handle->input_schema)
		return NB_OK;

	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) =
		args ? cJSON_ParseWithOpts(args, NULL, 1) : NULL;
	struct argument_check check NB_CLEANUP(argument_check_cleanup) = {
		.builtin = handle->origin == TOOL_ORIGIN_BUILTIN,
	};
	int rc = value ? validate(&check, handle->input_schema, value)
		       : reject(&check, "must be a valid JSON object");
	if (rc == NB_ERR_INVAL) {
		/* Closed built-in tools can explain how to correct a mixed call
		 * without echoing an untrusted property name or its value. */
		const char *hint = cJSON_GetStringValue(field(handle->input_schema, "description"));
		if (check.builtin && hint && strlen(hint) <= 200 && cJSON_IsObject(value) &&
		    cJSON_IsFalse(field(handle->input_schema, "additionalProperties")) &&
		    !nb_buf_printf(&check.error, " %s", hint))
			return NB_ERR_NOMEM;

		int error = tool_result_error_format(result, "invalid_arguments", "%s: %s",
						     name, nb_buf_cstr(&check.error));
		if (error)
			rc = error;
	}


	return rc;
}
