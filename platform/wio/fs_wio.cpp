/* SPDX-License-Identifier: MIT */
/*
 * espux - files and storage on the Wio Terminal, see espux_fs.h and
 * espux_storage.h: FatFs (Seeed's) on the 4 MB QSPI flash and on the
 * microSD card, reached through the paths the application gave.
 *
 * FatFs is built without reentrancy: with UX_WIO_RTOS (an application
 * whose tasks share the files), every call takes a recursive FreeRTOS
 * mutex.
 */
#include <Arduino.h>
#include <SPI.h>
#include <Seeed_FS.h>
#include "SD/Seeed_SD.h"
#include <Seeed_SFUD.h>
#include <errno.h>
#include <string.h>
#if UX_WIO_RTOS
#include <Seeed_Arduino_FreeRTOS.h>
#endif
#include "espux_fs.h"
#include "espux_storage.h"
#include "espux_sys.h"

#define MPATH 16

static char flash_at[MPATH], sd_at[MPATH];      /* "" if not given */
static int flash_drv = -1, sd_drv = -1;         /* FatFs drives, -1 if none */

#if UX_WIO_RTOS
static SemaphoreHandle_t fs_mtx;

static void lock(void)
{
	if (!fs_mtx)
		fs_mtx = xSemaphoreCreateRecursiveMutex();
	if (fs_mtx)
		xSemaphoreTakeRecursive(fs_mtx, portMAX_DELAY);
}

static void unlock(void)
{
	if (fs_mtx)
		xSemaphoreGiveRecursive(fs_mtx);
}
#else
static void lock(void) { }
static void unlock(void) { }
#endif

/* ---- storage ---- */

ux_err_t ux_flash_mount(const char *path, const char *label, int max_files)
{
	BYTE d;

	(void)label;
	(void)max_files;
	if (strlen(path) >= MPATH)
		return UX_EINVAL;
	lock();
	/* SFUD takes the first free FatFs drive, formatted if needed */
	if (flash_drv < 0 && ff_diskio_get_drive(&d) == 0 && SFUD.begin(104000000UL))
		flash_drv = d;
	if (flash_drv >= 0)
		strcpy(flash_at, path);
	unlock();
	return flash_drv >= 0 ? UX_OK : UX_EIO;
}

/* the size and use of drive drv in kB */
static ux_err_t drive_df(int drv, long *total_kb, long *used_kb)
{
	char p[4] = { (char)('0' + drv), ':', 0 };
	FATFS *fs;
	DWORD nfree;
	ux_err_t r = UX_EIO;

	if (drv < 0)
		return UX_ENOENT;
	lock();
	if (f_getfree(p, &nfree, &fs) == FR_OK) {
		*total_kb = (long)((fs->n_fatent - 2) * fs->csize / 2);
		*used_kb = *total_kb - (long)(nfree * fs->csize / 2);
		r = UX_OK;
	}
	unlock();
	return r;
}

ux_err_t ux_flash_info(const char *label, long *total_kb, long *used_kb)
{
	(void)label;
	return drive_df(flash_drv, total_kb, used_kb);
}

int ux_flash_flat(void)
{
	return 0;
}

ux_err_t ux_sd_init(const char *path, int max_files, const struct ux_sd_cfg *cfg)
{
	(void)max_files;
	(void)cfg;
	if (strlen(path) >= MPATH)
		return UX_EINVAL;
	strcpy(sd_at, path);
	return UX_OK;
}

ux_err_t ux_sd_check(void)
{
	BYTE d;
	ux_err_t r = UX_OK;

	if (!*sd_at)
		return UX_ENOENT;
	lock();
	if (sd_drv < 0) {
		if (ff_diskio_get_drive(&d) == 0 && SD.begin(SDCARD_SS_PIN, SDCARD_SPI, 4000000UL))
			sd_drv = d;
		else
			r = UX_ENOENT;
	}
	unlock();
	return r;
}

ux_err_t ux_sd_unmount(void)
{
	ux_err_t r = UX_ENOENT;

	lock();
	if (sd_drv >= 0) {
		SD.end();
		sd_drv = -1;
		r = UX_OK;
	}
	unlock();
	return r;
}

