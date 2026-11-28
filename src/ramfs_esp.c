/* SPDX-License-Identifier: MIT */
/*
 * espux - a RAM disk for ESP-IDF, see espux_ramfs.h: for temporary files
 * (HTTP answers...) which need not wear the flash out. It is a VFS, so
 * that the application's POSIX file calls work unchanged.
 *
 * Up to RAMFS_FILES files with flat names, lost at restart. Their data
 * is in PSRAM when there is some, else in the internal heap, and grows
 * as written.
 */
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "espux_ramfs.h"
#if UX_ESP_IDF
#include "esp_vfs.h"
#include "esp_heap_caps.h"

#define RAMFS_FILES 16
#define RAMFS_FDS   8
#define RAMFS_NAME  32

static struct rf {
	char name[RAMFS_NAME + 1];   /* "" when free */
	uint8_t *data;
	size_t size, cap;
	uint8_t users;               /* open descriptors */
} rf[RAMFS_FILES];

static struct {
	struct rf *f;                /* NULL when free */
	size_t pos;
	int flags;
} fds[RAMFS_FDS];

static struct {
	DIR dir;                     /* first, cast back from DIR * */
	int idx, used;
	struct dirent de;
} rdir;

/* the file of path "/name", NULL if none; *bad for an invalid name */
static struct rf *rf_find(const char *path, int *bad)
{
	int i;

	if (*path == '/')
		path++;
	*bad = !*path || strchr(path, '/') || strlen(path) > RAMFS_NAME;
	if (*bad)
		return NULL;
	for (i = 0; i < RAMFS_FILES; i++)
		if (*rf[i].name && !strcasecmp(rf[i].name, path))
			return &rf[i];
	return NULL;
}

/* the name in a path "/name" */
static int rf_name_of(const char *path)
{
	return *path == '/';
}

static uint32_t rf_caps(void)
{
	return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) ? MALLOC_CAP_SPIRAM :
	       MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL;
}

static void rf_free(struct rf *f)
{
	heap_caps_free(f->data);
	f->data = NULL;
	f->size = f->cap = 0;
}

static int r_open(const char *path, int flags, int mode)
{
	struct rf *f;
	int bad, i, fd;

	(void)mode;
	f = rf_find(path, &bad);
	if (bad) {
		errno = *path && path[1] && strlen(path) > RAMFS_NAME + 1 ? ENAMETOOLONG : ENOENT;
		return -1;
	}
	for (fd = 0; fd < RAMFS_FDS && fds[fd].f; fd++)
		;
	if (fd == RAMFS_FDS) {
		errno = ENFILE;
		return -1;
	}
	if (!f) {
		if (!(flags & O_CREAT)) {
			errno = ENOENT;
			return -1;
		}
		for (i = 0; i < RAMFS_FILES && *rf[i].name; i++)
			;
		if (i == RAMFS_FILES) {
			errno = ENOSPC;
			return -1;
		}
		f = &rf[i];
		strcpy(f->name, path + rf_name_of(path));
	} else if (flags & O_TRUNC)
		rf_free(f);
	f->users++;
	fds[fd].f = f;
	fds[fd].pos = 0;
	fds[fd].flags = flags;
	return fd;
}

static ssize_t r_read(int fd, void *buf, size_t len)
{
	struct rf *f = fds[fd].f;

	if (!f) {
		errno = EBADF;
		return -1;
	}
	if (fds[fd].pos >= f->size)
		return 0;
	if (len > f->size - fds[fd].pos)
		len = f->size - fds[fd].pos;
	memcpy(buf, f->data + fds[fd].pos, len);
	fds[fd].pos += len;
	return len;
}

static ssize_t r_write(int fd, const void *buf, size_t len)
{
	struct rf *f = fds[fd].f;
	size_t end, cap;
	uint8_t *p;

	if (!f || (fds[fd].flags & O_ACCMODE) == O_RDONLY) {
		errno = EBADF;
		return -1;
	}
	if (fds[fd].flags & O_APPEND)
		fds[fd].pos = f->size;
	end = fds[fd].pos + len;
	if (end > f->cap) {
		/* by half again, at least 4 kB, to limit the copies */
		cap = f->cap + f->cap / 2;
		cap = (cap > end ? cap : end) + 4095;
		cap &= ~(size_t)4095;
		p = heap_caps_realloc(f->data, cap, rf_caps());
		if (!p) {
			cap = end;
			p = heap_caps_realloc(f->data, cap, rf_caps());
		}
		if (!p) {
			errno = ENOSPC;
			return -1;
		}
		f->data = p;
		f->cap = cap;
	}
	if (fds[fd].pos > f->size)
		memset(f->data + f->size, 0, fds[fd].pos - f->size);
	memcpy(f->data + fds[fd].pos, buf, len);
	fds[fd].pos = end;
	if (end > f->size)
		f->size = end;
	return len;
}

