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

#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/wait.h>

#include <err.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FAULT_ADDR	((volatile int *)16)

static void
wait_stop(pid_t pid, int sig)
{
	int status;

	if (waitpid(pid, &status, 0) == -1)
		err(1, "waitpid");
	if (!WIFSTOPPED(status))
		errx(1, "child did not stop");
	if (WSTOPSIG(status) != sig)
		errx(1, "child stopped with signal %d, expected %d",
		    WSTOPSIG(status), sig);
}

static void
get_siginfo(pid_t pid, ptrace_siginfo_t *psi)
{
	ptrace_state_t ps;

	if (ptrace(PT_GET_SIGINFO, pid, (caddr_t)psi, sizeof(*psi)) == -1)
		err(1, "PT_GET_SIGINFO");
	if (ptrace(PT_GET_PROCESS_STATE, pid, (caddr_t)&ps, sizeof(ps)) == -1)
		err(1, "PT_GET_PROCESS_STATE");
	if (psi->psi_tid != ps.pe_tid)
		errx(1, "psi_tid %d, expected %d", psi->psi_tid, ps.pe_tid);
}

/* A signal sent by the process itself, then a fault. */
static void
test_signal_fault(void)
{
	ptrace_siginfo_t psi;
	pid_t pid;

	pid = fork();
	if (pid == -1)
		err(1, "fork");
	if (pid == 0) {
		if (ptrace(PT_TRACE_ME, 0, NULL, 0) == -1)
			err(1, "PT_TRACE_ME");
		raise(SIGUSR1);
		*FAULT_ADDR = 1;
		_exit(0);
	}

	wait_stop(pid, SIGUSR1);
	get_siginfo(pid, &psi);
	if (psi.psi_siginfo.si_signo != SIGUSR1)
		errx(1, "si_signo %d, expected SIGUSR1",
		    psi.psi_siginfo.si_signo);
	if (psi.psi_siginfo.si_code != SI_USER)
		errx(1, "si_code %d, expected SI_USER",
		    psi.psi_siginfo.si_code);

	/* Continue without the signal and let it fault. */
	if (ptrace(PT_CONTINUE, pid, (caddr_t)1, 0) == -1)
		err(1, "PT_CONTINUE");
	wait_stop(pid, SIGSEGV);
	get_siginfo(pid, &psi);
	if (psi.psi_siginfo.si_signo != SIGSEGV)
		errx(1, "si_signo %d, expected SIGSEGV",
		    psi.psi_siginfo.si_signo);
	if (psi.psi_siginfo.si_code != SEGV_MAPERR)
		errx(1, "si_code %d, expected SEGV_MAPERR",
		    psi.psi_siginfo.si_code);
	if (psi.psi_siginfo.si_addr != (void *)FAULT_ADDR)
		errx(1, "si_addr %p, expected %p",
		    psi.psi_siginfo.si_addr, (void *)FAULT_ADDR);

	if (ptrace(PT_KILL, pid, NULL, 0) == -1)
		err(1, "PT_KILL");
	if (waitpid(pid, NULL, 0) == -1)
		err(1, "waitpid");
}

/* The stop after execve(2). */
static void
test_exec(void)
{
	ptrace_siginfo_t psi;
	pid_t pid;
	int status;

	pid = fork();
	if (pid == -1)
		err(1, "fork");
	if (pid == 0) {
		if (ptrace(PT_TRACE_ME, 0, NULL, 0) == -1)
			err(1, "PT_TRACE_ME");
		execl("/usr/bin/true", "true", (char *)NULL);
		err(1, "execl");
	}

	wait_stop(pid, SIGTRAP);
	get_siginfo(pid, &psi);
	if (psi.psi_siginfo.si_signo != SIGTRAP)
		errx(1, "si_signo %d, expected SIGTRAP",
		    psi.psi_siginfo.si_signo);
	if (psi.psi_siginfo.si_code != TRAP_EXEC)
		errx(1, "si_code %d, expected TRAP_EXEC",
		    psi.psi_siginfo.si_code);

	if (ptrace(PT_CONTINUE, pid, (caddr_t)1, 0) == -1)
		err(1, "PT_CONTINUE");
	if (waitpid(pid, &status, 0) == -1)
		err(1, "waitpid");
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		errx(1, "child did not exit normally");
}

int
main(void)
{
	test_signal_fault();
	test_exec();
	return 0;
}
