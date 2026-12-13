#include "runtime/input_reference.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/str.h>
#include <nb/utf8.h>
#include <stdbool.h>
#include <string.h>

static int reference_decode(nb_str value, char *out, size_t capacity)
{
	nb_buf decoded NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = nb_url_decode(value, false, &decoded, NULL);
	if (rc)
		return rc;

	if (memchr(nb_buf_cstr(&decoded), 0, nb_buf_len(&decoded)) ||
	    nb_utf8_validate(nb_buf_str(&decoded), NULL) != NB_UTF8_OK)
		return NB_ERR_INVAL;

	for (size_t index = 0; index < nb_buf_len(&decoded); index++) {
		unsigned char character = (unsigned char)nb_buf_cstr(&decoded)[index];
		if (character < 32 || character == 127 || character == '\\')
			return NB_ERR_INVAL;
	}

	return nb_str_copy_to(nb_buf_str(&decoded), out, capacity);
}

static int reference_id(nb_str value, char out[201])
{
	int rc = reference_decode(value, out, 201);
	if (!rc && (!*out || strchr(out, '/') || !strcmp(out, ".") || !strcmp(out, "..")))
		rc = NB_ERR_INVAL;

	return rc;
}

static int reference_file(nb_str address, struct input_reference *out)
{
	out->kind = INPUT_REFERENCE_FILE;
	const char *slash = memchr(address.ptr, '/', address.len);
	nb_str first = slash ? nb_str_from_parts(address.ptr, (size_t)(slash - address.ptr)) : address;
	const char *root = "workspace";
	if (!nb_str_cmp(first, NB_STR_LIT("workspace")) ||
	    !nb_str_cmp(first, NB_STR_LIT("output"))) {
		if (!slash)
			return NB_ERR_INVAL;

		root = !nb_str_cmp(first, NB_STR_LIT("output")) ? "output" : "workspace";
		address = nb_str_from_parts(slash + 1, address.len - first.len - 1);
	}

	int rc = nb_str_copy_to(nb_str_from_cstr(root), out->root, sizeof(out->root));
	if (!rc)
		rc = reference_decode(address, out->path, sizeof(out->path));

	if (rc || !*out->path || out->path[0] == '/')
		return rc ? rc : NB_ERR_INVAL;

	const char *part = out->path;
	for (const char *cursor = part;; cursor++) {
		if (*cursor && *cursor != '/')
			continue;

		size_t length = (size_t)(cursor - part);
		if (!length || (length == 1 && part[0] == '.') ||
		    (length == 2 && part[0] == '.' && part[1] == '.'))
			return NB_ERR_INVAL;

		if (!*cursor)
			break;

		part = cursor + 1;
	}

	return NB_OK;
}

static int reference_canvas(nb_str address, const char *session, struct input_reference *out)
{
	out->kind = INPUT_REFERENCE_CANVAS;
	nb_str parts[4] = {0};
	size_t count = 0, offset = 0;
	while (offset < address.len) {
		if (count == NB_ARRAY_SIZE(parts))
			return NB_ERR_INVAL;

		const char *begin = address.ptr + offset;
		const char *slash = memchr(begin, '/', address.len - offset);
		size_t length = slash ? (size_t)(slash - begin) : address.len - offset;
		if (!length || (slash && offset + length + 1 == address.len))
			return NB_ERR_INVAL;

		parts[count++] = nb_str_from_parts(begin, length);
		offset += length + 1;
	}

	if (!count)
		return NB_ERR_INVAL;

	if (count == 1 && nb_str_cmp(parts[0], NB_STR_LIT("current")) &&
	    (parts[0].len < 4 || memcmp(parts[0].ptr, "ses_", 4))) {
		int rc = session ? reference_id(nb_str_from_cstr(session), out->session) : NB_ERR_INVAL;
		return rc ? rc : reference_id(parts[0], out->item);
	}

	nb_str owner = !nb_str_cmp(parts[0], NB_STR_LIT("current"))
		? nb_str_from_cstr(session ? session : "") : parts[0];
	int rc = reference_id(owner, out->session);
	if (rc || count == 1)
		return rc;

	if (!nb_str_cmp(parts[1], NB_STR_LIT("templates"))) {
		if (count < 3)
			return NB_ERR_INVAL;

		rc = reference_id(parts[2], out->template_id);
		return rc || count == 3 ? rc : reference_id(parts[3], out->item);
	}

	return count == 2 ? reference_id(parts[1], out->item) : NB_ERR_INVAL;
}

int input_reference_parse(const char *uri, const char *session, struct input_reference *out)
{
	if (!uri || !out || strlen(uri) > 16000 || strchr(uri, '#'))
		return NB_ERR_INVAL;

	struct input_reference value = {0};
	const char *address;
	bool file;
	if (!strncmp(uri, "files://", 8)) {
		address = uri + 8;
		file = true;
	} else if (!strncmp(uri, "morph-file://", 13)) {
		address = uri + 13;
		if (strncmp(address, "workspace/", 10) && strncmp(address, "output/", 7))
			return NB_ERR_INVAL;

		file = true;
	} else if (!strncmp(uri, "morph-canvas://", 15)) {
		address = uri + 15;
		file = false;
	} else if (!strncmp(uri, "canvas://", 9)) {
		address = uri + 9;
		file = false;
	} else {
		return NB_ERR_UNSUPPORTED;
	}

	const char *query = strchr(address, '?');
	nb_str path = query ? nb_str_from_parts(address, (size_t)(query - address))
		: nb_str_from_cstr(address);
	int rc = file ? reference_file(path, &value) : reference_canvas(path, session, &value);
	if (!rc && query) {
		if (file || strncmp(query, "?version=", 9) || strchr(query + 9, '&'))
			return NB_ERR_INVAL;

		rc = reference_id(nb_str_from_cstr(query + 9), value.version);
	}

	if (!rc)
		*out = value;

	return rc;
}
