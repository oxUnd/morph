#include "sapi/cli/adapters/clipboard/clipboard.h"
#include <nb/time.h>
#include <string.h>
#include <stdlib.h>
#include <nb/cleanup.h>
#include <nb/err.h>
#include "runtime/runtime.h"
#include "sapi/cli/application.h"
#include "config/config.h"
#include "stb_image.h"
#include "stb_image_write.h"
#include "sapi/cli/adapters/clipboard/dib.h"
#include <nb/process.h>
#include "sapi/cli/application_internal.h"
#include <nb/random.h>
#include <nb/encoding.h>
#include <nb/utf8.h>
#include "sapi/cli/presentation/feed.h"
#include "terminal/text.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#include <stdint.h>
#include <windows.h>
#include <io.h>
#endif

#define CLI_CLIPBOARD_ID_SIZE 64
#define CLI_CLIPBOARD_COPY_TIMEOUT_MS 5000
#define CLI_CLIPBOARD_OSC52_MAX_BYTES 100000
#define CLI_CLIPBOARD_TEXT_MAX_BYTES (1024u * 1024u)

static int cli_clipboard_accept_text(nb_buf *output, nb_buf *text)
{
	if (memchr(output->ptr, '\0', output->len) ||
	    nb_utf8_validate(nb_buf_str(output), NULL) != NB_UTF8_OK)
		return NB_ERR_FORMAT;

	char *safe NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		output->ptr, output->len, MORPH_TERMINAL_TEXT_MULTILINE, NULL);
	if (!safe)
		return NB_ERR_NOMEM;

	nb_buf_clear(output);
	if (!nb_buf_append_cstr(output, safe))
		return NB_ERR_NOMEM;

	if (!output->len)
		return NB_ERR_NO_DATA;

	nb_buf_move(text, output);
	return 0;
}

#if !defined(_WIN32) && !defined(__CYGWIN__)

static int cli_clipboard_read_backend(const char *const argv[], nb_buf *text, int64_t deadline)
{
	nb_process_options options = {
		.argv = argv,
		.search_path = true,
		.close_fds = true,
		.new_group = true,
		.stdin_mode = NB_PROCESS_NULL,
		.stdout_mode = NB_PROCESS_PIPE,
		.stderr_mode = NB_PROCESS_NULL,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (rc)
		return rc;

	int64_t remaining = deadline - nb_time_monotonic_ms();
	bool truncated = false;
	nb_process_exchange_options exchange = {
		.timeout_ms = remaining > 0 ? (int)remaining : 1,
		.max_output = CLI_CLIPBOARD_TEXT_MAX_BYTES,
		.stdout_truncated = &truncated,
	};
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf errors NB_CLEANUP(nb_buf_cleanup) = {0};
	int code = 0;
	rc = nb_process_exchange(child, NULL, 0, &exchange, &output, &errors, &code, NULL);
	if (rc)
		return rc;

	if (code)
		return code == 127 ? NB_ERR_NOT_FOUND : NB_ERR_IO;

	if (truncated)
		return NB_ERR_TOO_BIG;

	if (!output.len)
		return NB_ERR_NO_DATA;

	return cli_clipboard_accept_text(&output, text);
}

#endif

#if defined(_WIN32) || defined(__CYGWIN__)

static int cli_clipboard_windows_open(HWND owner, int64_t deadline)
{
	for (;;) {
		if (OpenClipboard(owner))
			return 0;

		if (nb_time_monotonic_ms() >= deadline)
			return NB_ERR_TIMEOUT;

		Sleep(10);
	}
}

static int cli_clipboard_read_windows_text(nb_buf *text, int64_t deadline)
{
	int rc = cli_clipboard_windows_open(NULL, deadline);
	if (rc)
		return rc;

	HANDLE handle = GetClipboardData(CF_UNICODETEXT);
	if (!handle) {
		CloseClipboard();
		return NB_ERR_NO_DATA;
	}

	const wchar_t *wide = (const wchar_t *)GlobalLock(handle);
	if (!wide) {
		CloseClipboard();
		return NB_ERR_IO;
	}

	size_t capacity = (size_t)GlobalSize(handle) / sizeof(*wide);
	size_t length = 0;
	while (length < capacity && length <= CLI_CLIPBOARD_TEXT_MAX_BYTES && wide[length])
		length++;

	if (length == capacity || length > CLI_CLIPBOARD_TEXT_MAX_BYTES) {
		GlobalUnlock(handle);
		CloseClipboard();
		return length == capacity ? NB_ERR_FORMAT : NB_ERR_TOO_BIG;
	}

	int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide,
				       (int)length, NULL, 0, NULL, NULL);
	if (bytes <= 0) {
		GlobalUnlock(handle);
		CloseClipboard();
		return length ? NB_ERR_FORMAT : NB_ERR_NO_DATA;
	}

	if ((size_t)bytes > CLI_CLIPBOARD_TEXT_MAX_BYTES) {
		GlobalUnlock(handle);
		CloseClipboard();
		return NB_ERR_TOO_BIG;
	}

	char *utf8 NB_CLEANUP(nb_charp_cleanup) = malloc((size_t)bytes);
	if (!utf8) {
		GlobalUnlock(handle);
		CloseClipboard();
		return NB_ERR_NOMEM;
	}

	int converted = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide,
					  (int)length, utf8, bytes, NULL, NULL);
	GlobalUnlock(handle);
	CloseClipboard();
	if (converted <= 0)
		return NB_ERR_FORMAT;

	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_append(&output, utf8, (size_t)converted))
		return NB_ERR_NOMEM;

	return cli_clipboard_accept_text(&output, text);
}

