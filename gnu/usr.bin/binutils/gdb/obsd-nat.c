/* Native-dependent code for OpenBSD.

   Copyright 2012 Free Software Foundation, Inc.

   This file is part of GDB.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place - Suite 330,
   Boston, MA 02111-1307, USA.  */

#include "defs.h"
#include "gdbthread.h"
#include "inferior.h"
#include "target.h"

#include "gdb_assert.h"
#include "gdb_string.h"
#include <sys/types.h>
#include <sys/ptrace.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <limits.h>
#include <signal.h>

#include "obsd-nat.h"

char *
obsd_pid_to_str (ptid_t ptid)
{
  if (ptid_get_lwp (ptid) != 0)
    {
      static char buf[64];

      xsnprintf (buf, sizeof buf, "thread %ld", ptid_get_lwp (ptid));
      return buf;
    }

  return normal_pid_to_str (ptid);
}

void
obsd_find_new_threads (void)
{
  pid_t pid = ptid_get_pid (inferior_ptid);
  struct ptrace_thread_state pts;

  if (ptrace(PT_GET_THREAD_FIRST, pid, (caddr_t)&pts, sizeof pts) == -1)
    perror_with_name (("ptrace"));

  while (pts.pts_tid != -1)
    {
      ptid_t ptid = ptid_build (pid, pts.pts_tid, 0);

      if (!in_thread_list (ptid))
	{
	  /* HACK: Twiddle INFERIOR_PTID such that the initial thread
	     of a process isn't recognized as a new thread.  */
	  if (ptid_get_lwp (inferior_ptid) == 0)
	    inferior_ptid = ptid;
	  add_thread (ptid);
	}

      if (ptrace(PT_GET_THREAD_NEXT, pid, (caddr_t)&pts, sizeof pts) == -1)
	perror_with_name (("ptrace"));
    }
}

/* The auxv entry in which the kernel passes the address of the
   realpath of the executable, which getexecpath(3) returns.  This is
   AUX_openbsd_execpath, but <sys/exec_elf.h> only defines it for the
   kernel and ld.so.  */

#define OBSD_AUX_EXECPATH 4001

/* Return the path of the executable of process PID, or NULL if it
   cannot be found.  */

char *
obsd_pid_to_exec_file (int pid)
{
  /* An auxv entry, which is AuxInfo in <sys/exec_elf.h>.  */
  struct
  {
    int32_t au_id;
    unsigned long au_v;
  } auxv[64];
  struct ptrace_io_desc piod;
  static char buf[PATH_MAX];
  unsigned long execpath = 0;
  size_t i;

  piod.piod_op = PIOD_READ_AUXV;
  piod.piod_offs = 0;
  piod.piod_addr = auxv;
  piod.piod_len = sizeof auxv;
  if (ptrace (PT_IO, pid, (caddr_t)&piod, 0) == -1)
    return NULL;

  for (i = 0; i < piod.piod_len / sizeof auxv[0]; i++)
    {
      if (auxv[i].au_id == 0)
	break;
      if (auxv[i].au_id == OBSD_AUX_EXECPATH)
	{
	  execpath = auxv[i].au_v;
	  break;
	}
    }

  /* The kernel could not tell the path.  */
  if (execpath == 0)
    return NULL;

  piod.piod_op = PIOD_READ_D;
  piod.piod_offs = (void *)execpath;
  piod.piod_addr = buf;
  piod.piod_len = sizeof buf;
  if (ptrace (PT_IO, pid, (caddr_t)&piod, 0) == -1
      || memchr (buf, '\0', piod.piod_len) == NULL)
    return NULL;

  return buf;
}

/* Return a copy of process PID's argv[0], or NULL if it cannot be
   read.  */

static char *
obsd_proc_argv0 (pid_t pid)
{
  int mib[4] = { CTL_KERN, KERN_PROC_ARGS, pid, KERN_PROC_ARGV };
  char **argv, *argv0 = NULL;
  size_t len;

  if (sysctl (mib, 4, NULL, &len, NULL, 0) == -1)
    return NULL;

  argv = xmalloc (len);
  if (sysctl (mib, 4, argv, &len, NULL, 0) == 0 && argv[0] != NULL)
    argv0 = xstrdup (argv[0]);
  xfree (argv);

  return argv0;
}

/* The kernel reports every successful execve(2) to the tracer, so
   there is nothing to enable or disable for exec catchpoints.  */

int
obsd_insert_exec_catchpoint (int pid)
{
  return 0;
}

