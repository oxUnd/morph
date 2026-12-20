#ifndef MORPH_MODELS_ADAPTER_REGISTRY_H
#define MORPH_MODELS_ADAPTER_REGISTRY_H

struct model;

const struct image_provider_ops *image_provider_resolve(const struct model *model);
const struct video_provider_ops *video_provider_resolve(const struct model *model);
const struct audio_provider_ops *audio_provider_resolve(const struct model *model);

#endif