static void cli_clipboard_window_cleanup(HWND *owner)
{
	if (*owner)
		DestroyWindow(*owner);
}

static void cli_clipboard_global_cleanup(HGLOBAL *owner)
{
	if (*owner)
		GlobalFree(*owner);
}

static int cli_clipboard_native_windows_text(const char *text, int64_t deadline)
{
	int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
	if (length <= 0)
		return NB_ERR_FORMAT;

	HGLOBAL memory NB_CLEANUP(cli_clipboard_global_cleanup) =
		GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)length * sizeof(wchar_t));
	if (!memory)
		return NB_ERR_NOMEM;

	wchar_t *wide = (wchar_t *)GlobalLock(memory);
	if (!wide)
		return NB_ERR_NOMEM;

	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, length) <= 0) {
		GlobalUnlock(memory);
		return NB_ERR_FORMAT;
	}

	GlobalUnlock(memory);
	HWND owner NB_CLEANUP(cli_clipboard_window_cleanup) = CreateWindowExW(
		0, L"STATIC", L"Morph clipboard", 0, 0, 0, 0, 0,
		HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
	if (!owner)
		return NB_ERR_OS;

	int rc = cli_clipboard_windows_open(owner, deadline);
	if (rc)
		return rc;

	if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory)) {
		CloseClipboard();
		return NB_ERR_IO;
	}

	memory = NULL;
	CloseClipboard();
	return 0;
}

static void cli_clipboard_pixels_cleanup(unsigned char **owner)
{
	free(*owner);
}

static void cli_clipboard_file_cleanup(FILE **owner)
{
	if (*owner)
		fclose(*owner);
}

static int cli_clipboard_write_file(const char *path, const void *data, size_t size)
{
	FILE *file NB_CLEANUP(cli_clipboard_file_cleanup) = fopen(path, "wb");
	if (!file)
		return nb_status_from_errno(errno, NULL);

	size_t written = fwrite(data, 1, size, file);
	int close_rc = fclose(file);
	file = NULL;
	if (written != size || close_rc != 0)
		return NB_ERR_IO;

	return 0;
}

/* CF_BITMAP is a GDI handle rather than a serialized DIB. Chromium and .NET
 * clipboard producers commonly publish only this format for copied images. */
static void cli_clipboard_dc_cleanup(HDC *owner)
{
	if (*owner)
		ReleaseDC(NULL, *owner);
}

