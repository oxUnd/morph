#include "canvas/layout.h"
#include "layout_sources.h"
#include <nb/cleanup.h>
#include <nb/time.h>
#include <nb/thread.h>
#include <quickjs.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct canvas_layout_vm {
	JSRuntime *runtime;
	JSContext *context;
	JSValue document;
	JSValue options;
	JSValue function;
	JSValue engine;
	JSValue global;
	JSValue result;
	const char *json;
	int64_t deadline;
};

static void canvas_layout_vm_cleanup(struct canvas_layout_vm *vm)
{
	if (vm->context) {
		JS_FreeCString(vm->context, vm->json);
		JS_FreeValue(vm->context, vm->result);
		JS_FreeValue(vm->context, vm->engine);
		JS_FreeValue(vm->context, vm->function);
		JS_FreeValue(vm->context, vm->global);
		JS_FreeValue(vm->context, vm->options);
		JS_FreeValue(vm->context, vm->document);
		JS_FreeContext(vm->context);
	}

	if (vm->runtime)
		JS_FreeRuntime(vm->runtime);
}

static int canvas_layout_interrupted(JSRuntime *runtime, void *opaque)
{
	struct canvas_layout_vm *vm = opaque;
	return !runtime || nb_time_remaining_ns(vm->deadline) == 0;
}

static int canvas_layout_evaluate(struct canvas_layout_vm *vm, const unsigned char *source,
				  size_t length)
{
	JSValue value = JS_Eval(vm->context, (const char *)source, length, "canvas-layout.js",
				JS_EVAL_TYPE_GLOBAL);
	bool failed = JS_IsException(value);
	JS_FreeValue(vm->context, value);
	return failed ? NB_ERR_INVAL : NB_OK;
}

static int canvas_layout_evaluate_document(const cJSON *document, const cJSON *options,
					   cJSON **result)
{
	if (!document || !options || !result || *result)
		return NB_ERR_INVAL;

	char *input NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(document);
	char *settings NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(options);
	struct canvas_layout_vm vm NB_CLEANUP(canvas_layout_vm_cleanup) = {0};
	if (!input || !settings)
		return NB_ERR_NOMEM;

	vm.runtime = JS_NewRuntime();
	if (!vm.runtime)
		return NB_ERR_NOMEM;

	vm.deadline = nb_time_deadline_after_ns(INT64_C(5000000000));
	JS_SetMemoryLimit(vm.runtime, 128U * 1024U * 1024U);
	JS_SetMaxStackSize(vm.runtime, 24U * 1024U * 1024U);
	JS_SetInterruptHandler(vm.runtime, canvas_layout_interrupted, &vm);
	vm.context = JS_NewContext(vm.runtime);
	if (!vm.context)
		return NB_ERR_NOMEM;

	int rc =
		canvas_layout_evaluate(&vm, canvas_engine_source, sizeof(canvas_engine_source) - 1);
	if (!rc)
		rc = canvas_layout_evaluate(&vm, canvas_policy_source,
					    sizeof(canvas_policy_source) - 1);

	if (rc)
		return rc;

	vm.document = JS_ParseJSON(vm.context, input, strlen(input), "canvas.json");
	vm.options = JS_ParseJSON(vm.context, settings, strlen(settings), "layout.json");
	vm.global = JS_GetGlobalObject(vm.context);
	vm.function = JS_GetPropertyStr(vm.context, vm.global, "layoutCanvasGraph");
	vm.engine = JS_GetPropertyStr(vm.context, vm.global, "dagre");
	if (JS_IsException(vm.document) || JS_IsException(vm.options) ||
	    JS_IsException(vm.function) || JS_IsException(vm.engine))
		return NB_ERR_INVAL;

	JSValueConst args[] = {vm.document, vm.options, vm.engine};
	vm.result = JS_Call(vm.context, vm.function, JS_UNDEFINED, 3, args);
	if (JS_IsException(vm.result))
		return nb_time_remaining_ns(vm.deadline) ? NB_ERR_INVAL : NB_ERR_TIMEOUT;

	JSValue json = JS_JSONStringify(vm.context, vm.result, JS_UNDEFINED, JS_UNDEFINED);
	vm.json = JS_IsException(json) ? NULL : JS_ToCString(vm.context, json);
	JS_FreeValue(vm.context, json);
	if (!vm.json)
		return NB_ERR_NOMEM;

	*result = cJSON_Parse(vm.json);
	return *result ? NB_OK : NB_ERR_NOMEM;
}

struct canvas_layout_job {
	nb_atomic_int references;
	cJSON *document;
	cJSON *options;
	cJSON *result;
	int status;
};

static void canvas_layout_job_release(struct canvas_layout_job *job)
{
	if (!job || nb_atomic_int_fetch_add(&job->references, -1) != 1)
		return;

	cJSON_Delete(job->document);
	cJSON_Delete(job->options);
	cJSON_Delete(job->result);
	free(job);
}

static void canvas_layout_job_cleanup(struct canvas_layout_job **owner)
{
	canvas_layout_job_release(*owner);
}

static void canvas_layout_thread_cleanup(nb_thread **thread)
{
	nb_thread_free(*thread);
}

static void *canvas_layout_worker(void *data)
{
	struct canvas_layout_job *job NB_CLEANUP(canvas_layout_job_cleanup) = data;
	job->status = canvas_layout_evaluate_document(job->document, job->options, &job->result);
	return NULL;
}

int canvas_layout_compute(const cJSON *document, const cJSON *options, cJSON **result)
{
	if (!document || !options || !result || *result)
		return NB_ERR_INVAL;

	struct canvas_layout_job *job NB_CLEANUP(canvas_layout_job_cleanup) =
		calloc(1, sizeof(*job));
	if (!job)
		return NB_ERR_NOMEM;

	nb_atomic_int_init(&job->references, 1);
	/* No frontend/runtime storage is borrowed by the bounded computation. */
	job->document = cJSON_Duplicate(document, 1);
	job->options = cJSON_Duplicate(options, 1);
	if (!job->document || !job->options)
		return NB_ERR_NOMEM;

	nb_thread *thread NB_CLEANUP(canvas_layout_thread_cleanup) = NULL;
	const nb_thread_options thread_options = {.stack_size = 32U * 1024U * 1024U};
	nb_atomic_int_fetch_add(&job->references, 1);
	int rc = nb_thread_create(&thread, canvas_layout_worker, job, &thread_options);
	if (rc) {
		canvas_layout_job_release(job);
		return rc;
	}

	rc = nb_thread_join_take(&thread, NULL);
	if (rc)
		return rc;

	if (job->status)
		return job->status;

	*result = job->result;
	job->result = NULL;
	return NB_OK;
}
