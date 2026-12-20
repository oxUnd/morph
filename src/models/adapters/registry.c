#include "registry.h"
#include "models/model.h"
#include "models/image_gen.h"
#include "models/image_provider.h"
#include "models/video_gen.h"
#include "models/video_provider.h"
#include "models/audio_gen.h"
#include "models/audio_provider.h"
#include <string.h>

/* Explicit adapter names take precedence. Only an absent adapter may
 * inherit a default from the provider. */
static bool matches(const char *provider, const char *adapter, const char *name,
		    const char *fallback)
{
	if (adapter && *adapter)
		return !strcmp(adapter, name);

	return provider && (!strcmp(provider, fallback) || !strcmp(provider, name));
}

static const struct image_provider_ops *image_find(const char *provider, const char *adapter)
{
	const struct image_provider_ops *openai = image_openai_provider_borrow();
	const struct image_provider_ops *volcengine = image_volcengine_provider_borrow();
	if (matches(provider, adapter, openai->name, "openai"))
		return openai;

	return matches(provider, adapter, volcengine->name, "volcengine") ? volcengine : NULL;
}

int image_gen_adapter_supported(const char *provider, const char *adapter)
{
	return image_find(provider, adapter) != NULL;
}

const struct image_provider_ops *image_provider_resolve(const struct model *model)
{
	return model ? image_find(model->provider, model->adapter) : NULL;
}

const char *image_gen_adapter_name(const struct model *model)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);
	return ops ? ops->name : NULL;
}

static const struct video_provider_ops *video_find(const char *provider, const char *adapter)
{
	const struct video_provider_ops *ops = video_volcengine_provider_borrow();
	return matches(provider, adapter, ops->name, "volcengine") ? ops : NULL;
}

int video_gen_adapter_supported(const char *provider, const char *adapter)
{
	return video_find(provider, adapter) != NULL;
}

const struct video_provider_ops *video_provider_resolve(const struct model *model)
{
	return model ? video_find(model->provider, model->adapter) : NULL;
}

const char *video_gen_adapter_name(const struct model *model)
{
	const struct video_provider_ops *ops = video_provider_resolve(model);
	return ops ? ops->name : NULL;
}

static const struct audio_provider_ops *audio_find(const char *provider, const char *adapter)
{
	const struct audio_provider_ops *ops = audio_volcengine_provider_borrow();
	return matches(provider, adapter, ops->name, "volcengine") ? ops : NULL;
}

int audio_gen_adapter_supported(const char *provider, const char *adapter)
{
	return audio_find(provider, adapter) != NULL;
}

const struct audio_provider_ops *audio_provider_resolve(const struct model *model)
{
	return model ? audio_find(model->provider, model->adapter) : NULL;
}

const char *audio_gen_adapter_name(const struct model *model)
{
	const struct audio_provider_ops *ops = audio_provider_resolve(model);
	return ops ? ops->name : NULL;
}
