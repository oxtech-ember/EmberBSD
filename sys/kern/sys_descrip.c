/*	$NetBSD: sys_descrip.c,v 1.54 2026/01/04 01:32:23 riastradh Exp $	*/

/*-
 * Copyright (c) 2008, 2020 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Copyright (c) 1982, 1986, 1989, 1991, 1993
 *	The Regents of the University of California.  All rights reserved.
 * (c) UNIX System Laboratories, Inc.
 * All or some portions of this file are derived from material licensed
 * to the University of California by American Telephone and Telegraph
 * Co. or Unix System Laboratories, Inc. and are reproduced herein with
 * the permission of UNIX System Laboratories, Inc.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. Neither the name of the University nor the names of its contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 *	@(#)kern_descrip.c	8.8 (Berkeley) 2/14/95
 */

/*
 * System calls on descriptors.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: sys_descrip.c,v 1.54 2026/01/04 01:32:23 riastradh Exp $");

#include <sys/param.h>
#include <sys/types.h>

#include <sys/atomic.h>
#include <sys/conf.h>
#include <sys/event.h>
#include <sys/fcntl.h>
#include <sys/file.h>
#include <sys/filedesc.h>
#include <sys/ioctl.h>
#include <sys/kauth.h>
#include <sys/kernel.h>
#include <sys/kmem.h>
#include <sys/mount.h>
#include <sys/namei.h>
#include <sys/pool.h>
#include <sys/proc.h>
#include <sys/resourcevar.h>
#include <sys/sdt.h>
#include <sys/socket.h>
#include <sys/socketvar.h>
#include <sys/stat.h>
#include <sys/syscallargs.h>
#include <sys/syslog.h>
#include <sys/systm.h>
#include <sys/unistd.h>
#include <sys/vnode.h>

#include <uvm/uvm_readahead.h>

/*
 * Duplicate a file descriptor.
 */
int
sys_dup(struct lwp *l, const struct sys_dup_args *uap, register_t *retval)
{
	/* {
		syscallarg(int)	fd;
	} */
	int error, newfd, oldfd;
	file_t *fp;

	oldfd = SCARG(uap, fd);

	if ((fp = fd_getfile(oldfd)) == NULL) {
		return SET_ERROR(EBADF);
	}
	error = fd_dup(fp, 0, &newfd, false, false);
	fd_putfile(oldfd);
	*retval = newfd;
	return error;
}

/*
 * Duplicate a file descriptor to a particular value.
 */
int
dodup(struct lwp *l, int from, int to, int flags, register_t *retval)
{
	int error;
	file_t *fp;

	if ((fp = fd_getfile(from)) == NULL)
		return SET_ERROR(EBADF);
	mutex_enter(&fp->f_lock);
	fp->f_count++;
	mutex_exit(&fp->f_lock);
	fd_putfile(from);

	if ((u_int)to >= curproc->p_rlimit[RLIMIT_NOFILE].rlim_cur ||
	    (u_int)to >= maxfiles)
		error = SET_ERROR(EBADF);
	else if (from == to)
		error = 0;
	else
		error = fd_dup2(fp, to, flags);
	closef(fp);
	*retval = to;

	return error;
}

int
sys___dup3100(struct lwp *l, const struct sys___dup3100_args *uap, register_t *retval)
{
	/* {
		syscallarg(int)	from;
		syscallarg(int)	to;
		syscallarg(int)	flags;
	} */
	if (SCARG(uap, from) == SCARG(uap, to))
		return SET_ERROR(EINVAL);
	return dodup(l, SCARG(uap, from), SCARG(uap, to), SCARG(uap, flags),
	    retval);
}

int
sys_dup2(struct lwp *l, const struct sys_dup2_args *uap, register_t *retval)
{
	/* {
		syscallarg(int)	from;
		syscallarg(int)	to;
	} */
	return dodup(l, SCARG(uap, from), SCARG(uap, to), 0, retval);
}

