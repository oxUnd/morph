#include "models/model.h"
#include <stdio.h>

void model_report_usage(const struct model *model, const struct model_usage *usage)
{
	const struct model_usage_sink *sink = model ? model->request.usage_sink : NULL;
	if (model && model->request.budget_sink && model->request.budget_sink->callback && usage)
		model->request.budget_sink->callback(usage, model->request.budget_sink->user_data);

	if (sink && sink->callback && usage) {
		struct model_usage tagged = *usage;

		snprintf(tagged.phase, sizeof(tagged.phase), "%s",
			 usage->phase[0] ? usage->phase : "turn");
		sink->callback(&tagged, sink->user_data);
	}
}