static int cli_clipboard_save_windows_bitmap(const char *png_path)
{
	HBITMAP bitmap = (HBITMAP)GetClipboardData(CF_BITMAP);
	if (!bitmap)
		return NB_ERR_NO_DATA;

	BITMAP info = {0};
	if (!GetObject(bitmap, (int)sizeof(info), &info) || info.bmWidth <= 0 || info.bmHeight <= 0)
		return NB_ERR_FORMAT;

	int width = (int)info.bmWidth;
	int height = (int)info.bmHeight;
	if ((size_t)width > CLI_CLIPBOARD_IMAGE_MAX_BYTES / 4u / (size_t)height)
		return NB_ERR_TOO_BIG;

	BITMAPINFOHEADER header = {0};
	header.biSize = (DWORD)sizeof(header);
	header.biWidth = width;
	header.biHeight = -height;
	header.biPlanes = 1;
	header.biBitCount = 32;
	header.biCompression = BI_RGB;

	size_t pixel_count = (size_t)width * (size_t)height;
	unsigned char *pixels NB_CLEANUP(cli_clipboard_pixels_cleanup) = malloc(pixel_count * 4u);
	if (!pixels)
		return NB_ERR_NOMEM;

	HDC dc NB_CLEANUP(cli_clipboard_dc_cleanup) = GetDC(NULL);
	if (!dc)
		return NB_ERR_OS;

	int lines = GetDIBits(dc, bitmap, 0, (UINT)height, pixels, (BITMAPINFO *)&header,
			      DIB_RGB_COLORS);
	if (lines != height)
		return NB_ERR_IO;

	/* CF_BITMAP carries no alpha plane; GDI leaves the fourth byte zero. */
	for (size_t i = 0; i < pixel_count; i++) {
		unsigned char blue = pixels[i * 4u];
		pixels[i * 4u] = pixels[i * 4u + 2u];
		pixels[i * 4u + 2u] = blue;
		pixels[i * 4u + 3u] = 255u;
	}

	int ok = stbi_write_png(png_path, width, height, 4, pixels, width * 4);
	return ok ? 0 : NB_ERR_IO;
}

static int cli_clipboard_save_windows_image(const char *png_path, int64_t deadline)
{
	int rc = cli_clipboard_windows_open(NULL, deadline);
	if (rc)
		return rc;

	UINT png_format = RegisterClipboardFormatA("PNG");
	if (png_format && IsClipboardFormatAvailable(png_format)) {
		HANDLE handle = GetClipboardData(png_format);
		if (handle) {
			SIZE_T bytes = GlobalSize(handle);
			const void *data = GlobalLock(handle);
			if (data && bytes && bytes <= CLI_CLIPBOARD_IMAGE_MAX_BYTES) {
				rc = cli_clipboard_write_file(png_path, data, (size_t)bytes);
				GlobalUnlock(handle);
				CloseClipboard();
				return rc;
			}

			if (data)
				GlobalUnlock(handle);
		}
	}

	HANDLE handle = GetClipboardData(CF_DIBV5);
	if (!handle)
		handle = GetClipboardData(CF_DIB);

	if (!handle) {
		rc = cli_clipboard_save_windows_bitmap(png_path);
		CloseClipboard();
		return rc;
	}

	SIZE_T bytes = GlobalSize(handle);
	const unsigned char *data = (const unsigned char *)GlobalLock(handle);
	if (!data || !bytes) {
		if (data)
			GlobalUnlock(handle);

		CloseClipboard();
		return NB_ERR_FORMAT;
	}

	unsigned char *pixels NB_CLEANUP(cli_clipboard_pixels_cleanup) = NULL;
	int width = 0;
	int height = 0;
	rc = cli_clipboard_dib_decode(data, (size_t)bytes, &pixels, &width, &height);
	GlobalUnlock(handle);
	if (rc) {
		int fallback = cli_clipboard_save_windows_bitmap(png_path);
		CloseClipboard();
		return fallback == NB_ERR_NO_DATA ? rc : fallback;
	}

	CloseClipboard();
	if (!stbi_write_png(png_path, width, height, 4, pixels, width * 4))
		return NB_ERR_IO;

	return 0;
}

#endif

