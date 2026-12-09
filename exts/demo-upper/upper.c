#include <morph/ext.h>
#include "cJSON.h"
#include <nb/cleanup.h>
#include <stdlib.h>
#include <string.h>

int ext_run_v2(const struct ext_context *context, const char *args_json, char **result_json)
{
	if (!context || context->abi_version != EXT_CONTEXT_ABI_VERSION ||
	    context->struct_size < sizeof(*context) || !args_json || !result_json ||
	    (context->host && context->host->abi_version != EXT_CONTEXT_ABI_VERSION))
		return NB_ERR_INVAL;

	if (*result_json)
		return NB_ERR_EXISTS;

	if (EXT_HOST_HAS_CALLBACK(context->host, check_cancelled)) {
		int rc = context->host->check_cancelled(context->host_data);
		if (rc != NB_OK)
			return rc;
	}

	cJSON *input NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(args_json);
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(input, "text");
	if (!cJSON_IsObject(input) || !cJSON_IsString(value))
		return NB_ERR_INVAL;

	char *text NB_CLEANUP(nb_charp_cleanup) = strdup(value->valuestring);
	cJSON *output NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!text || !output)
		return NB_ERR_NOMEM;

	for (char *byte = text; *byte; byte++) {
		if (*byte >= 'a' && *byte <= 'z')
			*byte = (char)(*byte - 'a' + 'A');
	}

	if (!cJSON_AddStringToObject(output, "result", text))
		return NB_ERR_NOMEM;

	char *serialized NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(output);
	if (!serialized)
		return NB_ERR_NOMEM;

	*result_json = strdup(serialized);
	return *result_json ? NB_OK : NB_ERR_NOMEM;
}
