#ifndef MORPH_CLI_ADAPTERS_MEDIA_RENDERER_H
#define MORPH_CLI_ADAPTERS_MEDIA_RENDERER_H

struct cli_application;
struct nt_media_asset;

int cli_renderer_play(struct cli_application *ctx, const char *path);
void cli_renderer_media(const char *type, const char *path, void *user);
int cli_renderer_media_asset_create_copy(const char *type, const char *path,
	struct nt_media_asset **out);

#endif