/*
 * fcntl call which is being passed to the file's fs.
 */
static int
fcntl_forfs(int fd, file_t *fp, int cmd, void *arg)
{
	int		error;
	u_int		size;
	void		*data, *memp;
#define STK_PARAMS	128
	char		stkbuf[STK_PARAMS];

	if ((fp->f_flag & (FREAD | FWRITE)) == 0)
		return SET_ERROR(EBADF);

	/*
	 * Interpret high order word to find amount of data to be
	 * copied to/from the user's address space.
	 */
	size = (size_t)F_PARAM_LEN(cmd);
	if (size > F_PARAM_MAX)
		return SET_ERROR(EINVAL);
	memp = NULL;
	if (size > sizeof(stkbuf)) {
		memp = kmem_alloc(size, KM_SLEEP);
		data = memp;
	} else
		data = stkbuf;
	if (cmd & F_FSIN) {
		if (size) {
			error = copyin(arg, data, size);
			if (error) {
				if (memp)
					kmem_free(memp, size);
				return (error);
			}
		} else
			*(void **)data = arg;
	} else if ((cmd & F_FSOUT) != 0 && size != 0) {
		/*
		 * Zero the buffer so the user always
		 * gets back something deterministic.
		 */
		memset(data, 0, size);
	} else if (cmd & F_FSVOID)
		*(void **)data = arg;


	error = (*fp->f_ops->fo_fcntl)(fp, cmd, data);

	/*
	 * Copy any data to user, size was
	 * already set and checked above.
	 */
	if (error == 0 && (cmd & F_FSOUT) && size)
		error = copyout(data, arg, size);
	if (memp)
		kmem_free(memp, size);
	return (error);
}

int
do_fcntl_lock(int fd, int cmd, struct flock *fl)
{
	struct file *fp = NULL;
	proc_t *p;
	void *id;
	int (*fo_advlock)(struct file *, void *, int, struct flock *, int);
	int error, flg, owner;

	if ((fp = fd_getfile(fd)) == NULL) {
		error = SET_ERROR(EBADF);
		goto out;
	}
	if ((fo_advlock = fp->f_ops->fo_advlock) == NULL) {
		error = SET_ERROR(EINVAL);
		goto out;
	}

	p = curproc;

	/*
	 * Process-owned locks (F_GETLK, F_SETLK, F_SETLKW) belong to the
	 * process and go away when it closes any descriptor of the file;
	 * OFD locks (F_OFD_*) belong to the open file description and go
	 * away with its last close.
	 */
	switch (cmd) {
	case F_OFD_GETLK:
		cmd = F_GETLK;
		owner = F_OFD;
		break;
	case F_OFD_SETLK:
		cmd = F_SETLK;
		owner = F_OFD;
		break;
	case F_OFD_SETLKW:
		cmd = F_SETLKW;
		owner = F_OFD;
		break;
	default:
		owner = F_POSIX;
		break;
	}
	id = owner == F_OFD ? (void *)fp : (void *)p;
	flg = owner;

	/* POSIX has l_pid zero on input for OFD locks */
	if (owner == F_OFD && fl->l_pid != 0) {
		error = SET_ERROR(EINVAL);
		goto out;
	}

	switch (cmd) {
	case F_SETLKW:
		flg |= F_WAIT;
		/* Fall into F_SETLK */

		/* FALLTHROUGH */
	case F_SETLK:
		switch (fl->l_type) {
		case F_RDLCK:
		case F_WRLCK:
			if ((fp->f_flag &
			    (fl->l_type == F_RDLCK ? FREAD : FWRITE)) == 0) {
				error = SET_ERROR(EBADF);
				break;
			}
			if (owner == F_OFD) {
				atomic_or_uint(&fp->f_flag, FHASOFDLOCK);
			} else if ((p->p_flag & PK_ADVLOCK) == 0) {
				mutex_enter(p->p_lock);
				p->p_flag |= PK_ADVLOCK;
				mutex_exit(p->p_lock);
			}
			error = (*fo_advlock)(fp, id, F_SETLK, fl, flg);
			break;

		case F_UNLCK:
			error = (*fo_advlock)(fp, id, F_UNLCK, fl, owner);
			break;

		default:
			error = SET_ERROR(EINVAL);
			break;
		}
		break;

	case F_GETLK:
		if (fl->l_type != F_RDLCK &&
		    fl->l_type != F_WRLCK &&
		    fl->l_type != F_UNLCK) {
			error = SET_ERROR(EINVAL);
			break;
		}
		error = (*fo_advlock)(fp, id, F_GETLK, fl, owner);
		break;

	default:
		error = SET_ERROR(EINVAL);
		break;
	}

out:	if (fp)
		fd_putfile(fd);
	return error;
}

