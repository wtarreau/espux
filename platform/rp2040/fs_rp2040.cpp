/* SPDX-License-Identifier: MIT */
/*
 * espux - files on the RP2040 (arduino-pico), see espux_fs.h and
 * espux_storage.h: the core's LittleFS, on the flash space which the
 * board's "Flash Size" setting leaves to the file system, seen under the
 * path given to ux_flash_mount(). No SD card.
 *
 * The core's file calls are not made for several tasks at once: every
 * call takes a recursive FreeRTOS mutex. The strings kept across
 * restarts (ux_kv_*) are "ns/key=value" lines in the hidden file
 * /.espux_kv, rewritten whole, as on the Wio.
 */
#include <Arduino.h>
#include <LittleFS.h>
#include <FreeRTOS.h>
#include <semphr.h>
#include <errno.h>
#include <string.h>
#include "espux_fs.h"
#include "espux_storage.h"
#include "espux_sys.h"

#define MPATH 16
#define LPATH 128               /* LittleFS paths */

static char flash_at[MPATH];    /* "" until mounted */
static int mounted;
static SemaphoreHandle_t fs_mtx;

static void lock(void)
{
	if (!fs_mtx)
		fs_mtx = xSemaphoreCreateRecursiveMutex();
	xSemaphoreTakeRecursive(fs_mtx, portMAX_DELAY);
}

static void unlock(void)
{
	xSemaphoreGiveRecursive(fs_mtx);
}

/* ---- the flash ---- */

ux_err_t ux_flash_mount(const char *path, const char *label, int max_files)
{
	(void)label;
	(void)max_files;
	if (strlen(path) >= MPATH)
		return UX_EINVAL;
	lock();
	/* formatted when it cannot be mounted (a blank flash) */
	if (!mounted)
		mounted = LittleFS.begin();
	if (mounted)
		strcpy(flash_at, path);
	unlock();
	return mounted ? UX_OK : UX_EIO;
}

ux_err_t ux_flash_info(const char *label, long *total_kb, long *used_kb)
{
	FSInfo i;
	int ok;

	(void)label;
	lock();
	ok = mounted && LittleFS.info(i);
	unlock();
	if (!ok)
		return UX_ENOENT;
	*total_kb = i.totalBytes >> 10;
	*used_kb = i.usedBytes >> 10;
	return UX_OK;
}

int ux_flash_flat(void)
{
	return 0;
}

/* ---- paths ---- */

/* the LittleFS path ("/rest") of path into buf, 0; -1 with errno set */
static int map(const char *path, char *buf)
{
	int n = strlen(flash_at);

	if (!mounted || !n || strncmp(path, flash_at, n) || (path[n] && path[n] != '/')) {
		errno = mounted ? ENOENT : ENODEV;
		return -1;
	}
	path += n;
	if (strlen(path) + 2 > LPATH) {
		errno = ENAMETOOLONG;
		return -1;
	}
	strcpy(buf, *path ? path : "/");
	return 0;
}

/* 1 a directory, 0 a file, -1 nothing there (lock held) */
static int kind(const char *lp)
{
	FSStat st;

	if (!strcmp(lp, "/"))
		return 1;
	if (!LittleFS.stat(lp, &st))
		return -1;
	return st.isDir ? 1 : 0;
}

/* ---- files ---- */

static File files[UX_FS_FILES];
static uint8_t used[UX_FS_FILES];

static File *get(int fd)
{
	if (fd < 0 || fd >= UX_FS_FILES || !used[fd]) {
		errno = EBADF;
		return NULL;
	}
	return &files[fd];
}

int ux_open(const char *path, int flags, int mode)
{
	char lp[LPATH];
	const char *m;
	int fd, k, acc = flags & O_ACCMODE;
	File f;

	(void)mode;
	lock();
	if (map(path, lp) < 0)
		goto fail;
	for (fd = 0; fd < UX_FS_FILES && used[fd]; fd++)
		;
	if (fd == UX_FS_FILES) {
		errno = EMFILE;
		goto fail;
	}
	k = kind(lp);
	if (k == 1) {
		errno = EISDIR;
		goto fail;
	}
	if (k < 0 && !(flags & O_CREAT)) {
		errno = ENOENT;
		goto fail;
	}
	if (k == 0 && (flags & O_CREAT) && (flags & O_EXCL)) {
		errno = EEXIST;
		goto fail;
	}
	/* the C modes: "w" truncates or creates, "r+" keeps the content */
	if (acc == O_RDONLY)
		m = "r";
	else if (flags & O_APPEND)
		m = acc == O_RDWR ? "a+" : "a";
	else if ((flags & O_TRUNC) || k < 0)
		m = acc == O_RDWR ? "w+" : "w";
	else
		m = "r+";
	f = LittleFS.open(lp, m);
	if (!f) {
		errno = EIO;
		goto fail;
	}
	files[fd] = f;
	used[fd] = 1;
	unlock();
	return fd;
fail:
	unlock();
	return -1;
}