int
obsd_remove_exec_catchpoint (int pid)
{
  return 0;
}

ptid_t
obsd_wait (ptid_t ptid, struct target_waitstatus *ourstatus)
{
  pid_t pid;
  int status, save_errno;

  do
    {
      set_sigint_trap ();
      set_sigio_trap ();

      do
	{
	  pid = waitpid (ptid_get_pid (ptid), &status, 0);
	  save_errno = errno;
	}
      while (pid == -1 && errno == EINTR);

      clear_sigio_trap ();
      clear_sigint_trap ();

      if (pid == -1)
	{
	  fprintf_unfiltered (gdb_stderr,
			      _("Child process unexpectedly missing: %s.\n"),
			      safe_strerror (save_errno));

	  /* Claim it exited with unknown signal.  */
	  ourstatus->kind = TARGET_WAITKIND_SIGNALLED;
	  ourstatus->value.sig = TARGET_SIGNAL_UNKNOWN;
	  return minus_one_ptid;
	}

      /* Ignore terminated detached child processes.  */
      if (!WIFSTOPPED (status) && pid != ptid_get_pid (inferior_ptid))
	pid = -1;
    }
  while (pid == -1);

  ptid = pid_to_ptid (pid);

  if (WIFSTOPPED (status))
    {
      ptrace_state_t pe;
      pid_t fpid;
      int event;

      if (ptrace (PT_GET_PROCESS_STATE, pid, (caddr_t)&pe, sizeof pe) == -1)
	perror_with_name (("ptrace"));

      switch (pe.pe_report_event)
	{
	case PTRACE_FORK:
	case PTRACE_VFORK:
	  event = pe.pe_report_event;
	  if (event == PTRACE_VFORK)
	    ourstatus->kind = TARGET_WAITKIND_VFORKED;
	  else
	    ourstatus->kind = TARGET_WAITKIND_FORKED;
	  ourstatus->value.related_pid = pe.pe_other_pid;

	  /* Make sure the other end of the fork is stopped too.  */
	  fpid = waitpid (pe.pe_other_pid, &status, 0);
	  if (fpid == -1)
	    perror_with_name (("waitpid"));

	  if (ptrace (PT_GET_PROCESS_STATE, fpid,
		      (caddr_t)&pe, sizeof pe) == -1)
	    perror_with_name (("ptrace"));

	  gdb_assert (pe.pe_report_event == event);
	  gdb_assert (pe.pe_other_pid == pid);
	  if (fpid == ptid_get_pid (inferior_ptid))
	    {
	      ourstatus->value.related_pid = pe.pe_other_pid;
	      return pid_to_ptid (fpid);
	    }

	  return pid_to_ptid (pid);
	}

      ptid = ptid_build (pid, pe.pe_tid, 0);
      if (!in_thread_list (ptid))
	{
	  /* HACK: Twiddle INFERIOR_PTID such that the initial thread
	     of a process isn't recognized as a new thread.  */
	  if (ptid_get_lwp (inferior_ptid) == 0)
	    inferior_ptid = ptid;
	  add_thread (ptid);
	}
    }

  store_waitstatus (ourstatus, status);

  /* The stop after a successful execve(2) is marked with TRAP_EXEC.  */
  if (ourstatus->kind == TARGET_WAITKIND_STOPPED
      && ourstatus->value.sig == TARGET_SIGNAL_TRAP)
    {
      ptrace_siginfo_t psi;

      if (ptrace (PT_GET_SIGINFO, pid, (caddr_t)&psi, sizeof psi) == 0
	  && psi.psi_siginfo.si_code == TRAP_EXEC)
	{
	  /* startup_inferior expects the execs of the shell and the
	     program while the inferior is being started to be reported
	     as plain SIGTRAP stops.  */
	  if (inferior_ignoring_startup_exec_events > 0)
	    inferior_ignoring_startup_exec_events--;
	  else
	    {
	      char *execd_pathname = obsd_pid_to_exec_file (pid);

	      /* The kernel cannot always tell the path, e.g. if the
		 directory was removed, so then fall back to argv[0].  */
	      if (execd_pathname != NULL)
		execd_pathname = xstrdup (execd_pathname);
	      else
		execd_pathname = obsd_proc_argv0 (pid);

	      if (execd_pathname != NULL)
		{
		  ourstatus->kind = TARGET_WAITKIND_EXECD;
		  ourstatus->value.execd_pathname = execd_pathname;
		}
	    }
	}
    }

  return ptid;
}