/*
 * The file control system call.
 */
int
sys_fcntl(struct lwp *l, const struct sys_fcntl_args *uap, register_t *retval)
{
	/* {
		syscallarg(int)		fd;
		syscallarg(int)		cmd;
		syscallarg(void *)	arg;
	} */
	int fd, i, tmp, error, cmd, newmin;
	u_int oflag, nflag;
	filedesc_t *fdp;
	fdtab_t *dt;
	file_t *fp;
	char *kpath;
	struct flock fl;
	bool cloexec = false;
	bool clofork = false;

	fd = SCARG(uap, fd);
	cmd = SCARG(uap, cmd);
	fdp = l->l_fd;
	error = 0;

	switch (cmd) {
	case F_CLOSEM:
		if (fd < 0)
			return SET_ERROR(EBADF);
		while ((i = fdp->fd_lastfile) >= fd) {
			if (fd_getfile(i) == NULL) {
				/* Another thread has updated. */
				continue;
			}
			fd_close(i);
		}
		return 0;

	case F_MAXFD:
		*retval = fdp->fd_lastfile;
		return 0;

	case F_SETLKW:
	case F_SETLK:
	case F_GETLK:
	case F_OFD_SETLKW:
	case F_OFD_SETLK:
	case F_OFD_GETLK:
		error = copyin(SCARG(uap, arg), &fl, sizeof(fl));
		if (error)
			return error;
		error = do_fcntl_lock(fd, cmd, &fl);
		if ((cmd == F_GETLK || cmd == F_OFD_GETLK) && error == 0)
			error = copyout(&fl, SCARG(uap, arg), sizeof(fl));
		return error;

	default:
		/* Handled below */
		break;
	}

	if ((fp = fd_getfile(fd)) == NULL)
		return SET_ERROR(EBADF);

	if ((cmd & F_FSCTL)) {
		error = fcntl_forfs(fd, fp, cmd, SCARG(uap, arg));
		fd_putfile(fd);
		return error;
	}

	switch (cmd) {
	case F_DUPFD_CLOFORK:
		clofork = true;
		goto f_dupfd;
	case F_DUPFD_CLOBOTH:
		clofork = true;
		/*FALLTHROUGH*/
	case F_DUPFD_CLOEXEC:
		cloexec = true;
		/*FALLTHROUGH*/
	case F_DUPFD:
	f_dupfd:;
		newmin = (long)SCARG(uap, arg);
		if ((u_int)newmin >=
		    l->l_proc->p_rlimit[RLIMIT_NOFILE].rlim_cur ||
		    (u_int)newmin >= maxfiles) {
			fd_putfile(fd);
			return SET_ERROR(EINVAL);
		}
		error = fd_dup(fp, newmin, &i, cloexec, clofork);
		*retval = i;
		break;

	case F_GETFD:
		dt = atomic_load_consume(&fdp->fd_dt);
		*retval = (dt->dt_ff[fd]->ff_exclose ? FD_CLOEXEC : 0) |
		    (dt->dt_ff[fd]->ff_foclose ? FD_CLOFORK: 0);
		break;

	case F_SETFD:
		tmp = (intptr_t)SCARG(uap, arg);
		fd_set_exclose(l, fd, (tmp & FD_CLOEXEC) != 0);
		fd_set_foclose(l, fd, (tmp & FD_CLOFORK) != 0);
		break;

	case F_GETNOSIGPIPE:
		*retval = (fp->f_flag & FNOSIGPIPE) != 0;
		break;

	case F_SETNOSIGPIPE:
		if (SCARG(uap, arg))
			atomic_or_uint(&fp->f_flag, FNOSIGPIPE);
		else
			atomic_and_uint(&fp->f_flag, ~FNOSIGPIPE);
		*retval = 0;
		break;

	case F_GETFL:
		/*
		 * Only the bits open(2) and F_SETFL keep: f_flag also
		 * carries the unix socket garbage collector's marks and
		 * other internal bits, which come and go at any time.
		 */
		*retval = OFLAGS(fp->f_flag & FMASK);
		break;

	case F_SETFL:
		/* XXX not guaranteed to be atomic. */
		tmp = FFLAGS((long)SCARG(uap, arg)) & FCNTLFLAGS;
		error = (*fp->f_ops->fo_fcntl)(fp, F_SETFL, &tmp);
		if (error)
			break;
		i = tmp ^ fp->f_flag;
		if (i & FNONBLOCK) {
			int flgs = tmp & FNONBLOCK;
			error = (*fp->f_ops->fo_ioctl)(fp, FIONBIO, &flgs);
			if (error) {
				(*fp->f_ops->fo_fcntl)(fp, F_SETFL,
				    &fp->f_flag);
				break;
			}
		}
		if (i & FASYNC) {
			int flgs = tmp & FASYNC;
			error = (*fp->f_ops->fo_ioctl)(fp, FIOASYNC, &flgs);
			if (error) {
				if (i & FNONBLOCK) {
					tmp = fp->f_flag & FNONBLOCK;
					(void)(*fp->f_ops->fo_ioctl)(fp,
						FIONBIO, &tmp);
				}
				(*fp->f_ops->fo_fcntl)(fp, F_SETFL,
				    &fp->f_flag);
				break;
			}
		}
		/*
		 * Replace only the fcntl flags, atomically: the unix
		 * socket garbage collector sets and clears its marks in
		 * f_flag concurrently, and a plain store here could undo
		 * a mark and make it flush a socket that is still
		 * reachable through an in-flight message.
		 */
		do {
			oflag = atomic_load_relaxed(&fp->f_flag);
			nflag = (oflag & ~FCNTLFLAGS) | tmp;
		} while (atomic_cas_uint(&fp->f_flag, oflag, nflag) != oflag);
		break;

	case F_GETOWN:
		error = (*fp->f_ops->fo_ioctl)(fp, FIOGETOWN, &tmp);
		*retval = tmp;
		break;

	case F_SETOWN:
		tmp = (int)(uintptr_t) SCARG(uap, arg);
		error = (*fp->f_ops->fo_ioctl)(fp, FIOSETOWN, &tmp);
		break;

	case F_GETOWN_EX: {
		struct f_owner_ex owner;

		error = (*fp->f_ops->fo_ioctl)(fp, FIOGETOWN, &tmp);
		if (error)
			break;
		memset(&owner, 0, sizeof(owner));
		/* the owner is a process if positive, a group if negative */
		owner.type = tmp < 0 ? F_OWNER_PGRP : F_OWNER_PID;
		owner.pid = tmp < 0 ? -tmp : tmp;
		error = copyout(&owner, SCARG(uap, arg), sizeof(owner));
		break;
	}

	case F_SETOWN_EX: {
		struct f_owner_ex owner;

		error = copyin(SCARG(uap, arg), &owner, sizeof(owner));
		if (error)
			break;
		if ((owner.type != F_OWNER_PID &&
		    owner.type != F_OWNER_PGRP) || owner.pid < 0) {
			error = SET_ERROR(EINVAL);
			break;
		}
		tmp = owner.type == F_OWNER_PGRP ? -owner.pid : owner.pid;
		error = (*fp->f_ops->fo_ioctl)(fp, FIOSETOWN, &tmp);
		break;
	}

	case F_GETPATH:
		kpath = PNBUF_GET();

		/* vnodes need extra context, so are handled separately */
		if (fp->f_type == DTYPE_VNODE)
			error = vnode_to_path(kpath, MAXPATHLEN, fp->f_vnode,
			    l, l->l_proc);
		else
			error = (*fp->f_ops->fo_fcntl)(fp, F_GETPATH, kpath);

		if (error == 0)
			error = copyoutstr(kpath, SCARG(uap, arg), MAXPATHLEN,
			    NULL);

		PNBUF_PUT(kpath);
		break;

	case F_ADD_SEALS:
		tmp = (int)(uintptr_t) SCARG(uap, arg);
		error = (*fp->f_ops->fo_fcntl)(fp, F_ADD_SEALS, &tmp);
		break;

	case F_GET_SEALS:
		error = (*fp->f_ops->fo_fcntl)(fp, F_GET_SEALS, &tmp);
		*retval = tmp;
		break;

	default:
		error = SET_ERROR(EINVAL);
	}

	fd_putfile(fd);
	return (error);
}

