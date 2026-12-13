/*
 * cpustat.h - who uses the processor (logging only, changes nothing).
 * Run 23: carplayd used 95 % of one core (2 cores) with zero-copy video;
 * the drives logged nothing. cpu_report() prints per thread how much of one
 * core it used since the last call, and the whole unit's load.
 */
#ifndef CPUSTAT_H
#define CPUSTAT_H

#include <stddef.h>

/* names the calling thread (shows in cpu_report; QNX: pidin too) */
void cpu_name_thread(const char *name);

/* one line into buf: "process N % of one core, unit N % of C cores busy |
 * name N %, ..." (threads at >= 0.5 %, busiest first); 0 = done, -1 = the
 * first call (it only takes the starting point) or no data */
int cpu_report(char *buf, size_t cap);

#endif
