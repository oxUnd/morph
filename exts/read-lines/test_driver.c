#include "read_lines.h"
#include <nb/cleanup.h>
#include <dlfcn.h>

#include <stdio.h>
#include <string.h>

static void module_cleanup(void **module)
{
	if (*module)
		dlclose(*module);
}

int main(int argc, char **argv)
{
	char *result NB_CLEANUP(nb_charp_cleanup) = NULL;
	void *module NB_CLEANUP(module_cleanup) = NULL;
	ext_run_v2_fn run = ext_run_v2;

	if (argc != 2 && argc != 3)
		return 2;

	if (argc == 3) {
		module = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
		if (!module)
			return 4;

		void *symbol = dlsym(module, "ext_run_v2");
		memcpy(&run, &symbol, sizeof(run));
		if (!run || dlsym(module, "ext_run"))
			return 5;
	}

	const struct ext_context context = {
		.abi_version = EXT_CONTEXT_ABI_VERSION,
		.struct_size = sizeof(context),
	};
	int rc = run(&context, argv[1], &result);
	if (printf("%d\n%s\n", rc, result ? result : "null") < 0)
		return 3;
	return 0;
}
