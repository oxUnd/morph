#include "models/image_gen.h"
#include "models/media_output.h"
#include "media/image.h"
#include "stb_image.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/hash.h>
#include <nb/str.h>
#include <stdint.h>
#include <string.h>

void image_input_snapshot_cleanup(struct image_input_snapshot *snapshot)
{
	if (!snapshot)
		return;

	if (snapshot->path[0])
		nb_file_remove(snapshot->path, NULL);

	memset(snapshot, 0, sizeof(*snapshot));
}

static unsigned int image_exif_u16(const unsigned char *bytes, bool little_endian)
{
	return little_endian ? (unsigned int)bytes[0] | (unsigned int)bytes[1] << 8
			     : (unsigned int)bytes[0] << 8 | (unsigned int)bytes[1];
}

static uint32_t image_exif_u32(const unsigned char *bytes, bool little_endian)
{
	return little_endian
		? (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
		  (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24
		: (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
		  (uint32_t)bytes[2] << 8 | (uint32_t)bytes[3];
}

/* Orientation belongs to IFD0. Malformed orientation metadata is unsafe for
 * strict selections because browser and native decoders may interpret it differently. */
static int image_tiff_orientation(const unsigned char *bytes, size_t length)
{
	if (length < 8 || (memcmp(bytes, "II", 2) && memcmp(bytes, "MM", 2)))
		return 0;

	bool little_endian = bytes[0] == 'I';
	if (image_exif_u16(bytes + 2, little_endian) != 42)
		return 0;

	size_t offset = image_exif_u32(bytes + 4, little_endian);
	if (offset > length || length - offset < 2)
		return 0;

	unsigned int count = image_exif_u16(bytes + offset, little_endian);
	offset += 2;
	if (count > (length - offset) / 12)
		return 0;

	int orientation = 1;
	bool found = false;
	for (unsigned int index = 0; index < count; index++) {
		const unsigned char *entry = bytes + offset + (size_t)index * 12;
		if (image_exif_u16(entry, little_endian) != 0x0112)
			continue;

		if (found || image_exif_u16(entry + 2, little_endian) != 3 ||
		    image_exif_u32(entry + 4, little_endian) != 1)
			return 0;

		orientation = (int)image_exif_u16(entry + 8, little_endian);
		found = true;
	}

	return orientation;
}

int image_source_orientation(const unsigned char *bytes, size_t length)
{
	if (!bytes && length)
		return 0;

	if (length >= 8 && !memcmp(bytes, "\x89PNG\r\n\x1a\n", 8)) {
		for (size_t offset = 8; length - offset >= 12;) {
			size_t chunk_length = image_exif_u32(bytes + offset, false);
			if (chunk_length > length - offset - 12)
				return 0;

			if (!memcmp(bytes + offset + 4, "eXIf", 4))
				return image_tiff_orientation(bytes + offset + 8, chunk_length);

			offset += chunk_length + 12;
		}

		return 1;
	}

	if (length < 2 || bytes[0] != 0xff || bytes[1] != 0xd8)
		return 1;

	size_t offset = 2;
	while (offset < length) {
		if (bytes[offset++] != 0xff)
			return 0;

		while (offset < length && bytes[offset] == 0xff)
			offset++;

		if (offset == length)
			return 0;

		unsigned int marker = bytes[offset++];
		if (marker == 0xda || marker == 0xd9)
			return 1;

		if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8))
			continue;

		if (length - offset < 2)
			return 0;

		size_t segment_length = image_exif_u16(bytes + offset, false);
		if (segment_length < 2 || segment_length > length - offset)
			return 0;

		if (marker == 0xe1 && segment_length >= 8 &&
		    !memcmp(bytes + offset + 2, "Exif\0\0", 6)) {
			int orientation = image_tiff_orientation(bytes + offset + 8,
							 segment_length - 8);
			if (orientation != 1)
				return orientation;
		}

		offset += segment_length;
	}

	return 1;
}

int image_source_sha256_validate(const char *hash)
{
	if (!hash || strlen(hash) != 64)
		return NB_ERR_INVAL;

	for (size_t index = 0; index < 64; index++) {
		if (!((hash[index] >= '0' && hash[index] <= '9') ||
		      (hash[index] >= 'a' && hash[index] <= 'f')))
			return NB_ERR_INVAL;
	}

	return NB_OK;
}

int image_input_snapshot_create(const char *source, const char *output_dir,
				struct image_input_snapshot *out)
{
	if (!source || !out || out->path[0])
		return NB_ERR_INVAL;

	nb_buf bytes NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf hash NB_CLEANUP(nb_buf_cleanup) = {0};
	struct image_input_snapshot snapshot NB_CLEANUP(image_input_snapshot_cleanup) = {0};
	int rc = nb_file_read_all(source, &bytes, MORPH_MEDIA_MAX_FILE_BYTES, NULL);
	int channels = 0;
	if (rc)
		return rc;

	if (!stbi_info_from_memory((const unsigned char *)bytes.ptr, (int)bytes.len,
		&snapshot.width, &snapshot.height, &channels))
		return NB_ERR_FORMAT;

	snapshot.channels = channels;
	snapshot.orientation = image_source_orientation((const unsigned char *)bytes.ptr, bytes.len);

	size_t pixel_bytes = 0;
	rc = image_pixel_bytes(snapshot.width, snapshot.height, 4, &pixel_bytes);
	if (rc)
		return rc;

	unsigned char digest[32];
	nb_sha256(bytes.ptr, bytes.len, digest);
	rc = nb_hex_encode(digest, sizeof(digest), false, &hash, NULL);
	if (!rc)
		rc = nb_str_copy_to(nb_buf_str(&hash), snapshot.sha256, sizeof(snapshot.sha256));

	const char *extension = image_format_extension(image_format_detect(
		(const unsigned char *)bytes.ptr, bytes.len));
	if (rc || !extension)
		return rc ? rc : NB_ERR_FORMAT;

	rc = media_output_write(output_dir, "edit_source", extension, bytes.ptr, bytes.len,
				snapshot.path, sizeof(snapshot.path));
	if (rc)
		return rc;

	*out = snapshot;
	memset(&snapshot, 0, sizeof(snapshot));
	return NB_OK;
}