int ux_read(int fd, void *buf, int len)
{
	File *f;
	int n = -1;

	lock();
	if ((f = get(fd)))
		n = f->read((uint8_t *)buf, len);
	unlock();
	return n < 0 ? -1 : n;
}

int ux_write(int fd, const void *buf, int len)
{
	File *f;
	int n = -1;

	lock();
	if ((f = get(fd))) {
		n = f->write((const uint8_t *)buf, len);
		if (n < len && !n) {
			errno = ENOSPC;
			n = -1;
		}
	}
	unlock();
	return n;
}

long ux_lseek(int fd, long off, int whence)
{
	File *f;
	long r = -1;

	lock();
	if ((f = get(fd))) {
		SeekMode m = whence == SEEK_CUR ? SeekCur : whence == SEEK_END ? SeekEnd : SeekSet;

		if (f->seek(off, m))
			r = f->position();
		else
			errno = EINVAL;
	}
	unlock();
	return r;
}

int ux_close(int fd)
{
	File *f;

	lock();
	if (!(f = get(fd))) {
		unlock();
		return -1;
	}
	f->close();
	files[fd] = File();
	used[fd] = 0;
	unlock();
	return 0;
}

int ux_unlink(const char *path)
{
	char lp[LPATH];
	int r = -1, k;

	lock();
	if (map(path, lp) == 0) {
		k = kind(lp);
		if (k < 0)
			errno = ENOENT;
		else if (k == 1)
			errno = EISDIR;
		else if (!LittleFS.remove(lp))
			errno = EIO;
		else
			r = 0;
	}
	unlock();
	return r;
}

int ux_rmdir(const char *path)
{
	char lp[LPATH];
	int r = -1, k;

	lock();
	if (map(path, lp) == 0) {
		k = kind(lp);
		if (k < 0)
			errno = ENOENT;
		else if (k == 0)
			errno = ENOTDIR;
		else if (!strcmp(lp, "/") || !LittleFS.rmdir(lp))
			errno = ENOTEMPTY;
		else
			r = 0;
	}
	unlock();
	return r;
}

int ux_mkdir(const char *path, int mode)
{
	char lp[LPATH];
	int r = -1;

	(void)mode;
	lock();
	if (map(path, lp) == 0) {
		if (kind(lp) >= 0)
			errno = EEXIST;
		else if (!LittleFS.mkdir(lp))
			errno = ENOENT;
		else
			r = 0;
	}
	unlock();
	return r;
}

int ux_rename(const char *from, const char *to)
{
	char a[LPATH], b[LPATH];
	int r = -1;

	lock();
	if (map(from, a) == 0 && map(to, b) == 0) {
		if (kind(a) < 0)
			errno = ENOENT;
		else if (!LittleFS.rename(a, b))
			errno = EIO;
		else
			r = 0;
	}
	unlock();
	return r;
}

int ux_stat(const char *path, struct stat *st)
{
	char lp[LPATH];
	FSStat fst;
	int r = -1;

	lock();
	if (map(path, lp) == 0) {
		memset(st, 0, sizeof(*st));
		if (!strcmp(lp, "/")) {
			st->st_mode = S_IFDIR | 0755;
			r = 0;
		} else if (LittleFS.stat(lp, &fst)) {
			st->st_mode = fst.isDir ? S_IFDIR | 0755 : S_IFREG | 0644;
			st->st_size = fst.isDir ? 0 : fst.size;
			st->st_mtime = fst.ctime;
			r = 0;
		} else
			errno = ENOENT;
	}
	unlock();
	return r;
}

struct ux_dir {
	Dir d;
	char name[LPATH];
};

ux_dir_t *ux_opendir(const char *path)
{
	char lp[LPATH];
	ux_dir_t *d = NULL;

	lock();
	if (map(path, lp) == 0) {
		if (kind(lp) != 1)
			errno = kind(lp) < 0 ? ENOENT : ENOTDIR;
		else if (!(d = new ux_dir))
			errno = ENOMEM;
		else
			d->d = LittleFS.openDir(lp);
	}
	unlock();
	return d;
}

const char *ux_readdir(ux_dir_t *d)
{
	const char *r = NULL;

	lock();
	if (d->d.next()) {
		String n = d->d.fileName();

		strncpy(d->name, n.c_str(), sizeof(d->name) - 1);
		d->name[sizeof(d->name) - 1] = 0;
		r = d->name;
	}
	unlock();
	return r;
}

int ux_closedir(ux_dir_t *d)
{
	lock();
	delete d;
	unlock();
	return 0;
}

/* ---- strings kept across restarts ---- */

#define KV_FILE "/.espux_kv"
#define KV_MAX  2048

static char kv[KV_MAX];

