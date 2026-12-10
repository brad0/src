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
 * Once pthread_join(3) returns, the joined thread must be gone.  The
 * child joins a thread and stops itself right away.  A stop only
 * completes once every thread of the process has stopped or left, so
 * the parent must then see a single thread in the child.
 */

#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/wait.h>

#include <err.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#define NLOOPS	10000

static volatile int done;
static pid_t child_pid;

static void *
thread_main(void *arg)
{
	done = 1;
	return NULL;
}

static void __dead
child(void)
{
	pthread_t thread;
	volatile int spin;
	int error, i;

	for (i = 0; i < NLOOPS; i++) {
		done = 0;
		if ((error = pthread_create(&thread, NULL, thread_main, NULL)))
			errc(1, error, "pthread_create");
		while (done == 0)
			sched_yield();
		/* Vary when the join happens while the thread exits. */
		for (spin = 0; spin < i % 1000; spin++)
			;
		if ((error = pthread_join(thread, NULL)))
			errc(1, error, "pthread_join");
		if (kill(getpid(), SIGSTOP) == -1)
			err(1, "kill SIGSTOP");
	}
	exit(0);
}

static int
count_threads(pid_t pid)
{
	struct kinfo_proc kp[8];
	size_t len = sizeof(kp);
	int mib[6], i, n, count = 0;

	mib[0] = CTL_KERN;
	mib[1] = KERN_PROC;
	mib[2] = KERN_PROC_PID | KERN_PROC_SHOW_THREADS;
	mib[3] = pid;
	mib[4] = sizeof(kp[0]);
	mib[5] = sizeof(kp) / sizeof(kp[0]);
	if (sysctl(mib, 6, kp, &len, NULL, 0) == -1)
		err(1, "sysctl");

	n = len / sizeof(kp[0]);
	for (i = 0; i < n; i++) {
		/* the process entry has no thread id */
		if (kp[i].p_tid != -1)
			count++;
	}
	return count;
}

static void
handler(int sig)
{
	const char msg[] = "timeout\n";

	kill(child_pid, SIGKILL);
	write(STDERR_FILENO, msg, sizeof(msg) - 1);
	_exit(1);
}

int
main(void)
{
	int i, n, status;

	if (signal(SIGALRM, handler) == SIG_ERR)
		err(1, "signal");

	if ((child_pid = fork()) == -1)
		err(1, "fork");
	if (child_pid == 0)
		child();

	alarm(120);
	for (i = 0; i < NLOOPS; i++) {
		if (waitpid(child_pid, &status, WUNTRACED) == -1)
			err(1, "waitpid");
		if (!WIFSTOPPED(status))
			errx(1, "loop %d: child not stopped, status %#x",
			    i, status);
		n = count_threads(child_pid);
		if (n != 1) {
			kill(child_pid, SIGKILL);
			errx(1, "loop %d: %d threads after pthread_join",
			    i, n);
		}
		if (kill(child_pid, SIGCONT) == -1)
			err(1, "kill SIGCONT");
	}
	if (waitpid(child_pid, &status, 0) == -1)
		err(1, "waitpid");
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		errx(1, "child failed, status %#x", status);

	return 0;
}
