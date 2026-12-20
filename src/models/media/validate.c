#include "validate.h"
#include "media/image.h"
#include "stb_image.h"
#include <webp/decode.h>
#include <nb/err.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

static uint32_t read_little_endian(const unsigned char *data)
{
	return (uint32_t)data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 |
	       (uint32_t)data[3] << 24;
}

int media_validate_image(const unsigned char *bytes, size_t length, const char **extension,
			 int *width, int *height)
{
	if (length > MORPH_MEDIA_MAX_FILE_BYTES)
		return NB_ERR_TOO_BIG;

	enum image_format format = image_format_detect(bytes, length);
	const char *ext = image_format_extension(format);
	if (!ext || length < 12)
		return NB_ERR_FORMAT;

	/* Some decoders tolerate a truncated final chunk or missing JPEG EOI. */
	if ((format == MORPH_IMAGE_PNG &&
	     memcmp(bytes + length - 12, "\0\0\0\0IEND\xae\x42\x60\x82", 12)) ||
	    (format == MORPH_IMAGE_JPEG && memcmp(bytes + length - 2, "\xff\xd9", 2)) ||
	    (format == MORPH_IMAGE_GIF && bytes[length - 1] != 0x3b) ||
	    (format == MORPH_IMAGE_WEBP && read_little_endian(bytes + 4) != length - 8))
		return NB_ERR_FORMAT;

	int w, h, channels;
	size_t size;
	int valid = format == MORPH_IMAGE_WEBP
		? WebPGetInfo(bytes, length, &w, &h)
		: stbi_info_from_memory(bytes, (int)length, &w, &h, &channels);
	if (!valid)
		return NB_ERR_FORMAT;

	int rc = image_pixel_bytes(w, h, 4, &size);
	if (rc)
		return rc;

	if (format == MORPH_IMAGE_WEBP) {
		unsigned char *pixels = WebPDecodeRGBA(bytes, length, &w, &h);
		if (!pixels)
			return NB_ERR_FORMAT;

		WebPFree(pixels);
	} else {
		unsigned char *pixels = stbi_load_from_memory(bytes, (int)length, &w, &h,
							      &channels, 4);
		if (!pixels)
			return NB_ERR_FORMAT;

		stbi_image_free(pixels);
	}

	*extension = ext;
	*width = w;
	*height = h;
	return NB_OK;
}

static int read_header(int fd, size_t offset, unsigned char *buffer, size_t length)
{
	while (length) {
		ssize_t n = pread(fd, buffer, length, (off_t)offset);
		if (n < 0) {
			if (errno == EINTR)
				continue;

			return nb_status_from_errno(errno, NULL);
		}

		if (!n)
			return NB_ERR_FORMAT;

		offset += (size_t)n;
		buffer += n;
		length -= (size_t)n;
	}

	return NB_OK;
}

/* Validate top-level ISO BMFF box boundaries without buffering movie data. */
static int validate_movie(int fd, size_t length)
{
	bool type = false, media = false, movie = false;
	size_t offset = 0;
	for (unsigned boxes = 0; offset < length && boxes < 65536; boxes++) {
		unsigned char header[16];
		int rc = read_header(fd, offset, header, 8);
		if (rc)
			return rc;

		uint64_t size = 0;
		for (int i = 0; i < 4; i++)
			size = size << 8 | header[i];

		size_t prefix = 8;
		if (size == 1) {
			rc = read_header(fd, offset + 8, header + 8, 8);
			if (rc)
				return rc;

			prefix = 16;
			size = 0;
			for (int i = 8; i < 16; i++)
				size = size << 8 | header[i];
		} else if (!size) {
			size = length - offset;
		}

		if (size < prefix || size > length - offset)
			return NB_ERR_FORMAT;

		if (!memcmp(header + 4, "ftyp", 4) && size >= prefix + 8)
			type = true;
		else if (!memcmp(header + 4, "moov", 4) && size > prefix)
			movie = true;
		else if (!memcmp(header + 4, "mdat", 4) && size > prefix)
			media = true;

		offset += (size_t)size;
	}

	return offset == length && type && media && movie ? NB_OK : NB_ERR_FORMAT;
}

/* Container checks only. Raw PCM has no signature, reject text error bodies. */
int media_validate_stream(int fd, size_t length, const char *extension)
{
	if (!strcmp(extension, "mp4"))
		return validate_movie(fd, length);

	unsigned char header[64] = {0};
	size_t count = length < sizeof(header) ? length : sizeof(header);
	int rc = read_header(fd, 0, header, count);
	if (rc)
		return rc;

	if (!strcmp(extension, "wav"))
		return length > 44 && !memcmp(header, "RIFF", 4) &&
		       read_little_endian(header + 4) == length - 8 &&
		       !memcmp(header + 8, "WAVE", 4) ? NB_OK : NB_ERR_FORMAT;

	if (!strcmp(extension, "ogg"))
		return count >= 36 && !memcmp(header, "OggS\0", 5) &&
		       header[26] && count >= 35U + header[26] &&
		       !memcmp(header + 27 + header[26], "OpusHead", 8)
			       ? NB_OK : NB_ERR_FORMAT;

	if (!strcmp(extension, "mp3")) {
		size_t offset = 0;
		if (count >= 10 && !memcmp(header, "ID3", 3)) {
			for (int i = 6; i < 10; i++) {
				if (header[i] & 0x80)
					return NB_ERR_FORMAT;

				offset = offset << 7 | header[i];
			}

			offset += 10;
			rc = read_header(fd, offset, header, 4);
			if (rc)
				return rc;
		}

		return length > offset + 4 && header[0] == 0xff && (header[1] & 0xe6) == 0xe2
			       ? NB_OK : NB_ERR_FORMAT;
	}

	if (!strcmp(extension, "pcm") && length && !(length % 2)) {
		size_t i = 0;
		while (i < count && strchr(" \r\n\t", header[i]) && header[i])
			i++;

		if (i < count && (!header[i] || !strchr("<[{", header[i])))
			return NB_OK;
	}

	return NB_ERR_FORMAT;
}
