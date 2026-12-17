/*
 * sigcheck: why does dyld refuse a signature? Run by an rc job inside the boot.
 *
 * For each app bundle under /private/var/containers/Bundle/Application (or for the
 * path given as the first argument), this prints the Mach-O's LC_CODE_SIGNATURE,
 * the signature blob's own fields (magic, length, code directory version, hash
 * type, page size, the code limit, the identifier), and then makes the same call
 * dyld makes when it loads a library: fcntl(fd, F_ADDFILESIGS_RETURN). The
 * kernel's answer (and for F_ADDFILESIGS_INFO, the cdhash it computed) is printed
 * here, so a boot log carries the kernel's side of the story.
 *
 * Read-only with respect to the file; the fcntl only attaches the blob to the
 * vnode in memory, which is what the kernel does for every library dyld loads.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <CommonCrypto/CommonDigest.h>

#ifndef F_ADDFILESIGS_RETURN
#define F_ADDFILESIGS_RETURN 97
#endif
#ifndef F_ADDFILESIGS_INFO
#define F_ADDFILESIGS_INFO 103
#endif

#define LC_CODE_SIGNATURE 0x1d
#define CSMAGIC_EMBEDDED_SIGNATURE 0xfade0cc0u
#define CSMAGIC_CODEDIRECTORY 0xfade0c02u
#define CSMAGIC_EMBEDDED_ENTITLEMENTS 0xfade7171u
#define CSMAGIC_EMBEDDED_DER_ENTITLEMENTS 0xfade7172u

struct mach_header_64 {
	uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved;
};
struct load_command {
	uint32_t cmd, cmdsize;
};
struct linkedit_data_command {
	uint32_t cmd, cmdsize, dataoff, datasize;
};
struct fat_header {
	uint32_t magic, nfat_arch;
};
struct fat_arch {
	uint32_t cputype, cpusubtype, offset, size, align;
};
struct cs_blob {
	uint32_t magic, length;
};
struct cs_superblob_index {
	uint32_t type, offset;
};

struct cs_cd {
	uint32_t magic, length, version, flags;
	uint32_t hashOffset, identOffset;
	uint32_t nSpecialSlots, nCodeSlots, codeLimit;
	uint8_t hashSize, hashType, platform, pageSize;
	uint32_t spare2, scatterOffset, teamOffset, spare3;
	uint64_t codeLimit64, execSegBase, execSegLimit, execSegFlags;
	uint32_t runtime, preEncryptOffset;
	uint8_t linkageHashType, linkageApplicationType;
	uint16_t linkageApplicationSubType;
	uint32_t linkageOffset, linkageSize;
} __attribute__((packed));

static const char *hash_name(uint32_t t)
{
	switch (t) {
	case 1: return "SHA-1";
	case 2: return "SHA-256";
	case 3: return "SHA-256-truncated";
	case 4: return "SHA-384";
	default: return "?";
	}
}

static uint32_t rd32(const void *p)
{
	const uint8_t *b = p;
	return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}
static uint32_t le32(const void *p)
{
	const uint8_t *b = p;
	return (uint32_t)b[3] << 24 | (uint32_t)b[2] << 16 | (uint32_t)b[1] << 8 | b[0];
}
static uint64_t rd64(const void *p)
{
	return (uint64_t)rd32(p) << 32 | rd32((const uint8_t *)p + 4);
}

static int check_file(const char *path);

static void dump_cd(const char *what, const uint8_t *cd, uint32_t cd_len, long long file_size)
{
	struct cs_cd c;
	unsigned char digest[CC_SHA256_DIGEST_LENGTH];

	if (cd_len < sizeof(c)) {
		printf("sigcheck:   %s: too short (%u bytes)\n", what, cd_len);
		return;
	}
	memcpy(&c, cd, sizeof(c));
	printf("sigcheck:   %s: version %#x flags %#x, hash %s size %u, page shift %u\n",
	    what, rd32(&c.version), rd32(&c.flags), hash_name(c.hashType), c.hashSize, c.pageSize);
	printf("sigcheck:     identifier at %u, team at %u, special slots %u, code slots %u\n",
	    rd32(&c.identOffset), rd32(&c.teamOffset), rd32(&c.nSpecialSlots), rd32(&c.nCodeSlots));
	printf("sigcheck:     code limit %u (file has %lld), hash offset %u\n",
	    rd32(&c.codeLimit), file_size, rd32(&c.hashOffset));
	if (rd32(&c.version) >= 0x20300u) {
		printf("sigcheck:     exec segment: base %#llx limit %#llx flags %#llx%s\n",
		    (unsigned long long)rd64(&c.execSegBase),
		    (unsigned long long)rd64(&c.execSegLimit),
		    (unsigned long long)rd64(&c.execSegFlags),
		    (rd64(&c.execSegFlags) & 1) ? " (MAIN BINARY)" : "");
	}
	if (rd32(&c.identOffset) < cd_len) {
		printf("sigcheck:     identifier: \"%s\"\n", (const char *)cd + rd32(&c.identOffset));
	}
	if (rd32(&c.teamOffset) && rd32(&c.teamOffset) < cd_len) {
		printf("sigcheck:     team: \"%s\"\n", (const char *)cd + rd32(&c.teamOffset));
	}
	if ((size_t)rd32(&c.hashOffset) > cd_len) {
		printf("sigcheck:     THE HASH OFFSET IS PAST THE CODE DIRECTORY\n");
	}
	if (c.hashType == 1) {
		CC_SHA1(cd, cd_len, digest);
		printf("sigcheck:     cdhash (SHA-1) %02x%02x%02x%02x%02x%02x%02x%02x...\n",
		    digest[0], digest[1], digest[2], digest[3], digest[4], digest[5], digest[6], digest[7]);
	} else if (c.hashType == 2) {
		CC_SHA256(cd, cd_len, digest);
		printf("sigcheck:     cdhash (SHA-256) %02x%02x%02x%02x%02x%02x%02x%02x...\n",
		    digest[0], digest[1], digest[2], digest[3], digest[4], digest[5], digest[6], digest[7]);
	}
}


static void check_dir(const char *dir, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *e;

	if (d == NULL) {
		printf("sigcheck: %s: opendir: %s\n", dir, strerror(errno));
		return;
	}
	while ((e = readdir(d)) != NULL) {
		char sub[1024];
		struct stat st;

		if (e->d_name[0] == '.') {
			continue;
		}
		snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name);
		if (stat(sub, &st) != 0) {
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			if (depth > 0) {
				check_dir(sub, depth - 1);
			}
		} else if (S_ISREG(st.st_mode)) {
			check_file(sub);
		}
	}
	closedir(d);
}

static int check_file(const char *path)
{
	uint8_t head[4096];
	uint32_t magic, cputype = 0;
	uint64_t slice = 0;
	ssize_t got;
	int fd, i;
	struct stat st;
	struct linkedit_data_command sig = { 0 };
	int have_sig = 0;

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		return -1;
	}
	if (fstat(fd, &st) != 0) {
		close(fd);
		return -1;
	}
	got = pread(fd, head, sizeof(head), 0);
	if (got < 64) {
		close(fd);
		return -1;
	}

	magic = le32(head);
	if (magic == 0xcafebabeu || magic == 0xcafebabfu) {
		struct fat_header *fh = (struct fat_header *)head;
		uint32_t n = rd32(&fh->nfat_arch), best = 0xffffffffu;

		for (i = 0; i < (int)n && (size_t)(8 + (i + 1) * 20) <= sizeof(head); i++) {
			struct fat_arch *fa = (struct fat_arch *)(head + 8 + i * 20);
			uint32_t ct = rd32(&fa->cputype);

			printf("sigcheck: %s: fat entry %d: cputype %#x at %#x size %#x\n",
			    path, i, ct, rd32(&fa->offset), rd32(&fa->size));
			if (ct == 0x0100000cu) {
				best = rd32(&fa->offset);
			}
		}
		if (best == 0xffffffffu) {
			best = rd32(head + 8 + 12);
		}
		slice = best;
		if (pread(fd, head, sizeof(head), (off_t)slice) < 64) {
			close(fd);
			return -1;
		}
		magic = le32(head);
	}
	if (magic != 0xfeedfacfu) {
		close(fd);
		return -1;
	}

	struct mach_header_64 *mh = (struct mach_header_64 *)head;
	cputype = mh->cputype;
	for (uint32_t off = sizeof(*mh), n = 0; n < mh->ncmds && off + sizeof(struct load_command) <= got; n++) {
		struct load_command *lc = (struct load_command *)(head + off);

		if (lc->cmdsize < sizeof(*lc) || off + lc->cmdsize > got) {
			break;
		}
		if (lc->cmd == LC_CODE_SIGNATURE) {
			sig = *(struct linkedit_data_command *)lc;
			have_sig = 1;
		}
		off += lc->cmdsize;
	}

	printf("sigcheck: %s: size %lld, cpu %#x, slice %#llx, %s\n", path,
	    (long long)st.st_size, cputype, (unsigned long long)slice,
	    have_sig ? "has LC_CODE_SIGNATURE" : "NO LC_CODE_SIGNATURE");
	if (!have_sig) {
		close(fd);
		return 0;
	}

	uint64_t fileoff = slice + sig.dataoff;
	printf("sigcheck:   signature at %#llx size %#x file size %lld%s\n",
	    (unsigned long long)fileoff, sig.datasize, (long long)st.st_size,
	    fileoff + sig.datasize > (uint64_t)st.st_size ? " (RUNS PAST THE END OF THE FILE)" : "");

	uint8_t *blob = calloc(1, sig.datasize ? sig.datasize : 1);
	if (blob == NULL || pread(fd, blob, sig.datasize, (off_t)fileoff) != (ssize_t)sig.datasize) {
		printf("sigcheck:   the blob cannot be read for its whole length\n");
		free(blob);
		close(fd);
		return 0;
	}

	uint32_t bmagic = rd32(blob), blen = rd32(blob + 4);
	printf("sigcheck:   blob magic %#x length %u (%s)\n", bmagic, blen,
	    bmagic == CSMAGIC_EMBEDDED_SIGNATURE ? "embedded signature" :
	    bmagic == CSMAGIC_CODEDIRECTORY ? "bare code directory" : "unknown");
	if (blen > sig.datasize) {
		printf("sigcheck:   the blob's own length is larger than LC_CODE_SIGNATURE says\n");
	}

	const uint8_t *cd = NULL;
	uint32_t cd_len = 0;
	if (bmagic == CSMAGIC_CODEDIRECTORY) {
		dump_cd("code directory", blob, blen, (long long)st.st_size);
	} else if (bmagic == CSMAGIC_EMBEDDED_SIGNATURE) {
		uint32_t count = rd32(blob + 8);

		printf("sigcheck:   the superblob has %u entries\n", count);
		for (uint32_t n = 0; n < count; n++) {
			struct cs_superblob_index *ix = (struct cs_superblob_index *)(blob + 12 + n * 8);
			uint32_t type = rd32(&ix->type), off = rd32(&ix->offset);
			const uint8_t *b = blob + off;
			char what[48];

			if (12 + n * 8 + 8 > sig.datasize || off + 8 > sig.datasize) {
				printf("sigcheck:   entry %u (type %u at %#x) is outside the blob\n", n, type, off);
				continue;
			}
			printf("sigcheck:   entry %u: type %u at %#x: magic %#x length %u\n",
			    n, type, off, rd32(b), rd32(b + 4));
			if (rd32(b) == CSMAGIC_CODEDIRECTORY) {
				snprintf(what, sizeof(what), "code directory type %u", type);
				dump_cd(what, b, rd32(b + 4), (long long)st.st_size);
				if (type == 0) {
					cd = b;
					cd_len = rd32(b + 4);
				}
			}
		}
	}
	(void)cd_len;

	/* The call dyld makes. F_ADDFILESIGS_RETURN asks the kernel to attach the
	 * blob and to answer with the length the signature covers. */
	{
		fsignatures_t fs;
		int rc;

		memset(&fs, 0, sizeof(fs));
		fs.fs_file_start = (int64_t)slice;
		fs.fs_blob_start = (void *)(long)sig.dataoff;
		fs.fs_blob_size = sig.datasize;
		errno = 0;
		rc = fcntl(fd, F_ADDFILESIGS_RETURN, &fs);
		printf("sigcheck:   fcntl(F_ADDFILESIGS_RETURN): %d, errno %d (%s), covered %lld\n",
		    rc, rc < 0 ? errno : 0, rc < 0 ? strerror(errno) : "ok", (long long)fs.fs_file_start);

		memset(&fs, 0, sizeof(fs));
		fs.fs_file_start = (int64_t)slice;
		fs.fs_blob_start = (void *)(long)sig.dataoff;
		fs.fs_blob_size = sig.datasize;
		fs.fs_fsignatures_size = sizeof(fs);
		errno = 0;
		rc = fcntl(fd, F_ADDFILESIGS_INFO, &fs);
		printf("sigcheck:   fcntl(F_ADDFILESIGS_INFO): %d, errno %d (%s)\n",
		    rc, rc < 0 ? errno : 0, rc < 0 ? strerror(errno) : "ok");
		if (rc == 0) {
			printf("sigcheck:     kernel cdhash %02x%02x%02x%02x%02x%02x%02x%02x hash type %d\n",
			    fs.fs_cdhash[0], fs.fs_cdhash[1], fs.fs_cdhash[2], fs.fs_cdhash[3],
			    fs.fs_cdhash[4], fs.fs_cdhash[5], fs.fs_cdhash[6], fs.fs_cdhash[7],
			    fs.fs_hash_type);
		}
	}

	free(blob);
	close(fd);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1) {
		struct stat st;

		if (stat(argv[1], &st) == 0 && S_ISDIR(st.st_mode)) {
			check_dir(argv[1], 2);
		} else {
			check_file(argv[1]);
		}
		fflush(stdout);
		return 0;
	}

	printf("sigcheck: scanning the installed apps' main binaries and frameworks\n");
	check_dir("/private/var/containers/Bundle/Application", 3);
	fflush(stdout);
	return 0;
}
