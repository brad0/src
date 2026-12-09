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
 * Test the PTRACE_VFORK and PTRACE_VFORK_DONE events: the traced
 * process calls vfork(2), and the child exits.
 */

#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/wait.h>

#include <err.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void
cont(pid_t pid)
{
	if (ptrace(PT_CONTINUE, pid, (caddr_t)1, 0) == -1)
		err(1, "PT_CONTINUE %d", pid);
}

/*
 * Wait for the process, letting it go on past SIGCHLD from the reaped
 * child, which a traced process stops for too.
 */
static int
waitnext(pid_t pid)
{
	int status;

	for (;;) {
		if (waitpid(pid, &status, 0) == -1)
			err(1, "waitpid %d", pid);
		if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGCHLD)
			return status;
		cont(pid);
	}
}

static void
waitstop(pid_t pid, int sig)
{
	int status;

	status = waitnext(pid);
	if (!WIFSTOPPED(status))
		errx(1, "%d: status 0x%x, not stopped", pid, status);
	if (WSTOPSIG(status) != sig)
		errx(1, "%d: stopped by signal %d, expected %d", pid,
		    WSTOPSIG(status), sig);
}

static void
checkevent(pid_t pid, int event, pid_t other)
{
	struct ptrace_state ps;

	if (ptrace(PT_GET_PROCESS_STATE, pid, (caddr_t)&ps, sizeof(ps)) == -1)
		err(1, "PT_GET_PROCESS_STATE %d", pid);
	if (ps.pe_report_event != event)
		errx(1, "%d: event 0x%x, expected 0x%x", pid,
		    ps.pe_report_event, event);
	if (other != -1 && ps.pe_other_pid != other)
		errx(1, "%d: other pid %d, expected %d", pid,
		    ps.pe_other_pid, other);
}

static void
usage(void)
{
	fprintf(stderr, "usage: vfork [-dv]\n");
	exit(1);
}

int
main(int argc, char *argv[])
{
	struct ptrace_event pe;
	struct ptrace_state ps;
	pid_t pid, cpid = -1;
	int ch, status, vflag = 0, dflag = 0;

	while ((ch = getopt(argc, argv, "dv")) != -1) {
		switch (ch) {
		case 'd':
			dflag = 1;
			break;
		case 'v':
			vflag = 1;
			break;
		default:
			usage();
		}
	}
	if (!vflag && !dflag)
		usage();

	pid = fork();
	if (pid == -1)
		err(1, "fork");
	if (pid == 0) {
		pid_t vpid;

		if (ptrace(PT_TRACE_ME, 0, NULL, 0) == -1)
			err(1, "PT_TRACE_ME");
		raise(SIGSTOP);
		vpid = vfork();
		if (vpid == -1)
			err(1, "vfork");
		if (vpid == 0)
			_exit(42);
		_exit(0);
	}

	waitstop(pid, SIGSTOP);
	pe.pe_set_event = (vflag ? PTRACE_VFORK : 0) |
	    (dflag ? PTRACE_VFORK_DONE : 0);
	if (ptrace(PT_SET_EVENT_MASK, pid, (caddr_t)&pe, sizeof(pe)) == -1)
		err(1, "PT_SET_EVENT_MASK");
	cont(pid);

	if (vflag) {
		/* The parent stops before it waits for the child. */
		waitstop(pid, SIGTRAP);
		checkevent(pid, PTRACE_VFORK, -1);
		if (ptrace(PT_GET_PROCESS_STATE, pid, (caddr_t)&ps,
		    sizeof(ps)) == -1)
			err(1, "PT_GET_PROCESS_STATE");
		cpid = ps.pe_other_pid;

		/* The traced child stops before it runs. */
		waitstop(cpid, SIGTRAP);
		checkevent(cpid, PTRACE_VFORK, pid);

		cont(pid);
		cont(cpid);
		status = waitnext(cpid);
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 42)
			errx(1, "%d: status 0x%x, expected exit 42", cpid,
			    status);
	}

	if (dflag) {
		/* The parent stops after the child has exited. */
		waitstop(pid, SIGTRAP);
		checkevent(pid, PTRACE_VFORK_DONE, cpid);
		cont(pid);
	}

	status = waitnext(pid);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		errx(1, "%d: status 0x%x, expected exit 0", pid, status);

	return 0;
}
