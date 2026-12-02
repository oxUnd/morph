#include <nb/cleanup.h>
#include <nb/thread.h>
#include <nb/time.h>

#include <stdio.h>
#include <string.h>

static void mutex_cleanup(nb_mutex **owner)
{
	nb_mutex_free(*owner);
	*owner = NULL;
}

static int lock_pair(nb_mutex *first, nb_mutex *second)
{
	int rc = nb_mutex_lock(first);
	if (rc != NB_OK)
		return rc;

	rc = nb_mutex_lock(second);
	if (rc == NB_OK)
		nb_mutex_unlock(second);

	nb_mutex_unlock(first);
	return rc;
}

struct condition_probe {
	nb_mutex *mutex;
	nb_cond *condition;
	int ready;
};

struct race_probe {
	nb_atomic_int ready;
	volatile int value;
};

struct separate_race_probe {
	nb_atomic_int ready;
	_Alignas(64) volatile int value;
};

struct deadlock_probe {
	nb_mutex *held;
	nb_mutex *wanted;
	nb_atomic_int *ready;
};

static void *deadlock_worker(void *opaque)
{
	struct deadlock_probe *probe = opaque;
	if (nb_mutex_lock(probe->held) != NB_OK)
		return NULL;

	nb_atomic_int_fetch_add(probe->ready, 1);
	while (nb_atomic_int_load(probe->ready) < 2)
		nb_time_sleep_ms(1);

	if (nb_mutex_lock(probe->wanted) == NB_OK)
		nb_mutex_unlock(probe->wanted);

	nb_mutex_unlock(probe->held);
	return NULL;
}

/* Deliberately unsynchronized test data verifies that TSan reports a race. */
static void *race_worker(void *opaque)
{
	struct race_probe *probe = opaque;
	nb_atomic_int_fetch_add(&probe->ready, 1);
	while (nb_atomic_int_load(&probe->ready) < 2)
		nb_time_sleep_ms(1);

	for (int access = 0; access < 10000; access++)
		probe->value++;

	return NULL;
}

static void *separate_race_worker(void *opaque)
{
	struct separate_race_probe *probe = opaque;
	nb_atomic_int_fetch_add(&probe->ready, 1);
	while (nb_atomic_int_load(&probe->ready) < 2)
		nb_time_sleep_ms(1);

	for (int access = 0; access < 10000; access++)
		probe->value++;

	return NULL;
}

static void condition_cleanup(nb_cond **owner)
{
	nb_cond_free(*owner);
	*owner = NULL;
}

static void thread_cleanup(nb_thread **owner)
{
	if (*owner)
		nb_thread_join_take(owner, NULL);
}

static void *condition_worker(void *opaque)
{
	struct condition_probe *probe = opaque;
	if (nb_mutex_lock(probe->mutex) != NB_OK)
		return NULL;

	probe->ready = 1;
	nb_cond_broadcast(probe->condition);
	nb_mutex_unlock(probe->mutex);
	return NULL;
}

static int check_condition(int timed)
{
	nb_mutex *mutex NB_CLEANUP(mutex_cleanup) = nb_mutex_new(0);
	nb_cond *condition NB_CLEANUP(condition_cleanup) = nb_cond_new();
	struct condition_probe probe = {.mutex = mutex, .condition = condition};
	nb_thread *thread NB_CLEANUP(thread_cleanup) = NULL;
	if (!mutex || !condition)
		return 2;

	if (nb_mutex_lock(mutex) != NB_OK)
		return 2;

	int rc = nb_thread_create(&thread, condition_worker, &probe, NULL);
	while (rc == NB_OK && !probe.ready) {
		if (timed)
			rc = nb_cond_timedwait(condition, mutex, INT64_C(5000000000));
		else
			nb_cond_wait(condition, mutex);
	}

	nb_mutex_unlock(mutex);
	return rc == NB_OK ? 0 : 1;
}