static off_t r_lseek(int fd, off_t off, int whence)
{
	struct rf *f = fds[fd].f;
	off_t pos;

	if (!f) {
		errno = EBADF;
		return -1;
	}
	pos = whence == SEEK_SET ? off : whence == SEEK_CUR ? (off_t)fds[fd].pos + off :
	      (off_t)f->size + off;
	if (pos < 0) {
		errno = EINVAL;
		return -1;
	}
	fds[fd].pos = pos;
	return pos;
}

static int r_close(int fd)
{
	struct rf *f = fds[fd].f;

	if (!f) {
		errno = EBADF;
		return -1;
	}
	f->users--;
	fds[fd].f = NULL;
	/* the room kept for growing is given back once the file is closed */
	if (!f->users && f->cap > f->size) {
		uint8_t *p = f->size ? heap_caps_realloc(f->data, f->size, rf_caps()) : NULL;

		if (!f->size)
			rf_free(f);
		else if (p) {
			f->data = p;
			f->cap = f->size;
		}
	}
	return 0;
}

static void rf_stat(struct rf *f, struct stat *st)
{
	memset(st, 0, sizeof(*st));
	st->st_mode = f ? S_IFREG | 0666 : S_IFDIR | 0777;
	st->st_size = f ? (off_t)f->size : 0;
}

static int r_fstat(int fd, struct stat *st)
{
	if (!fds[fd].f) {
		errno = EBADF;
		return -1;
	}
	rf_stat(fds[fd].f, st);
	return 0;
}

static int r_stat(const char *path, struct stat *st)
{
	struct rf *f;
	int bad;

	if (!*path || !strcmp(path, "/")) {
		rf_stat(NULL, st);
		return 0;
	}
	f = rf_find(path, &bad);
	if (!f) {
		errno = ENOENT;
		return -1;
	}
	rf_stat(f, st);
	return 0;
}

static int r_unlink(const char *path)
{
	struct rf *f;
	int bad;

	f = rf_find(path, &bad);
	if (!f) {
		errno = ENOENT;
		return -1;
	}
	if (f->users) {
		errno = EBUSY;
		return -1;
	}
	rf_free(f);
	*f->name = 0;
	return 0;
}

static int r_rename(const char *from, const char *to)
{
	struct rf *f, *t;
	int bad;

	f = rf_find(from, &bad);
	if (!f) {
		errno = ENOENT;
		return -1;
	}
	t = rf_find(to, &bad);
	if (bad) {
		errno = EINVAL;
		return -1;
	}
	if (t == f)
		return 0;
	if (t && r_unlink(to))
		return -1;
	strcpy(f->name, to + rf_name_of(to));
	return 0;
}

static DIR *r_opendir(const char *path)
{
	if ((*path && strcmp(path, "/")) || rdir.used) {
		errno = *path && strcmp(path, "/") ? ENOENT : ENFILE;
		return NULL;
	}
	rdir.used = 1;
	rdir.idx = 0;
	return &rdir.dir;
}

static struct dirent *r_readdir(DIR *d)
{
	(void)d;
	while (rdir.idx < RAMFS_FILES) {
		struct rf *f = &rf[rdir.idx++];

		if (!*f->name)
			continue;
		memset(&rdir.de, 0, sizeof(rdir.de));
		strlcpy(rdir.de.d_name, f->name, sizeof(rdir.de.d_name));
		rdir.de.d_type = DT_REG;
		return &rdir.de;
	}
	return NULL;
}

static int r_closedir(DIR *d)
{
	(void)d;
	rdir.used = 0;
	return 0;
}

ux_err_t ux_ramfs_mount(const char *path)
{
	static const esp_vfs_t vfs = {
		.flags = ESP_VFS_FLAG_DEFAULT,
		.open = r_open,
		.read = r_read,
		.write = r_write,
		.lseek = r_lseek,
		.close = r_close,
		.fstat = r_fstat,
		.stat = r_stat,
		.unlink = r_unlink,
		.rename = r_rename,
		.opendir = r_opendir,
		.readdir = r_readdir,
		.closedir = r_closedir,
	};

	return esp_vfs_register(path, &vfs, NULL) == ESP_OK ? UX_OK : UX_EBUSY;
}

void ux_ramfs_usage(int *files, long *bytes, long *avail)
{
	int i;

	*files = 0;
	*bytes = 0;
	for (i = 0; i < RAMFS_FILES; i++)
		if (*rf[i].name) {
			(*files)++;
			*bytes += rf[i].cap;
		}
	if (avail)
		*avail = heap_caps_get_free_size(rf_caps());
}
#endif