void ux_sd_error(int err)
{
	if (err == EIO || err == ENODEV)
		ux_sd_unmount();
}

ux_err_t ux_sd_info(struct ux_sd_info *i)
{
	sdcard_type_t t;

	if (ux_sd_check())
		return UX_ENOENT;
	memset(i, 0, sizeof(*i));
	lock();
	t = SD.cardType();
	i->type = t == CARD_MMC ? "MMC" : t == CARD_SDHC ? "SDHC/SDXC" : "SDSC";
	i->mb = (unsigned long)(SD.cardSize() >> 20);
	unlock();
	return UX_OK;
}

ux_err_t ux_sd_df(long *total_kb, long *used_kb)
{
	if (ux_sd_check())
		return UX_ENOENT;
	return drive_df(sd_drv, total_kb, used_kb);
}

/* ---- paths ---- */

/* rest of path after the mount point at, NULL if not below it */
static const char *below(const char *path, const char *at)
{
	int n = strlen(at);

	if (!n || strncmp(path, at, n) || (path[n] && path[n] != '/'))
		return NULL;
	return path[n] ? path + n + 1 : "";
}

/* the FatFs path "N:/rest" of path into buf (lock held); its drive, or
 * -1 with errno set. *top: 1 at the drive's root.
 */
static int map(const char *path, char *buf, int size, int *top)
{
	const char *rest;
	int drv;

	if ((rest = below(path, flash_at)))
		drv = flash_drv;
	else if ((rest = below(path, sd_at))) {
		/* the card is mounted when first needed */
		if (sd_drv < 0)
			ux_sd_check();
		drv = sd_drv;
	} else {
		errno = ENOENT;
		return -1;
	}
	if (drv < 0) {
		errno = ENODEV;
		return -1;
	}
	if ((int)strlen(rest) + 4 > size) {
		errno = ENAMETOOLONG;
		return -1;
	}
	buf[0] = '0' + drv;
	buf[1] = ':';
	buf[2] = '/';
	strcpy(buf + 3, rest);
	if (top)
		*top = !*rest;
	return drv;
}

/* errno from a FatFs result; the card is mounted again after a disk
 * error on it (probably removed)
 */
static int fail(FRESULT fr, int drv)
{
	switch (fr) {
	case FR_NO_FILE:
	case FR_NO_PATH:
	case FR_INVALID_NAME:   errno = ENOENT; break;
	case FR_DENIED:         errno = EACCES; break;
	case FR_EXIST:          errno = EEXIST; break;
	case FR_WRITE_PROTECTED: errno = EROFS; break;
	case FR_TOO_MANY_OPEN_FILES: errno = EMFILE; break;
	case FR_NOT_ENOUGH_CORE: errno = ENOMEM; break;
	default:                errno = EIO;
	}
	if (errno == EIO && drv >= 0 && drv == sd_drv) {
		SD.end();
		sd_drv = -1;
	}
	return -1;
}

/* ---- files ---- */

static struct ufile {
	FIL fil;
	int drv;                /* -1: free */
} *files[UX_FS_FILES];

static struct ufile *get(int fd)
{
	if (fd < 0 || fd >= UX_FS_FILES || !files[fd]) {
		errno = EBADF;
		return NULL;
	}
	return files[fd];
}

