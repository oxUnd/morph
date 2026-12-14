"""VDA's resize operations using PyTorch, without a second copy of FFmpeg."""

import numpy as np
import torch
from torch.nn.functional import interpolate


INTER_CUBIC = "bicubic"
INTER_AREA = "area"
INTER_NEAREST = "nearest"


def resize(image, size, interpolation):
    if image.shape[:2] == size[::-1]:
        return image
    data = torch.from_numpy(np.ascontiguousarray(image)).float()
    data = data.unsqueeze(0) if data.ndim == 2 else data.permute(2, 0, 1)
    resized = interpolate(data.unsqueeze(0), size=size[::-1], mode=interpolation)[0]
    result = resized[0] if image.ndim == 2 else resized.permute(1, 2, 0)
    return result.numpy().astype(image.dtype, copy=False)
