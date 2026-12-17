#ifndef MORPH_CLI_MODELS_JOBS_H
#define MORPH_CLI_MODELS_JOBS_H

#include "cJSON.h"
#include <nb/vec.h>
#include <nb/cleanup.h>
#include <stdint.h>

struct cli_jobs_job {
	cJSON *data;
	int64_t updated;
	int waiting;
	uint64_t omitted, gaps, truncated_lines;
};

struct cli_jobs {
	nb_vec entries;
	int64_t session_id;
	uint64_t revision;
	int running;
	size_t waiting_index;
};

int cli_jobs_model_create(struct cli_jobs **jobs);
void cli_jobs_model_cleanup(struct cli_jobs *jobs);
void cli_jobs_model_note_monitor(struct cli_jobs *jobs, const cJSON *record);
int cli_jobs_model_annotate(const struct cli_jobs *jobs, cJSON *process);
int cli_jobs_model_remember(struct cli_jobs *jobs, const cJSON *data);
void cli_jobs_model_set_session(struct cli_jobs *jobs, int64_t session_id);
void cli_jobs_model_note_wait(struct cli_jobs *jobs, const char *id, int begin);
int64_t cli_jobs_model_wait_elapsed(const struct cli_jobs *jobs, int64_t now);
int cli_jobs_model_visible(const struct cli_jobs *jobs);
const struct cli_jobs_job *cli_jobs_model_waiting(const struct cli_jobs *jobs);
int cli_jobs_model_count(const struct cli_jobs *jobs);

int64_t cli_jobs_now(void);
const char *cli_jobs_job_string(const cJSON *data, const char *key);
const char *cli_jobs_job_short_id(const cJSON *data);
int cli_jobs_job_running(const cJSON *data);
int cli_jobs_job_cancelled(const cJSON *data);
int cli_jobs_job_failed(const cJSON *data);

#endif