int ux_open(const char *path, int flags, int mode)
{
	char p[300];
	struct ufile *f;
	BYTE m;
	FRESULT fr;
	int fd, drv;

	(void)mode;
	switch (flags & O_ACCMODE) {
	case O_RDONLY: m = FA_READ; break;
	case O_WRONLY: m = FA_WRITE; break;
	default:       m = FA_READ | FA_WRITE;
	}
	if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL))
		m |= FA_CREATE_NEW;
	else if ((flags & (O_CREAT | O_TRUNC)) == (O_CREAT | O_TRUNC))
		m |= FA_CREATE_ALWAYS;
	else if (flags & O_APPEND)
		m |= FA_OPEN_APPEND;
	else if (flags & O_CREAT)
		m |= FA_OPEN_ALWAYS;
	lock();
	for (fd = 0; fd < UX_FS_FILES && files[fd]; fd++)
		;
	if (fd == UX_FS_FILES) {
		unlock();
		errno = EMFILE;
		return -1;
	}
	drv = map(path, p, sizeof(p), NULL);
	f = drv < 0 ? NULL : (struct ufile *)malloc(sizeof(*f));
	if (!f) {
		if (drv >= 0)
			errno = ENOMEM;
		unlock();
		return -1;
	}
	fr = f_open(&f->fil, p, m);
	if (fr == FR_OK && (flags & O_TRUNC) && !(m & FA_CREATE_ALWAYS))
		fr = f_truncate(&f->fil);
	if (fr != FR_OK) {
		free(f);
		fail(fr, drv);
		unlock();
		return -1;
	}
	f->drv = drv;
	files[fd] = f;
	unlock();
	return fd;
}

int ux_read(int fd, void *buf, int len)
{
	struct ufile *f;
	UINT n = 0;
	FRESULT fr;

	lock();
	f = get(fd);
	fr = f ? f_read(&f->fil, buf, len, &n) : FR_INVALID_OBJECT;
	unlock();
	if (!f)
		return -1;
	return fr == FR_OK ? (int)n : fail(fr, f->drv);
}

int ux_write(int fd, const void *buf, int len)
{
	struct ufile *f;
	UINT n = 0;
	FRESULT fr;

	lock();
	f = get(fd);
	fr = f ? f_write(&f->fil, buf, len, &n) : FR_INVALID_OBJECT;
	unlock();
	if (!f)
		return -1;
	if (fr != FR_OK)
		return fail(fr, f->drv);
	if (!n && len) {
		errno = ENOSPC;
		return -1;
	}
	return n;
}

long ux_lseek(int fd, long off, int whence)
{
	struct ufile *f;
	long pos = -1;

	lock();
	f = get(fd);
	if (f) {
		pos = whence == SEEK_SET ? off : whence == SEEK_CUR ? (long)f_tell(&f->fil) + off :
		      (long)f_size(&f->fil) + off;
		if (pos < 0) {
			errno = EINVAL;
			pos = -1;
		} else if (f_lseek(&f->fil, pos) != FR_OK) {
			errno = EIO;
			pos = -1;
		}
	}
	unlock();
	return pos;
}

int ux_close(int fd)
{
	struct ufile *f;
	FRESULT fr;

	lock();
	f = get(fd);
	if (!f) {
		unlock();
		return -1;
	}
	fr = f_close(&f->fil);
	files[fd] = NULL;
	if (fr != FR_OK)
		fail(fr, f->drv);
	free(f);
	unlock();
	return fr == FR_OK ? 0 : -1;
}

/* path as a FatFs path, then op on it: 0 or -1 */
static int path_op(const char *path, int dir_wanted, FRESULT (*op)(const TCHAR *))
{
	char p[300];
	FILINFO fi;
	FRESULT fr;
	int drv, top, r = -1;

	lock();
	drv = map(path, p, sizeof(p), &top);
	if (drv >= 0) {
		if (top) {
			errno = EBUSY;
		} else if (dir_wanted >= 0 && (fr = f_stat(p, &fi)) != FR_OK) {
			fail(fr, drv);
		} else if (dir_wanted >= 0 && !(fi.fattrib & AM_DIR) != !dir_wanted) {
			errno = dir_wanted ? ENOTDIR : EISDIR;
		} else if ((fr = op(p)) != FR_OK) {
			fail(fr, drv);
		} else
			r = 0;
	}
	unlock();
	return r;
}

static FRESULT do_mkdir(const TCHAR *p)
{
	return f_mkdir(p);
}

int ux_unlink(const char *path)
{
	return path_op(path, 0, f_unlink);
}

int ux_rmdir(const char *path)
{
	/* FatFs refuses a directory which is not empty */
	return path_op(path, 1, f_unlink);
}

int ux_mkdir(const char *path, int mode)
{
	(void)mode;
	return path_op(path, -1, do_mkdir);
}