static int check_unlocked_wait(void)
{
	nb_mutex *mutex NB_CLEANUP(mutex_cleanup) = nb_mutex_new(NB_MUTEX_RECURSIVE);
	nb_cond *condition NB_CLEANUP(condition_cleanup) = nb_cond_new();
	if (!mutex || !condition)
		return 2;

	/* Intentionally invalid: the recursive mutex rejects an unowned unlock,
	 * bounding this probe while Helgrind reports the application API misuse. */
	int rc = nb_cond_timedwait(condition, mutex, INT64_C(1000000));
	return rc == NB_OK ? 2 : 0;
}

static int check_race(void)
{
	/* Keep the adjacent case: some runtimes miss a race sharing the atomic's
	 * eight-byte shadow cell. Moving the value must not hide that false negative. */
	_Alignas(8) struct race_probe probe = {0};
	nb_thread *thread NB_CLEANUP(thread_cleanup) = NULL;
	int rc = nb_thread_create(&thread, race_worker, &probe, NULL);
	if (rc != NB_OK)
		return 2;

	race_worker(&probe);
	rc = nb_thread_join_take(&thread, NULL);
	if (rc != NB_OK)
		return 2;

	printf("Race probe completed both writers: %d\n", probe.value);
	return 0;
}

static int check_race_separate(void)
{
	struct separate_race_probe probe = {0};
	nb_thread *thread NB_CLEANUP(thread_cleanup) = NULL;
	int rc = nb_thread_create(&thread, separate_race_worker, &probe, NULL);
	if (rc != NB_OK)
		return 2;

	separate_race_worker(&probe);
	rc = nb_thread_join_take(&thread, NULL);
	if (rc != NB_OK)
		return 2;

	printf("Separate race probe completed both writers: %d\n", probe.value);
	return 0;
}

static int check_deadlock(void)
{
	nb_mutex *first NB_CLEANUP(mutex_cleanup) = nb_mutex_new(0);
	nb_mutex *second NB_CLEANUP(mutex_cleanup) = nb_mutex_new(0);
	nb_atomic_int ready = 0;
	struct deadlock_probe peer = {.held = second, .wanted = first, .ready = &ready};
	struct deadlock_probe root = {.held = first, .wanted = second, .ready = &ready};
	nb_thread *thread NB_CLEANUP(thread_cleanup) = NULL;
	if (!first || !second || nb_thread_create(&thread, deadlock_worker, &peer, NULL) != NB_OK)
		return 2;

	puts("Probe forcing a two-thread mutex cycle");
	fflush(stdout);
	deadlock_worker(&root);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;

	if (!strcmp(argv[1], "condition"))
		return check_condition(1);

	if (!strcmp(argv[1], "condition_untimed"))
		return check_condition(0);

	if (!strcmp(argv[1], "condition_unlocked_wait"))
		return check_unlocked_wait();

	if (!strcmp(argv[1], "race"))
		return check_race();

	if (!strcmp(argv[1], "race_separate"))
		return check_race_separate();

	if (!strcmp(argv[1], "deadlock"))
		return check_deadlock();

	if (!strcmp(argv[1], "stall")) {
		puts("Probe waiting for the watchdog");
		fflush(stdout);
		for (;;)
			nb_time_sleep_ms(100);
	}

	if (strcmp(argv[1], "ordered") && strcmp(argv[1], "inversion"))
		return 2;

	nb_mutex *first NB_CLEANUP(mutex_cleanup) = nb_mutex_new(NB_MUTEX_RECURSIVE);
	nb_mutex *second NB_CLEANUP(mutex_cleanup) = nb_mutex_new(0);
	if (!first || !second)
		return 2;

	int rc = lock_pair(first, second);
	if (rc == NB_OK)
		rc = lock_pair(first, first);

	if (rc == NB_OK)
		rc = !strcmp(argv[1], "inversion") ? lock_pair(second, first)
						  : lock_pair(first, second);

	return rc == NB_OK ? 0 : 1;
}
