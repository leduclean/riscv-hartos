#include <stddef.h>
#include <stdint.h>

#include <lib/err.h>
#include <lib/minmax.h>
#include <lib/string.h>

#include <drivers/console.h>
#include <drivers/uart.h>

#include <arch/cpu.h>
#include <kernel/file.h>
#include <kernel/inode.h>
#include <kernel/mmap.h>
#include <kernel/scheduler.h>
#include <kernel/syscall.h>
#include <kernel/task.h>
#include <kernel/vpages.h>
#include <user/kinterface.h>

int sys_open(const char *path, unsigned long flags)
{
	char kernel_path[FS_MAX_PATH];

	task_t *active = task_active();
	int res = vpage_copyinstr(active->mm->root, kernel_path, path,
				  FS_MAX_PATH);
	if (res < 0) {
		return res;
	}

	struct file *f = file_open(kernel_path, flags);
	if (IS_ERR(f)) {
		return PTR_ERR(f);
	}

	int fd = task_give_fd(active, f);
	if (fd < 0) {
		file_put(f);
	}

	return fd;
}

ssize_t sys_write(int fd, const char *ubuf, size_t count)
{
	task_t *active = task_active();
	struct file *f = task_get_fd(active, fd);
	if (!f) {
		return -EBADF;
	}

	// Bounce through kbuf: the file layer only sees kernel memory, and the
	// user copy happens with no inode lock held (mm->lock -> inode->m).
	char kbuf[SYS_BUFFER_SIZE];
	size_t done = 0;
	while (done < count) {
		size_t n = MIN(count - done, sizeof(kbuf));
		int err = mm_copyin(active->mm, kbuf, ubuf + done, n);
		if (err < 0) {
			return done ? (ssize_t)done : err;
		}

		ssize_t res = file_write(f, kbuf, n);
		if (res <= 0) {
			return done ? (ssize_t)done : res;
		}

		done += res;
		if ((size_t)res < n) {
			break;
		}
	}

	return done;
}

ssize_t sys_read(int fd, char *ubuf, size_t count)
{
	task_t *active = task_active();
	struct file *f = task_get_fd(active, fd);
	if (!f) {
		return -EBADF;
	}

	// See sys_write().
	char kbuf[SYS_BUFFER_SIZE];
	size_t done = 0;
	while (done < count) {
		size_t n = MIN(count - done, sizeof(kbuf));
		ssize_t res = file_read(f, kbuf, n);
		if (res <= 0) {
			return done ? (ssize_t)done : res;
		}

		int err = mm_copyout(active->mm, ubuf + done, kbuf, res);
		if (err < 0) {
			return done ? (ssize_t)done : err;
		}

		done += res;
		if ((size_t)res < n) {
			break;
		}
	}

	return done;
}

int sys_close(int fd)
{
	task_t *active = task_active();
	return task_release_fd(active, fd);
}

int64_t sys_seek(int fd, int64_t offset, int whence)
{
	task_t *active = task_active();
	struct file *f = task_get_fd(active, fd);
	if (!f) {
		return -EBADF;
	}

	return file_seek(f, offset, whence);
}

int sys_dup2(int fildes, int fildes2)
{
	task_t *active = task_active();
	return task_dup_fd(active, fildes, fildes2);
}

int sys_pipe(int fildes[2])
{
	int res;
	task_t *active = task_active();

	struct file *files[2];
	res = file_pipe(files);
	if (res < 0) {
		return res;
	}

	int kfildes[2];
	kfildes[0] = task_give_fd(active, files[0]);
	if (kfildes[0] < 0) {
		return res;
	}

	kfildes[1] = task_give_fd(active, files[1]);
	if (kfildes[1] < 0) {
		return res;
	}

	return mm_copyout(active->mm, fildes, kfildes, sizeof(kfildes));
}