int ux_rename(const char *from, const char *to)
{
	char a[300], b[300];
	FRESULT fr;
	int da, db, r = -1;

	lock();
	da = map(from, a, sizeof(a), NULL);
	db = da < 0 ? -1 : map(to, b, sizeof(b), NULL);
	if (da >= 0 && db >= 0) {
		if (da != db) {
			errno = EXDEV;
		} else {
			/* FatFs takes the new name without its drive, and
			 * does not replace an existing file as POSIX does
			 */
			f_unlink(b);
			fr = f_rename(a, b + 2);
			r = fr == FR_OK ? 0 : fail(fr, da);
		}
	}
	unlock();
	return r;
}

int ux_stat(const char *path, struct stat *st)
{
	char p[300];
	FILINFO fi;
	FRESULT fr;
	int drv, top, r = -1;

	memset(st, 0, sizeof(*st));
	lock();
	drv = map(path, p, sizeof(p), &top);
	if (drv >= 0) {
		/* a drive's root cannot be f_stat()ed */
		if (top) {
			st->st_mode = S_IFDIR | 0777;
			r = 0;
		} else if ((fr = f_stat(p, &fi)) == FR_OK) {
			st->st_mode = (fi.fattrib & AM_DIR ? S_IFDIR : S_IFREG) |
			              (fi.fattrib & AM_RDO ? 0555 : 0777);
			st->st_size = fi.fsize;
			r = 0;
		} else
			fail(fr, drv);
	}
	unlock();
	return r;
}

/* ---- directories ---- */

struct ux_dir {
	DIR d;
	FILINFO fi;
	int drv;
};

ux_dir_t *ux_opendir(const char *path)
{
	char p[300];
	ux_dir_t *d;
	FRESULT fr;
	int drv;

	lock();
	drv = map(path, p, sizeof(p), NULL);
	d = drv < 0 ? NULL : (ux_dir_t *)malloc(sizeof(*d));
	if (d) {
		fr = f_opendir(&d->d, p);
		if (fr != FR_OK) {
			free(d);
			d = NULL;
			fail(fr, drv);
		} else
			d->drv = drv;
	} else if (drv >= 0)
		errno = ENOMEM;
	unlock();
	return d;
}

const char *ux_readdir(ux_dir_t *d)
{
	const char *name = NULL;

	lock();
	/* hidden and system entries are left out, as "." and ".." */
	while (f_readdir(&d->d, &d->fi) == FR_OK && d->fi.fname[0]) {
		if (d->fi.fname[0] != '.' && !(d->fi.fattrib & (AM_HID | AM_SYS))) {
			name = d->fi.fname;
			break;
		}
	}
	unlock();
	return name;
}

int ux_closedir(ux_dir_t *d)
{
	lock();
	f_closedir(&d->d);
	unlock();
	free(d);
	return 0;
}

/* ---- strings kept across restarts: "ns/key=value" lines in a hidden
 * file at the flash's root, rewritten whole (it stays small)
 */

#define KV_FILE "/.espux_kv"
#define KV_MAX  1024

/* the file's content into buf (terminated), its length or -1 */
static int kv_load(char *buf, int size)
{
	char p[24];
	FIL f;
	UINT n = 0;

	if (flash_drv < 0)
		return -1;
	p[0] = '0' + flash_drv;
	p[1] = ':';
	strcpy(p + 2, KV_FILE);
	if (f_open(&f, p, FA_READ) != FR_OK) {
		buf[0] = 0;
		return 0;
	}
	f_read(&f, buf, size - 1, &n);
	f_close(&f);
	buf[n] = 0;
	return n;
}

/* the line of ns/key in buf, NULL if none; *len its length with the LF */
static char *kv_find(char *buf, const char *ns, const char *key, int *len)
{
	int nl = strlen(ns), kl = strlen(key);
	char *l, *e;

	for (l = buf; *l; l = e) {
		e = strchr(l, '\n');
		e = e ? e + 1 : l + strlen(l);
		if (!strncmp(l, ns, nl) && l[nl] == '/' && !strncmp(l + nl + 1, key, kl) &&
		    l[nl + 1 + kl] == '=') {
			*len = e - l;
			return l;
		}
	}
	return NULL;
}

