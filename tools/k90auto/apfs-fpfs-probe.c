/* Device-side APFS FPFS placeholder/fsctl regression probe. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/clonefile.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#define APFSIOC_SET_DATALESS_CMPFS_ATTRS   0x80104a39u
#define APFSIOC_UNSET_DATALESS_CMPFS_ATTRS 0x80044a7au
#define APFSIOC_SYNC_ROOT_GET_FLAG         0x40044a48u
#define APFSIOC_SYNC_ROOT_SET_FLAG         0x80044a48u
#define APFSIOC_GET_SYNC_ROOT_ID           0x40084a4au
#define APFSIOC_GET_SYNC_ROOT              0x40084a73u
#define APFSIOC_MAINTAIN_DIR_STATS         0x80084a02u
#define APFSIOC_GET_DIR_STATS              0xc0284a20u
#define UF_COMPRESSED                      0x00000020u
#define DECMPFS_MAGIC                      0x636d7066u
#define DECMPFS_DATALESS_FILE              0x80000001u

struct decmpfs_header {
	uint32_t magic;
	uint32_t type;
	uint64_t size;
} __attribute__((packed));

struct dataless_arg {
	uint64_t ptr;
	uint64_t len;
};

static int
fsctl_call(const char *path, unsigned long cmd, void *data)
{
	return (int)syscall(SYS_fsctl, path, cmd, data, 0, 0, 0, 0);
}

int
main(void)
{
	char dir[128], file[160], child[160], clone[160], statsdir[160], statsfile[200], rbuf[64];
	int fd = -1, ret = 1;
	struct decmpfs_header h = { DECMPFS_MAGIC, DECMPFS_DATALESS_FILE, 4096 };
	struct dataless_arg arg = { (uint64_t)(uintptr_t)&h, sizeof(h) };
	struct stat st;
	uint32_t flag = 0, one = 1;
	uint64_t rootid = 0, rootid2 = 0, ds[5] = { 1, 0, 0, 0, 0 }, base[5];

	snprintf(dir, sizeof(dir), "/private/var/tmp/apfs-fpfs-probe.%ld", (long)getpid());
	if (mkdir(dir, 0700) != 0) {
		perror("mkdir");
		return 1;
	}
	snprintf(file, sizeof(file), "%s/placeholder", dir);
	snprintf(child, sizeof(child), "%s/child", dir);
	snprintf(clone, sizeof(clone), "%s/clone", dir);
	if (mkdir(child, 0700) != 0) {
		perror("mkdir child");
		goto done;
	}
	fd = open(file, O_CREAT | O_EXCL | O_RDWR, 0600);
	if (fd < 0 || write(fd, "hello", 5) != 5 || close(fd) != 0) {
		fd = -1;
		perror("create placeholder");
		goto done;
	}
	fd = -1;
	if (fsctl_call(file, APFSIOC_SET_DATALESS_CMPFS_ATTRS, &arg) != 0) {
		perror("SET_DATALESS_CMPFS_ATTRS");
		goto done;
	}
	if (stat(file, &st) != 0 || st.st_size != 4096 || !(st.st_flags & UF_COMPRESSED)) {
		fprintf(stderr, "stat after dataless: size=%lld flags=%#x\n",
		    (long long)st.st_size, st.st_flags);
		goto done;
	}
	fd = open(file, O_RDONLY);
	if (fd < 0) {
		perror("open dataless placeholder");
		goto done;
	}
	errno = 0;
	ssize_t got = read(fd, rbuf, sizeof(rbuf));
	if (got != -1 || (errno != EDEADLK && errno != EAGAIN && errno != ETIMEDOUT && errno != ENOTSUP)) {
		fprintf(stderr, "placeholder read did not enter materialize: got=%zd errno=%d\n", got, errno);
		goto done;
	}
	if (clonefile(file, clone, 0) != 0) {
		perror("clonefile dataless placeholder");
		goto done;
	}
	if (stat(clone, &st) != 0 || st.st_size != 4096 || !(st.st_flags & UF_COMPRESSED)) {
		fprintf(stderr, "clone of dataless placeholder lost placeholder: size=%lld flags=%#x\n",
		    (long long)st.st_size, st.st_flags);
		goto done;
	}
	if (fsctl_call(file, APFSIOC_UNSET_DATALESS_CMPFS_ATTRS, &one) != 0) {
		perror("UNSET_DATALESS_CMPFS_ATTRS");
		goto done;
	}
	if (fstat(fd, &st) != 0 || (st.st_flags & UF_COMPRESSED) || st.st_size != 0) {
		fprintf(stderr, "fstat after unset: size=%lld flags=%#x\n",
		    (long long)st.st_size, st.st_flags);
		goto done;
	}
	if (stat(file, &st) != 0 || (st.st_flags & UF_COMPRESSED) || st.st_size != 0) {
		fprintf(stderr, "stat after unset: size=%lld flags=%#x\n",
		    (long long)st.st_size, st.st_flags);
		goto done;
	}
	if (lseek(fd, 0, SEEK_SET) != 0 || read(fd, rbuf, sizeof(rbuf)) != 0) {
		fprintf(stderr, "unset placeholder still has data: errno=%d\n", errno);
		goto done;
	}
	close(fd);
	fd = -1;
	if (fsctl_call(dir, APFSIOC_SYNC_ROOT_SET_FLAG, &one) != 0) {
		perror("SYNC_ROOT_SET_FLAG");
		goto done;
	}
	if (fsctl_call(dir, APFSIOC_SYNC_ROOT_GET_FLAG, &flag) != 0 || flag != 1) {
		fprintf(stderr, "sync root flag=%u errno=%d\n", flag, errno);
		goto done;
	}
	if (fsctl_call(child, APFSIOC_GET_SYNC_ROOT_ID, &rootid) != 0 || rootid == 0) {
		fprintf(stderr, "sync root id=%llu errno=%d\n", (unsigned long long)rootid, errno);
		goto done;
	}
	if (fsctl_call(dir, APFSIOC_MAINTAIN_DIR_STATS, &one) != 0) {
		perror("MAINTAIN_DIR_STATS");
		goto done;
	}
	if (fsctl_call(dir, APFSIOC_GET_DIR_STATS, ds) != 0) {
		perror("GET_DIR_STATS");
		goto done;
	}
	memcpy(base, ds, sizeof(base));
	snprintf(statsdir, sizeof(statsdir), "%s/statsdir", dir);
	snprintf(statsfile, sizeof(statsfile), "%s/statsfile", statsdir);
	if (mkdir(statsdir, 0700) != 0) {
		perror("mkdir statsdir");
		goto done;
	}
	fd = open(statsfile, O_CREAT | O_EXCL | O_RDWR, 0600);
	if (fd < 0 || write(fd, "0123456789", 10) != 10 || close(fd) != 0) {
		fd = -1;
		perror("create statsfile");
		goto done;
	}
	fd = -1;
	memset(ds, 0, sizeof(ds)); ds[0] = 1;
	if (fsctl_call(dir, APFSIOC_GET_DIR_STATS, ds) != 0 || ds[2] != base[2] + 10 || ds[3] != base[3] + 2) {
		fprintf(stderr, "dir stats after nested write: size=%llu desc=%llu errno=%d\n",
		    (unsigned long long)ds[2], (unsigned long long)ds[3], errno);
		goto done;
	}
	if (truncate(statsfile, 4) != 0) {
		perror("truncate statsfile");
		goto done;
	}
	memset(ds, 0, sizeof(ds)); ds[0] = 1;
	if (fsctl_call(dir, APFSIOC_GET_DIR_STATS, ds) != 0 || ds[2] != base[2] + 4) {
		fprintf(stderr, "dir stats after truncate: size=%llu errno=%d\n",
		    (unsigned long long)ds[2], errno);
		goto done;
	}
	if (unlink(statsfile) != 0 || rmdir(statsdir) != 0) {
		perror("remove stats tree");
		goto done;
	}
	memset(ds, 0, sizeof(ds)); ds[0] = 1;
	if (fsctl_call(dir, APFSIOC_GET_DIR_STATS, ds) != 0 || ds[2] != base[2] || ds[3] != base[3]) {
		fprintf(stderr, "dir stats after remove: size=%llu desc=%llu errno=%d\n",
		    (unsigned long long)ds[2], (unsigned long long)ds[3], errno);
		goto done;
	}
	if (fsctl_call(child, APFSIOC_GET_SYNC_ROOT, &rootid2) != 0 || rootid2 != rootid) {
		fprintf(stderr, "child get sync root=%llu expected %llu errno=%d\n",
		    (unsigned long long)rootid2, (unsigned long long)rootid, errno);
		goto done;
	}
	unlink(clone);
	puts("fpfs-probe: dataless materialize/clone/set/unset/read, dir-stats and sync-root inheritance passed");
	ret = 0;
done:
	if (fd >= 0) close(fd);
	unlink(file);
	unlink(clone);
	unlink(statsfile);
	rmdir(statsdir);
	rmdir(child);
	rmdir(dir);
	return ret;
}
