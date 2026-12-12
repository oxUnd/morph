#ifndef MORPH_CANVAS_LAYOUT_H
#define MORPH_CANVAS_LAYOUT_H
#include "cJSON.h"

/* Compute positions only; the caller owns revision checking and atomic commit. */
int canvas_layout_compute(const cJSON *document, const cJSON *options, cJSON **result);
#endif