ux_err_t ux_kv_get(const char *ns, const char *key, char *buf, int size)
{
	static char kv[KV_MAX];
	ux_err_t r = UX_ENOENT;
	char *l;
	int len, vl;

	lock();
	if (kv_load(kv, sizeof(kv)) >= 0 && (l = kv_find(kv, ns, key, &len))) {
		l += strlen(ns) + strlen(key) + 2;
		vl = strcspn(l, "\n");
		if (vl >= size) {
			r = UX_E2BIG;
		} else {
			memcpy(buf, l, vl);
			buf[vl] = 0;
			r = UX_OK;
		}
	}
	unlock();
	return r;
}

/* buf (n bytes) written as the file */
static ux_err_t kv_save(const char *buf, int n)
{
	char p[24];
	FIL f;
	UINT w;
	ux_err_t r = UX_EIO;

	p[0] = '0' + flash_drv;
	p[1] = ':';
	strcpy(p + 2, KV_FILE);
	if (f_open(&f, p, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
		if (f_write(&f, buf, n, &w) == FR_OK && (int)w == n)
			r = UX_OK;
		f_close(&f);
		f_chmod(p, AM_HID, AM_HID);
	}
	return r;
}

ux_err_t ux_kv_del(const char *ns, const char *key)
{
	static char kv[KV_MAX];
	int n, len, nl = strlen(ns), found = 0;
	ux_err_t r = UX_EIO;
	char *l, *e;

	lock();
	n = kv_load(kv, sizeof(kv));
	if (n >= 0) {
		if (key) {
			if ((l = kv_find(kv, ns, key, &len))) {
				memmove(l, l + len, n - (l - kv) - len + 1);
				n -= len;
				found = 1;
			}
		} else {
			for (l = kv; *l; ) {
				e = strchr(l, '\n');
				len = e ? e + 1 - l : (int)strlen(l);
				if (!strncmp(l, ns, nl) && l[nl] == '/') {
					memmove(l, l + len, n - (l - kv) - len + 1);
					n -= len;
					found = 1;
				} else
					l += len;
			}
		}
		r = !found ? UX_ENOENT : kv_save(kv, n);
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

	for (p = buf; p < l; p += strcspn(p, "\n") + 1)
		if (!strncmp(p, l, nl + 1))
			return 0;
	return 1;
}

int ux_kv_list(const char *ns, int (*cb)(void *arg, const char *key), void *arg)
{
	static char kv[KV_MAX];
	char key[16], *l, *e;
	int nl = ns ? strlen(ns) : 0, n = 0, kl;

	lock();
	if (kv_load(kv, sizeof(kv)) < 0) {
		unlock();
		return UX_EIO;
	}
	unlock();
	for (l = kv; *l; l = *e ? e + 1 : e) {
		e = l + strcspn(l, "\n");
		if (!ns) {
			/* each namespace once */
			kl = strcspn(l, "/\n");
			if (l[kl] != '/' || kl > 15 || !kv_first_ns(kv, l, kl))
				continue;
			memcpy(key, l, kl);
		} else {
			if (strncmp(l, ns, nl) || l[nl] != '/')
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

ux_err_t ux_kv_set(const char *ns, const char *key, const char *val)
{
	static char kv[KV_MAX];
	char *l;
	int n, len, add;
	ux_err_t r = UX_EIO;

	if (strlen(ns) > 15 || strlen(key) > 15 || strchr(val, '\n'))
		return UX_EINVAL;
	lock();
	n = kv_load(kv, sizeof(kv));
	if (n >= 0) {
		if ((l = kv_find(kv, ns, key, &len))) {
			memmove(l, l + len, n - (l - kv) - len + 1);
			n -= len;
		}
		add = strlen(ns) + strlen(key) + strlen(val) + 3;
		if (n + add < (int)sizeof(kv)) {
			n += sprintf(kv + n, "%s/%s=%s\n", ns, key, val);
			r = kv_save(kv, n);
		} else
			r = UX_E2BIG;
	}
	unlock();
	return r;
}
