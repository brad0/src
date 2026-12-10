/*	$OpenBSD$	*/

/*
 * Copyright (c) 2026 Brad Smith <brad@comstyle.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * Test PT_SUSPEND and PT_RESUME: two threads of the traced process
 * count, and a suspended thread must not count while the process runs.
 * Thread 1 stops with SIGUSR1, so the thread that reported the stop is
 * suspended first, then thread 0, which did not.
 */

#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile pid_t tids[2];
static volatile unsigned long counters[2];

static void *
counter(void *arg)
{
	long i = (long)arg;

	tids[i] = getthrid();
	if (i == 1) {
		while (tids[0] == 0)
			sched_yield();
		pthread_kill(pthread_self(), SIGUSR1);
	}
	for (;;)
		counters[i]++;
	return NULL;
}

static void
waitstop(pid_t pid, int sig)
{
	int status;

	if (waitpid(pid, &status, 0) == -1)
		err(1, "waitpid");
	if (!WIFSTOPPED(status))
		errx(1, "status 0x%x, not stopped", status);
	if (WSTOPSIG(status) != sig)
		errx(1, "stopped by signal %d, expected %d", WSTOPSIG(status),
		    sig);
}

static void
readmem(pid_t pid, volatile void *addr, void *buf, size_t len)
{
	struct ptrace_io_desc piod;

	piod.piod_op = PIOD_READ_D;
	piod.piod_offs = (void *)addr;
	piod.piod_addr = buf;
	piod.piod_len = len;
	if (ptrace(PT_IO, pid, (caddr_t)&piod, 0) == -1)
		err(1, "PT_IO");
}

/* Let the process run for a while, then stop it again. */
static void
run(pid_t pid, unsigned long before[2], unsigned long after[2])
{
	readmem(pid, counters, before, sizeof(counters));
	if (ptrace(PT_CONTINUE, pid, (caddr_t)1, 0) == -1)
		err(1, "PT_CONTINUE");
	usleep(200000);
	if (kill(pid, SIGSTOP) == -1)
		err(1, "kill");
	waitstop(pid, SIGSTOP);
	readmem(pid, counters, after, sizeof(counters));
}

static void
request(int req, const char *name, pid_t tid)
{
	if (ptrace(req, tid, NULL, 0) == -1)
		err(1, "%s %d", name, tid);
}

int
main(void)
{
	struct ptrace_state ps;
	unsigned long before[2], after[2];
	pid_t pid, t[2];

	pid = fork();
	if (pid == -1)
		err(1, "fork");
	if (pid == 0) {
		pthread_t th[2];
		long i;

		if (ptrace(PT_TRACE_ME, 0, NULL, 0) == -1)
			err(1, "PT_TRACE_ME");
		raise(SIGSTOP);
		for (i = 0; i < 2; i++)
			if (pthread_create(&th[i], NULL, counter, (void *)i))
				errx(1, "pthread_create");
		for (;;)
			pause();
	}

	waitstop(pid, SIGSTOP);
	if (ptrace(PT_CONTINUE, pid, (caddr_t)1, 0) == -1)
		err(1, "PT_CONTINUE");

	/* Thread 1 stops the process with SIGUSR1. */
	waitstop(pid, SIGUSR1);
	readmem(pid, tids, t, sizeof(t));
	if (ptrace(PT_GET_PROCESS_STATE, pid, (caddr_t)&ps, sizeof(ps)) == -1)
		err(1, "PT_GET_PROCESS_STATE");
	if (ps.pe_tid != t[1])
		errx(1, "stopped thread %d, expected %d", ps.pe_tid, t[1]);

	/* A process ID is not a thread ID. */
	if (ptrace(PT_SUSPEND, pid, NULL, 0) != -1)
		errx(1, "PT_SUSPEND of a process ID succeeded");
	if (errno != ESRCH)
		err(1, "PT_SUSPEND of a process ID");

	/* Suspend the thread that reported the stop. */
	request(PT_SUSPEND, "PT_SUSPEND", t[1]);
	run(pid, before, after);
	if (after[0] == before[0])
		errx(1, "thread 0 did not run");
	if (after[1] != before[1])
		errx(1, "suspended thread 1 ran");

	/* Resume it, and suspend a thread that did not report the stop. */
	request(PT_RESUME, "PT_RESUME", t[1]);
	request(PT_SUSPEND, "PT_SUSPEND", t[0]);
	run(pid, before, after);
	if (after[0] != before[0])
		errx(1, "suspended thread 0 ran");
	if (after[1] == before[1])
		errx(1, "resumed thread 1 did not run");

	/* Resume it too, so both threads run. */
	request(PT_RESUME, "PT_RESUME", t[0]);
	run(pid, before, after);
	if (after[0] == before[0] || after[1] == before[1])
		errx(1, "resumed threads did not run");

	/* A suspended thread must not keep the process from being killed. */
	request(PT_SUSPEND, "PT_SUSPEND", t[0]);
	if (ptrace(PT_KILL, pid, NULL, 0) == -1)
		err(1, "PT_KILL");
	if (waitpid(pid, NULL, 0) == -1)
		err(1, "waitpid");

	return 0;
}