/*
 * Close a file descriptor.
 */
int
sys_close(struct lwp *l, const struct sys_close_args *uap, register_t *retval)
{
	/* {
		syscallarg(int)	fd;
	} */
	int error;
	int fd = SCARG(uap, fd);

	if (fd_getfile(fd) == NULL) {
		return SET_ERROR(EBADF);
	}

	/*
	 * The descriptor is released whatever fd_close() returns
	 * (POSIX_CLOSE_RESTART is 0): a close a signal cut short is
	 * reported as EINPROGRESS, never as EINTR, which would tell the
	 * caller the descriptor is still open.
	 */
	error = fd_close(fd);
	if (error == ERESTART || error == EINTR)
		error = SET_ERROR(EINPROGRESS);

	return error;
}

/*
 * Return status information about a file descriptor.
 * Common function for compat code.
 */
int
do_sys_fstat(int fd, struct stat *sb)
{
	file_t *fp;
	int error;

	if ((fp = fd_getfile(fd)) == NULL) {
		return SET_ERROR(EBADF);
	}
	error = (*fp->f_ops->fo_stat)(fp, sb);
	fd_putfile(fd);

	return error;
}

/*
 * Return status information about a file descriptor.
 */
int
sys___fstat50(struct lwp *l, const struct sys___fstat50_args *uap,
	      register_t *retval)
{
	/* {
		syscallarg(int)			fd;
		syscallarg(struct stat *)	sb;
	} */
	struct stat sb;
	int error;

	error = do_sys_fstat(SCARG(uap, fd), &sb);
	if (error == 0) {
		error = copyout(&sb, SCARG(uap, sb), sizeof(sb));
	}
	return error;
}

