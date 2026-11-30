#include "sapi/cli/adapters/clipboard/dib.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <stdint.h>
#include <stdlib.h>

static void cli_dib_pixels_cleanup(unsigned char **owner)
{
	free(*owner);
}

static uint32_t cli_dib_u32(const unsigned char *data)
{
	return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
	       ((uint32_t)data[3] << 24);
}

static uint16_t cli_dib_u16(const unsigned char *data)
{
	return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static unsigned int cli_dib_mask_shift(uint32_t mask)
{
	unsigned int shift = 0;
	while (mask && !(mask & 1u)) {
		mask >>= 1;
		shift++;
	}

	return shift;
}

static unsigned int cli_dib_mask_bits(uint32_t mask)
{
	unsigned int bits = 0;
	while (mask) {
		bits += (unsigned int)(mask & 1u);
		mask >>= 1;
	}

	return bits;
}

static int cli_dib_mask_valid(uint32_t mask)
{
	uint32_t shifted = mask >> cli_dib_mask_shift(mask);
	return !(shifted & (shifted + 1u));
}

static unsigned char cli_dib_channel(uint32_t pixel, uint32_t mask, unsigned int shift,
					   unsigned int bits)
{
	if (!mask || !bits)
		return 0;

	uint32_t value = (pixel & mask) >> shift;
	if (bits >= 8)
		return (unsigned char)(value >> (bits - 8));

	uint32_t limit = (1u << bits) - 1u;
	return (unsigned char)((value * 255u + limit / 2u) / limit);
}

int cli_clipboard_dib_decode(const unsigned char *data, size_t size,
			     unsigned char **out_pixels, int *out_width, int *out_height)
{
	if (!data || size < 40 || !out_pixels || *out_pixels || !out_width || !out_height)
		return NB_ERR_FORMAT;

	uint32_t header_size = cli_dib_u32(data);
	uint32_t width = cli_dib_u32(data + 4);
	int32_t height = (int32_t)cli_dib_u32(data + 8);
	uint16_t planes = cli_dib_u16(data + 12);
	uint16_t bit_count = cli_dib_u16(data + 14);
	uint32_t compression = cli_dib_u32(data + 16);
	uint32_t colors_used = cli_dib_u32(data + 32);
	uint32_t red_mask = 0, green_mask = 0, blue_mask = 0, alpha_mask = 0;

	if (header_size < 40 || (size_t)header_size > size)
		return NB_ERR_FORMAT;

	if (header_size != 40 && header_size != 52 && header_size != 56 &&
	    header_size != 108 && header_size != 124)
		return NB_ERR_UNSUPPORTED;

	if (header_size == 124 && cli_dib_u32(data + 116))
		return NB_ERR_UNSUPPORTED;

	if (!width || !height || planes != 1)
		return NB_ERR_FORMAT;

	if (bit_count != 24 && bit_count != 32)
		return NB_ERR_UNSUPPORTED;

	if ((compression != 0 && compression != 3) || (compression == 3 && bit_count != 32))
		return NB_ERR_UNSUPPORTED;

	int top_down = height < 0;
	uint32_t pixel_height = top_down ? (uint32_t)(-(int64_t)height) : (uint32_t)height;
	if (width > 100000u || pixel_height > 100000u)
		return NB_ERR_TOO_BIG;

	size_t offset = header_size;
	if (compression == 3) {
		if (header_size >= 52) {
			red_mask = cli_dib_u32(data + 40);
			green_mask = cli_dib_u32(data + 44);
			blue_mask = cli_dib_u32(data + 48);
			if (header_size >= 56)
				alpha_mask = cli_dib_u32(data + 52);
		} else {
			if (size < offset + 12)
				return NB_ERR_FORMAT;

			red_mask = cli_dib_u32(data + offset);
			green_mask = cli_dib_u32(data + offset + 4);
			blue_mask = cli_dib_u32(data + offset + 8);
			offset += 12;
		}
	} else if (bit_count == 32) {
		red_mask = 0x00ff0000u;
		green_mask = 0x0000ff00u;
		blue_mask = 0x000000ffu;
		alpha_mask = 0xff000000u;
	} else {
		red_mask = 0x00ff0000u;
		green_mask = 0x0000ff00u;
		blue_mask = 0x000000ffu;
	}

	if (!cli_dib_mask_valid(red_mask) || !cli_dib_mask_valid(green_mask) ||
	    !cli_dib_mask_valid(blue_mask) || !cli_dib_mask_valid(alpha_mask) ||
	    !red_mask || !green_mask || !blue_mask ||
	    (red_mask & green_mask) || (red_mask & blue_mask) ||
	    (green_mask & blue_mask) ||
	    (alpha_mask & (red_mask | green_mask | blue_mask)))
		return NB_ERR_FORMAT;

	if (colors_used > (size - offset) / 4u)
		return NB_ERR_FORMAT;

	offset += (size_t)colors_used * 4u;

	size_t stride = (((size_t)width * (size_t)bit_count) + 31u) / 32u * 4u;
	size_t pixel_bytes = stride * (size_t)pixel_height;
	if (!stride || pixel_bytes / stride != (size_t)pixel_height)
		return NB_ERR_TOO_BIG;

	if (offset > size || pixel_bytes > size - offset)
		return NB_ERR_FORMAT;

	size_t pixel_count = (size_t)width * (size_t)pixel_height;
	if (pixel_count / (size_t)width != (size_t)pixel_height ||
	    pixel_count > CLI_CLIPBOARD_IMAGE_MAX_BYTES / 4u)
		return NB_ERR_TOO_BIG;

	unsigned char *pixels NB_CLEANUP(cli_dib_pixels_cleanup) = malloc(pixel_count * 4u);
	if (!pixels)
		return NB_ERR_NOMEM;

	unsigned int red_shift = cli_dib_mask_shift(red_mask);
	unsigned int red_bits = cli_dib_mask_bits(red_mask);
	unsigned int green_shift = cli_dib_mask_shift(green_mask);
	unsigned int green_bits = cli_dib_mask_bits(green_mask);
	unsigned int blue_shift = cli_dib_mask_shift(blue_mask);
	unsigned int blue_bits = cli_dib_mask_bits(blue_mask);
	unsigned int alpha_shift = cli_dib_mask_shift(alpha_mask);
	unsigned int alpha_bits = cli_dib_mask_bits(alpha_mask);
	int has_alpha = 0;
	const unsigned char *source = data + offset;

	for (uint32_t y = 0; y < pixel_height; y++) {
		size_t source_row = top_down ? (size_t)y : (size_t)(pixel_height - 1u - y);
		const unsigned char *row = source + source_row * stride;
		for (uint32_t x = 0; x < width; x++) {
			uint32_t pixel;
			if (bit_count == 32)
				pixel = cli_dib_u32(row + (size_t)x * 4u);
			else
				pixel = (uint32_t)row[(size_t)x * 3u] |
					((uint32_t)row[(size_t)x * 3u + 1u] << 8) |
					((uint32_t)row[(size_t)x * 3u + 2u] << 16);

			size_t index = ((size_t)y * (size_t)width + (size_t)x) * 4u;
			unsigned char alpha = alpha_mask
				? cli_dib_channel(pixel, alpha_mask, alpha_shift, alpha_bits)
				: 255u;
			pixels[index] = cli_dib_channel(pixel, red_mask, red_shift, red_bits);
			pixels[index + 1] =
				cli_dib_channel(pixel, green_mask, green_shift, green_bits);
			pixels[index + 2] =
				cli_dib_channel(pixel, blue_mask, blue_shift, blue_bits);
			pixels[index + 3] = alpha;
			if (alpha)
				has_alpha = 1;
		}
	}

	/* Screenshot and legacy DIB producers often leave alpha at zero even
	 * though the pixels are opaque. Treat an all-zero alpha plane as opaque. */
	if (!has_alpha && compression == 0)
		for (size_t i = 0; i < pixel_count; i++)
			pixels[i * 4u + 3u] = 255u;

	*out_pixels = pixels;
	pixels = NULL;
	*out_width = (int)width;
	*out_height = (int)pixel_height;
	return 0;
}