/* the file into kv (terminated), its length; -1 without the flash */
static int kv_load(void)
{
	File f;
	int n = 0;

	if (!mounted)
		return -1;
	f = LittleFS.open(KV_FILE, "r");
	if (f) {
		n = f.read((uint8_t *)kv, KV_MAX - 1);
		f.close();
		if (n < 0)
			n = 0;
	}
	kv[n] = 0;
	return n;
}

static ux_err_t kv_save(int n)
{
	File f = LittleFS.open(KV_FILE, "w");
	int w;

	if (!f)
		return UX_EIO;
	w = f.write((const uint8_t *)kv, n);
	f.close();
	return w == n ? UX_OK : UX_EIO;
}

/* a line "ns/..." (key NULL) or "ns/key=": does l start with it */
static int kv_match(const char *l, const char *ns, const char *key)
{
	int nl = strlen(ns), kl;

	if (strncmp(l, ns, nl) || l[nl] != '/')
		return 0;
	if (!key)
		return 1;
	kl = strlen(key);
	return !strncmp(l + nl + 1, key, kl) && l[nl + 1 + kl] == '=';
}

/* the length of the line at l, with its LF */
static int kv_len(const char *l)
{
	const char *e = strchr(l, '\n');

	return e ? e + 1 - l : (int)strlen(l);
}

/* the lines of ns/key (all of ns if key is NULL) removed from kv (n
 * bytes): the new length, *found set if any
 */
static int kv_cut(int n, const char *ns, const char *key, int *found)
{
	char *l = kv;
	int len;

	*found = 0;
	while (*l) {
		len = kv_len(l);
		if (kv_match(l, ns, key)) {
			memmove(l, l + len, n - (l - kv) - len + 1);
			n -= len;
			*found = 1;
		} else
			l += len;
	}
	return n;
}

ux_err_t ux_kv_get(const char *ns, const char *key, char *buf, int size)
{
	ux_err_t r = UX_ENOENT;
	char *l;
	int vl;

	lock();
	if (kv_load() >= 0) {
		for (l = kv; *l; l += kv_len(l)) {
			if (!kv_match(l, ns, key))
				continue;
			l += strlen(ns) + strlen(key) + 2;
			vl = strcspn(l, "\n");
			if (vl >= size)
				r = UX_E2BIG;
			else {
				memcpy(buf, l, vl);
				buf[vl] = 0;
				r = UX_OK;
			}
			break;
		}
	}
	unlock();
	return r;
}

ux_err_t ux_kv_set(const char *ns, const char *key, const char *val)
{
	int n, found, nl = strlen(ns), kl = strlen(key), vl = strlen(val);
	ux_err_t r = UX_EIO;

	if (nl > 15 || kl > 15 || strchr(val, '\n') || strchr(ns, '/'))
		return UX_EINVAL;
	lock();
	n = kv_load();
	if (n >= 0) {
		n = kv_cut(n, ns, key, &found);
		if (n + nl + kl + vl + 3 >= KV_MAX)
			r = UX_E2BIG;
		else {
			n += sprintf(kv + n, "%s/%s=%s\n", ns, key, val);
			r = kv_save(n);
		}
	}
	unlock();
	return r;
}

ux_err_t ux_kv_del(const char *ns, const char *key)
{
	ux_err_t r = UX_EIO;
	int n, found;

	lock();
	n = kv_load();
	if (n >= 0) {
		n = kv_cut(n, ns, key, &found);
		r = found ? kv_save(n) : UX_ENOENT;
	}
	unlock();
	return r;
}

/* the line l (namespace of nl characters) is the first of its namespace
 * in buf
 */
static int kv_first_ns(const char *buf, const char *l, int nl)
{
	const char *p;

	for (p = buf; p < l; p += kv_len(p))
		if (!strncmp(p, l, nl + 1))
			return 0;
	return 1;
}

int ux_kv_list(const char *ns, int (*cb)(void *arg, const char *key), void *arg)
{
	static char copy[KV_MAX];
	char key[16], *l;
	int nl = ns ? strlen(ns) : 0, n = 0, kl;

	/* a copy: cb() may read values meanwhile */
	lock();
	if (kv_load() < 0) {
		unlock();
		return UX_EIO;
	}
	strcpy(copy, kv);
	unlock();
	for (l = copy; *l; l += kv_len(l)) {
		if (!ns) {
			/* each namespace once */
			kl = strcspn(l, "/\n");
			if (l[kl] != '/' || kl > 15 || !kv_first_ns(copy, l, kl))
				continue;
			memcpy(key, l, kl);
		} else {
			if (!kv_match(l, ns, NULL))
				continue;
			kl = strcspn(l + nl + 1, "=\n");
			if (kl > 15)
				continue;
			memcpy(key, l + nl + 1, kl);
		}
		key[kl] = 0;
		n++;
		if (cb(arg, key))
			break;
	}
	return n;
}
