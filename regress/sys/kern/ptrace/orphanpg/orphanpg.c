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
 * A process stopped for its debugger must not get SIGHUP when its
 * process group becomes orphaned.  The traced process, in its own
 * process group, forks a traced child, and both stop with SIGINT.
 * The parent then exits, which orphans the group while the child is
 * stopped for the debugger.  The child must exit normally.
 */

#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/wait.h>

#include <err.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static void
waitstop(pid_t pid, int sig)
{
	int status;

	if (waitpid(pid, &status, 0) == -1)
		err(1, "waitpid %d", pid);
	if (!WIFSTOPPED(status))
		errx(1, "%d: status 0x%x, not stopped", pid, status);
	if (WSTOPSIG(status) != sig)
		errx(1, "%d: stopped by signal %d, expected %d", pid,
		    WSTOPSIG(status), sig);
}

static void
waitexit(pid_t pid)
{
	int status;

	if (waitpid(pid, &status, 0) == -1)
		err(1, "waitpid %d", pid);
	if (WIFSTOPPED(status))
		errx(1, "%d: stopped by signal %d, expected exit", pid,
		    WSTOPSIG(status));
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		errx(1, "%d: status 0x%x, expected exit 0", pid, status);
}

static void
cont(pid_t pid)
{
	if (ptrace(PT_CONTINUE, pid, (caddr_t)1, 0) == -1)
		err(1, "PT_CONTINUE %d", pid);
}

int
main(void)
{
	struct ptrace_event pe;
	struct ptrace_state ps;
	pid_t pid, cpid;

	pid = fork();
	if (pid == -1)
		err(1, "fork");
	if (pid == 0) {
		if (setpgid(0, 0) == -1)
			err(1, "setpgid");
		if (ptrace(PT_TRACE_ME, 0, NULL, 0) == -1)
			err(1, "PT_TRACE_ME");
		raise(SIGSTOP);
		if (fork() == -1)
			err(1, "fork");
		raise(SIGINT);
		_exit(0);
	}

	waitstop(pid, SIGSTOP);
	memset(&pe, 0, sizeof(pe));
	pe.pe_set_event = PTRACE_FORK;
	if (ptrace(PT_SET_EVENT_MASK, pid, (caddr_t)&pe, sizeof(pe)) == -1)
		err(1, "PT_SET_EVENT_MASK");
	cont(pid);

	waitstop(pid, SIGTRAP);
	if (ptrace(PT_GET_PROCESS_STATE, pid, (caddr_t)&ps, sizeof(ps)) == -1)
		err(1, "PT_GET_PROCESS_STATE");
	if (ps.pe_report_event != PTRACE_FORK)
		errx(1, "event 0x%x, expected PTRACE_FORK", ps.pe_report_event);
	cpid = ps.pe_other_pid;
	waitstop(cpid, SIGTRAP);

	cont(pid);
	waitstop(pid, SIGINT);
	cont(cpid);
	waitstop(cpid, SIGINT);

	/* The parent exits, which orphans the process group. */
	cont(pid);
	waitexit(pid);

	cont(cpid);
	waitexit(cpid);

	return 0;
}
