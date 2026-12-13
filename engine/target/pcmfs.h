/*
 * pcmfs.h - a growing stream that io-media can open like a file. Run 12:
 * io-media's fildes_streamer peeks at the start of an input and seeks back
 * ("sniff: lseek() failed (29)" on a FIFO -> "Couldn't find a parser"). So
 * on QNX carplayd serves the stream itself as a resource manager at PATH:
 * a regular, seekable file of huge size whose reads wait for new data.
 * A read is answered only when ALL its bytes are there (run 14: io-media's
 * NVIDIA player reads 32 KB at a time and takes a short read as the end of
 * the file - it played nothing).
 * The first PCMFS_HEAD bytes stay readable for good (header + the sniff),
 * later data in a ring of PCMFS_RING bytes; the writer waits while it is
 * PCMFS_LEAD ahead of the reader (io-media's reading paces us, as a FIFO did).
 *
 * On the PC (no __QNX__) it is a FIFO at PATH (tests of the rest).
 */
#ifndef PCMFS_H
#define PCMFS_H

#include <stddef.h>
#include <stdint.h>

#define PCMFS_HEAD (64 * 1024)
#define PCMFS_RING (512 * 1024)
#define PCMFS_LEAD (64 * 1024) /* how far the writer may run ahead: ~0.33 s of 48 kHz stereo */
#define PCMFS_LOG 40            /* reads kept for pcmfs_report */

typedef struct pcmfs pcmfs;

/* serve a new stream at path (e.g. /dev/mibcp/media_123.wav); NULL on error */
pcmfs *pcmfs_open(const char *path);
/* append up to len bytes, waiting at most timeout_ms for room; bytes taken */
long pcmfs_write(pcmfs *f, const void *buf, size_t len, unsigned timeout_ms);
/* the name OTHER processes (io-media) see for path served by us: a process
 * started with "on -f mmx" (GEM -> test.sh) has its root at
 * /net/mmx.mibhigh.net, and its resource-manager names are registered under
 * that root (run 13: io-media "Unable to open /dev/mibcp/x.wav: does not
 * exist"; QEMU: served from a chroot, the name appears below the root).
 * out = our root + path ("" + path for the normal root); 0 = ok */
int pcmfs_global_path(const char *path, char *out, size_t cap);
/* print how the readers read (opens, read sizes, waits, the first reads) */
void pcmfs_report(pcmfs *f, const char *tag);
/* bytes the reader has taken so far */
uint64_t pcmfs_read_pos(pcmfs *f);
/* no more data: waiting and later reads get end-of-file, the path stays
 * (run 15: io-media's STOP waited for its player's read of the next 32 KB,
 * which never came - the stream must end before the graph is stopped) */
void pcmfs_finish(pcmfs *f);
/* the end: readers get end-of-file, the path disappears */
void pcmfs_close(pcmfs *f);

#endif