/*
 * Return pathconf information about a file descriptor.
 */
int
sys_fpathconf(struct lwp *l, const struct sys_fpathconf_args *uap,
	      register_t *retval)
{
	/* {
		syscallarg(int)	fd;
		syscallarg(int)	name;
	} */
	int fd, name, error;
	file_t *fp;

	fd = SCARG(uap, fd);
	name = SCARG(uap, name);
	error = 0;

	if ((fp = fd_getfile(fd)) == NULL)
		return SET_ERROR(EBADF);
	if (fp->f_ops->fo_fpathconf == NULL)
		error = SET_ERROR(EOPNOTSUPP);
	else
		error = (*fp->f_ops->fo_fpathconf)(fp, name, retval);
	fd_putfile(fd);
	return error;
}

/*
 * Apply an advisory lock on a file descriptor.
 *
 * Just attempt to get a record lock of the requested type on
 * the entire file (l_whence = SEEK_SET, l_start = 0, l_len = 0).
 */
/* ARGSUSED */
int
sys_flock(struct lwp *l, const struct sys_flock_args *uap, register_t *retval)
{
	/* {
		syscallarg(int)	fd;
		syscallarg(int)	how;
	} */
	int fd, how, error;
	struct file *fp = NULL;
	int (*fo_advlock)(struct file *, void *, int, struct flock *, int);
	struct flock lf;

	fd = SCARG(uap, fd);
	how = SCARG(uap, how);

	if ((fp = fd_getfile(fd)) == NULL) {
		error = SET_ERROR(EBADF);
		goto out;
	}
	if ((fo_advlock = fp->f_ops->fo_advlock) == NULL) {
		KASSERT((atomic_load_relaxed(&fp->f_flag) & FHASLOCK) == 0);
		error = SET_ERROR(EOPNOTSUPP);
		goto out;
	}

	lf.l_whence = SEEK_SET;
	lf.l_start = 0;
	lf.l_len = 0;

	switch (how & ~LOCK_NB) {
	case LOCK_UN:
		lf.l_type = F_UNLCK;
		atomic_and_uint(&fp->f_flag, ~FHASLOCK);
		error = (*fo_advlock)(fp, fp, F_UNLCK, &lf, F_FLOCK);
		goto out;
	case LOCK_EX:
		lf.l_type = F_WRLCK;
		break;
	case LOCK_SH:
		lf.l_type = F_RDLCK;
		break;
	default:
		error = SET_ERROR(EINVAL);
		goto out;
	}

	atomic_or_uint(&fp->f_flag, FHASLOCK);
	if (how & LOCK_NB) {
		error = (*fo_advlock)(fp, fp, F_SETLK, &lf, F_FLOCK);
	} else {
		error = (*fo_advlock)(fp, fp, F_SETLK, &lf, F_FLOCK|F_WAIT);
	}
out:	if (fp)
		fd_putfile(fd);
	return error;
}

