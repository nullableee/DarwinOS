/*
 * Minimal Linux compatibility shim for the tiny subset of libdispatch
 * used by the dtrace_ctf tools.  The Apple original is available under
 * libdispatch; this shim exists only to let the host tools build on
 * systems where libdispatch is not installed.
 */
#ifndef _DARWIN_CTF_DISPATCH_SHIM_H
#define _DARWIN_CTF_DISPATCH_SHIM_H

#include <errno.h>
#include <semaphore.h>
#include <stdlib.h>

typedef long dispatch_time_t;
#define DISPATCH_TIME_FOREVER ((dispatch_time_t)-1)

typedef sem_t *dispatch_semaphore_t;

static inline dispatch_semaphore_t
dispatch_semaphore_create(long value)
{
	sem_t *sem = malloc(sizeof(*sem));

	if (sem == NULL || sem_init(sem, 0, (unsigned)value) != 0) {
		free(sem);
		return (NULL);
	}
	return (sem);
}

static inline long
dispatch_semaphore_wait(dispatch_semaphore_t sem, dispatch_time_t when)
{
	(void)when;
	return (sem_wait(sem) == 0 ? 0 : -1);
}

static inline long
dispatch_semaphore_signal(dispatch_semaphore_t sem)
{
	return (sem_post(sem) == 0 ? 0 : -1);
}

#endif /* _DARWIN_CTF_DISPATCH_SHIM_H */
