#ifndef MORPH_TEST_TIMING_H
#define MORPH_TEST_TIMING_H

#include <stdlib.h>
#include <string.h>

static inline int morph_test_timeout_scale(void)
{
	const char *scale = getenv("MORPH_TEST_TIMEOUT_SCALE");
	return scale && !strcmp(scale, "10") ? 10 : 1;
}

#endif