int cli_clipboard_read_text(nb_buf *text)
{
	if (!text)
		return NB_ERR_INVAL;

	int64_t deadline = nb_time_monotonic_ms() + CLI_CLIPBOARD_COPY_TIMEOUT_MS;
#if defined(_WIN32) || defined(__CYGWIN__)
	return cli_clipboard_read_windows_text(text, deadline);
#elif defined(__APPLE__)
	const char *argv[] = {"pbpaste", "-Prefer", "txt", NULL};

	return cli_clipboard_read_backend(argv, text, deadline);
#else
	const char *wl_paste[] = {"wl-paste", "--no-newline", "--type", "text", NULL};
	const char *xclip[] = {"xclip", "-selection", "clipboard", "-t", "UTF8_STRING", "-o", NULL};
	const char *xsel[] = {"xsel", "--clipboard", "--output", NULL};
	const char *const *backends[] = {wl_paste, xclip, xsel};
	int rc = NB_ERR_NOT_FOUND;

	for (size_t i = 0; i < sizeof(backends) / sizeof(backends[0]); i++) {
		rc = cli_clipboard_read_backend(backends[i], text, deadline);
		if (!rc || rc == NB_ERR_TOO_BIG || rc == NB_ERR_FORMAT ||
		    nb_time_monotonic_ms() >= deadline)
			break;
	}

	return rc;
#endif
}

#if !defined(_WIN32) && !defined(__CYGWIN__)