int
do_posix_fadvise(int fd, off_t offset, off_t len, int advice)
{
	file_t *fp;
	int error;

	if ((fp = fd_getfile(fd)) == NULL)
		return SET_ERROR(EBADF);
	if (fp->f_ops->fo_posix_fadvise == NULL) {
		error = SET_ERROR(EOPNOTSUPP);
	} else {
		error = (*fp->f_ops->fo_posix_fadvise)(fp, offset, len,
		    advice);
	}
	fd_putfile(fd);
	return error;
}

int
sys___posix_fadvise50(struct lwp *l,
		      const struct sys___posix_fadvise50_args *uap,
		      register_t *retval)
{
	/* {
		syscallarg(int) fd;
		syscallarg(int) pad;
		syscallarg(off_t) offset;
		syscallarg(off_t) len;
		syscallarg(int) advice;
	} */

	*retval = do_posix_fadvise(SCARG(uap, fd), SCARG(uap, offset),
	    SCARG(uap, len), SCARG(uap, advice));

	return 0;
}

int
sys_pipe(struct lwp *l, const void *v, register_t *retval)
{
	int fd[2], error;

	if ((error = pipe1(l, fd, 0)) != 0)
		return error;

	retval[0] = fd[0];
	retval[1] = fd[1];

	return 0;
}

int
sys_pipe2(struct lwp *l, const struct sys_pipe2_args *uap, register_t *retval)
{
	/* {
		syscallarg(int[2]) fildes;
		syscallarg(int) flags;
	} */
	int fd[2], error;

	if ((error = pipe1(l, fd, SCARG(uap, flags))) != 0)
		return error;

	if ((error = copyout(fd, SCARG(uap, fildes), sizeof(fd))) != 0)
		return error;
	retval[0] = 0;
	return 0;
}