static int cli_clipboard_write_text(const char *const argv[], const char *text, int64_t deadline)
{
	nb_process_options options = {
		.argv = argv,
		.search_path = true,
		.close_fds = true,
		.new_group = true,
		.stdout_mode = NB_PROCESS_NULL,
		.stderr_mode = NB_PROCESS_NULL,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (rc != NB_OK)
		return rc;

	int64_t remaining = deadline - nb_time_monotonic_ms();
	nb_process_exchange_options exchange = {
		.timeout_ms = remaining > 0 ? (int)remaining : 1,
		.max_output = 0,
	};
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf errors NB_CLEANUP(nb_buf_cleanup) = {0};
	int code = 0;
	rc = nb_process_exchange(child, text, strlen(text), &exchange, &output, &errors, &code,
				 NULL);
	if (rc == NB_OK && code != 0)
		return code == 127 ? NB_ERR_NOT_FOUND : NB_ERR_IO;

	return rc;
}

#endif

static int cli_clipboard_native_text(const char *text)
{
	int64_t deadline = nb_time_monotonic_ms() + CLI_CLIPBOARD_COPY_TIMEOUT_MS;
#if defined(_WIN32) || defined(__CYGWIN__)
	return cli_clipboard_native_windows_text(text, deadline);
#elif defined(__APPLE__)
	const char *argv[] = {"pbcopy", NULL};

	return cli_clipboard_write_text(argv, text, deadline);
#else
	const char *wl_copy[] = {"wl-copy", "--type", "text/plain;charset=utf-8", NULL};
	const char *xclip[] = {"xclip", "-selection", "clipboard", "-t", "UTF8_STRING", "-i", NULL};
	const char *xsel[] = {"xsel", "--clipboard", "--input", NULL};
	const char *const *backends[] = {wl_copy, xclip, xsel};
	int rc = NB_ERR_NOT_FOUND;

	for (size_t i = 0; i < sizeof(backends) / sizeof(backends[0]); i++) {
		rc = cli_clipboard_write_text(backends[i], text, deadline);
		if (!rc || nb_time_monotonic_ms() >= deadline)
			break;
	}

	return rc;
#endif
}

static int cli_clipboard_environment(const char *name)
{
	const char *value = getenv(name);

	return value && value[0];
}

static int cli_clipboard_terminal_text(struct cli_application *ctx, const char *text)
{
	nb_buf sequence NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf encoded_bytes NB_CLEANUP(nb_buf_destroy) = {0};
	const char *encoded;
	int tmux = cli_clipboard_environment("TMUX");
	int rc;

	if (!ctx || ctx->presentation_mode != CLI_PRESENT_INTERACTIVE || !isatty(STDOUT_FILENO))
		return NB_ERR_UNSUPPORTED;

	if (strlen(text) > CLI_CLIPBOARD_OSC52_MAX_BYTES)
		return NB_ERR_TOO_BIG;

	if (nb_base64_encode((const unsigned char *)text, strlen(text), NB_B64_STD, true,
			     &encoded_bytes, NULL) != NB_OK)
		return NB_ERR_NOMEM;

	encoded = nb_buf_cstr(&encoded_bytes);
	rc = (nb_buf_init(&sequence),
	      nb_buf_reserve(&sequence, strlen(encoded) + 32) ? 0 : NB_ERR_NOMEM);
	if (!rc) {
		rc = (nb_buf_printf(&sequence,
				    tmux ? "\033Ptmux;\033\033]52;c;%s\007\033\\"
					 : "\033]52;c;%s\007",
				    encoded)
			      ? 0
			      : NB_ERR_NOMEM);
		if (!rc) {
			cli_feed_history_begin(ctx);
			if (fwrite(sequence.ptr, 1, sequence.len, stdout) != sequence.len ||
			    fflush(stdout) != 0)
				rc = errno ? nb_status_from_errno(errno, NULL) : NB_ERR_IO;
		}

		nb_buf_cleanup(&sequence);
	}

	return rc;
}

int cli_clipboard_copy_text(struct cli_application *ctx, const char *text)
{
	if (!ctx || !text)
		return NB_ERR_INVAL;

	if (!text[0])
		return NB_ERR_NO_DATA;

	int native = cli_clipboard_native_text(text);
	int terminal = NB_ERR_UNSUPPORTED;

	/* Forward for remote clients even when the host clipboard succeeds. */
	if (native || cli_clipboard_environment("TMUX") ||
	    cli_clipboard_environment("SSH_CONNECTION") || cli_clipboard_environment("SSH_TTY") ||
	    cli_clipboard_environment("SSH_CLIENT"))
		terminal = cli_clipboard_terminal_text(ctx, text);

	if (!native)
		return CLI_CLIPBOARD_COPIED;

	if (!terminal)
		return CLI_CLIPBOARD_REQUESTED;

	return terminal == NB_ERR_UNSUPPORTED ? native : terminal;
}

#if !defined(_WIN32) && !defined(__CYGWIN__)

static int cli_clipboard_run(const char *const argv[], const char *stdout_path)
{
	if (!argv || !argv[0])
		return NB_ERR_INVAL;

	int output_fd = -1;
	if (stdout_path) {
		output_fd = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (output_fd < 0)
			return nb_status_from_errno(errno, NULL);
	}

	nb_process_options options = {
		.argv = argv,
		.search_path = true,
		.close_fds = true,
		.stdin_mode = NB_PROCESS_NULL,
		.stdout_mode = stdout_path ? NB_PROCESS_FD : NB_PROCESS_NULL,
		.stdout_fd = output_fd,
		.stderr_mode = NB_PROCESS_NULL,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (output_fd >= 0)
		close(output_fd);

	if (rc != NB_OK)
		return rc;

	int code = 0;
	rc = nb_process_wait(child, -1, &code, NULL, NULL);
	return rc != NB_OK ? rc : code == 0 ? NB_OK : NB_ERR_NOT_FOUND;
}

#endif

static int cli_clipboard_output_path(struct cli_application *ctx, char **out_path)
{
	nb_buf image_id_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int image_id_status = NB_OK;
	nb_buf filename_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf image_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	const struct config *config;
	char id[CLI_CLIPBOARD_ID_SIZE];
	char *filename;
	char *path;
	int rc;

	if (!ctx || !ctx->runtime || !out_path)
		return NB_ERR_INVAL;

	*out_path = NULL;
	config = runtime_config_borrow(ctx->runtime);
	if (!config || !config->general.output_dir[0])
		return MORPH_ERR_NOT_CONFIGURED;

	rc = nb_file_mkdir(config->general.output_dir, true, NULL);
	if (rc != 0)
		return rc;

	rc = ((image_id_status = ((16) == 0 || (16) > 16 ? NB_ERR_INVAL
				  : !(nb_buf_clear(&image_id_buffer),
				      nb_buf_append_cstr(&image_id_buffer, "clipboard_"))
					  ? NB_ERR_NOMEM
					  : nb_random_hex(&image_id_buffer, 16, NULL))) != NB_OK
		      ? image_id_status
	      : (image_id_status = nb_str_copy_to(nb_buf_str(&image_id_buffer), id, sizeof(id))) ==
			      NB_ERR_RANGE
		      ? NB_ERR_NO_SPACE
		      : image_id_status);
	if (rc != 0)
		return rc;

	filename =
		(nb_buf_clear(&filename_buffer), nb_buf_printf(&filename_buffer, "%s%s", id, ".png")
							 ? strdup(nb_buf_cstr(&filename_buffer))
							 : NULL);
	if (!filename)
		return NB_ERR_NOMEM;

	path = (nb_path_concat(&image_path_buffer, config->general.output_dir, filename) == NB_OK
			? strdup(nb_buf_cstr(&image_path_buffer))
			: NULL);
	free(filename);
	if (!path)
		return NB_ERR_NOMEM;

	*out_path = path;
	return 0;
}

#if defined(_WIN32) || defined(__CYGWIN__)

static int cli_clipboard_save_platform_image(const char *png_path)
{
	int64_t deadline = nb_time_monotonic_ms() + CLI_CLIPBOARD_COPY_TIMEOUT_MS;

	return cli_clipboard_save_windows_image(png_path, deadline);
}

#elif defined(__APPLE__)

static int cli_clipboard_save_platform_image(const char *png_path)
{
	nb_buf tiff_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	static const char script[] = "on run argv\n"
				     "set outFile to open for access POSIX file (item 1 of argv) "
				     "with write permission\n"
				     "try\n"
				     "set eof outFile to 0\n"
				     "write (the clipboard as «class TIFF») to outFile\n"
				     "close access outFile\n"
				     "on error messageText number errorNumber\n"
				     "try\nclose access outFile\nend try\n"
				     "error messageText number errorNumber\n"
				     "end try\n"
				     "end run";
	char *tiff_path;
	const char *osascript_argv[5];
	const char *sips_argv[8];
	int rc;

	tiff_path = (nb_buf_clear(&tiff_path_buffer),
		     nb_buf_printf(&tiff_path_buffer, "%s%s", png_path, ".tiff")
			     ? strdup(nb_buf_cstr(&tiff_path_buffer))
			     : NULL);
	if (!tiff_path)
		return NB_ERR_NOMEM;

	osascript_argv[0] = "osascript";
	osascript_argv[1] = "-e";
	osascript_argv[2] = script;
	osascript_argv[3] = tiff_path;
	osascript_argv[4] = NULL;
	rc = cli_clipboard_run(osascript_argv, NULL);
	if (rc == 0) {
		sips_argv[0] = "sips";
		sips_argv[1] = "-s";
		sips_argv[2] = "format";
		sips_argv[3] = "png";
		sips_argv[4] = tiff_path;
		sips_argv[5] = "--out";
		sips_argv[6] = png_path;
		sips_argv[7] = NULL;
		rc = cli_clipboard_run(sips_argv, "/dev/null");
	}

	(void)unlink(tiff_path);
	free(tiff_path);
	if (rc != 0)
		return rc;

	return 0;
}

#else

static int cli_clipboard_save_platform_image(const char *png_path)
{
	const char *wl_paste_argv[] = {"wl-paste", "--no-newline", "--type", "image/png", NULL};
	const char *xclip_argv[] = {"xclip",	 "-selection", "clipboard", "-t",
				    "image/png", "-o",	       NULL};
	int rc;

	rc = cli_clipboard_run(wl_paste_argv, png_path);
	if (rc != 0)
		rc = cli_clipboard_run(xclip_argv, png_path);

	if (rc != 0)
		return rc;

	return 0;
}

#endif

int cli_clipboard_save_image(struct cli_application *ctx, char **out_path)
{
	char *path;
	int width;
	int height;
	int channels;
	int rc;

	if (!out_path)
		return NB_ERR_INVAL;

	if (*out_path)
		return NB_ERR_EXISTS;

	rc = cli_clipboard_output_path(ctx, &path);
	if (rc != 0)
		return rc;

	rc = cli_clipboard_save_platform_image(path);
	if (rc != 0 || !stbi_info(path, &width, &height, &channels)) {
		(void)unlink(path);
		free(path);
		return rc != 0 ? rc : NB_ERR_FORMAT;
	}

	*out_path = path;
	return 0;
}
