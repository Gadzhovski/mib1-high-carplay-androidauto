/*
 * steprun - run a test plan step by step with per-step timeouts and logs.
 * Used on the MIB (one command runs every test, nothing can hang the session)
 * and under QEMU (where the QNX ksh does not resume after a child exits).
 *
 *   steprun [-v] [-o logdir] [-b budget_s] plan.txt
 *
 * Plan file, one entry per line ('#' comments, blank lines ignored):
 *   @env NAME=value              set an environment variable for later steps
 *   @cd /path                    change directory
 *   @do text                     instruction for the person at the car, shown
 *                                under the progress bar while the next step
 *                                runs ('|' starts a new line)
 *   name timeout_s cmd args...   run a step (no shell, whitespace-split args)
 *   name timeout_s !shell line   run the rest of the line with /bin/sh -c
 *
 * Each step's stdout+stderr goes to logdir/name.txt; logdir/summary.txt gets
 * one line per step: name, exit status / signal / TIMEOUT, seconds.
 * -v also copies each step's output to stdout (console).
 * -b limits the whole run: a step whose timeout does not fit in the remaining
 * time is cut to what is left (at least 20 s) or skipped. logdir/progress.txt
 * always holds one line with a progress bar for the step that is running.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_ARGS 64
#define LINE_MAX_LEN 1024

static int verbose;
static const char *logdir = ".";
static int budget_s, nsteps, stepno;
static double run_t0;

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void summary(const char *fmt, const char *name, const char *status, double secs)
{
    char path[512];
    FILE *f;

    snprintf(path, sizeof(path), "%s/summary.txt", logdir);
    f = fopen(path, "a");
    if (f) {
        fprintf(f, fmt, name, status, secs);
        fclose(f);
    }
    printf(fmt, name, status, secs);
    fflush(stdout);
}

static char todo[512]; /* @do text for the next step */

static void progress(const char *name, int timeout_s)
{
    char path[512], bar[21];
    int el = (int)(now_s() - run_t0), pct = nsteps ? 100 * stepno / nsteps : 0;
    FILE *f;

    for (int i = 0; i < 20; i++)
        bar[i] = i < pct / 5 ? '#' : '.';
    bar[20] = '\0';
    snprintf(path, sizeof(path), "%s/progress.txt", logdir);
    f = fopen(path, "w");
    if (!f)
        return;
    if (name) {
        fprintf(f, "[%s] %3d%% step %d/%d %02d:%02d/%02d:%02d %s (max %d s)\n", bar, pct, stepno + 1, nsteps,
                el / 60, el % 60, budget_s / 60, budget_s % 60, name, timeout_s);
        if (todo[0]) {
            fputs(">>> DO NOW: ", f);
            for (const char *c = todo; *c; c++) {
                if (*c == '|')
                    fputs("\n>>>   ", f);
                else
                    fputc(*c, f);
            }
            fputc('\n', f);
        }
    } else
        fprintf(f, "[%s] %3d%% all %d steps done in %02d:%02d\n", bar, pct, nsteps, el / 60, el % 60);
    fclose(f);
}

/* Fit a step into the run's time budget: returns the timeout to use, or 0 to skip. */
static int fit_budget(int timeout_s)
{
    int left;

    if (!budget_s)
        return timeout_s;
    left = budget_s - (int)(now_s() - run_t0);
    if (timeout_s <= left)
        return timeout_s;
    return left >= 20 ? left : 0;
}

static void cat_file(const char *path)
{
    char buf[1024];
    size_t n;
    FILE *f = fopen(path, "r");

    if (!f)
        return;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        fwrite(buf, 1, n, stdout);
    fclose(f);
    fflush(stdout);
}

static void run_step(const char *name, int timeout_s, char **argv)
{
    char path[512], status[64];
    double t0 = now_s();
    pid_t pid;
    int st = 0, done = 0, killed = 0;

    timeout_s = fit_budget(timeout_s);
    progress(name, timeout_s);
    stepno++;
    if (!timeout_s) {
        summary("@@DONE %-20s %s (%.1f s)\n", name, "SKIPPED (time budget used up)", 0.0);
        return;
    }

    snprintf(path, sizeof(path), "%s/%s.txt", logdir, name);
    if (verbose) {
        printf("@@STEP %s:", name);
        for (char **a = argv; *a; a++)
            printf(" %s", *a);
        printf("\n");
        fflush(stdout);
    }

    pid = fork();
    if (pid < 0) {
        snprintf(status, sizeof(status), "fork failed: %s", strerror(errno));
        summary("%-24s %s (%.1f s)\n", name, status, 0.0);
        return;
    }
    if (pid == 0) {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        execvp(argv[0], argv);
        fprintf(stderr, "exec %s failed: %s\n", argv[0], strerror(errno));
        _exit(127);
    }

    while (!done) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            done = 1;
            break;
        }
        if (r < 0 && errno != EINTR) {
            done = 1;
            st = -1;
            break;
        }
        if (now_s() - t0 > timeout_s) {
            if (!killed) {
                kill(pid, SIGTERM);
                killed = 1;
            } else if (now_s() - t0 > timeout_s + 3) {
                kill(pid, SIGKILL);
            }
        }
        sleep_ms(50);
    }

    if (killed)
        snprintf(status, sizeof(status), "TIMEOUT after %d s", timeout_s);
    else if (st == -1)
        snprintf(status, sizeof(status), "wait failed");
    else if (WIFEXITED(st))
        snprintf(status, sizeof(status), "exit %d", WEXITSTATUS(st));
    else if (WIFSIGNALED(st))
        snprintf(status, sizeof(status), "SIGNAL %d", WTERMSIG(st));
    else
        snprintf(status, sizeof(status), "status 0x%x", st);
    if (verbose)
        cat_file(path);
    summary("@@DONE %-20s %s (%.1f s)\n", name, status, now_s() - t0);
}

int main(int argc, char **argv)
{
    char line[LINE_MAX_LEN];
    FILE *plan;
    int opt;

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "vo:b:")) != -1) {
        if (opt == 'v')
            verbose = 1;
        else if (opt == 'o')
            logdir = optarg;
        else if (opt == 'b')
            budget_s = atoi(optarg);
        else {
            fprintf(stderr, "usage: steprun [-v] [-o logdir] [-b budget_s] plan.txt\n");
            return 2;
        }
    }
    if (optind >= argc) {
        fprintf(stderr, "usage: steprun [-v] [-o logdir] [-b budget_s] plan.txt\n");
        return 2;
    }
    mkdir(logdir, 0755);
    plan = fopen(argv[optind], "r");
    if (!plan) {
        perror(argv[optind]);
        return 1;
    }
    while (fgets(line, sizeof(line), plan)) {
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p && *p != '\n' && *p != '\r' && *p != '#' && *p != '@')
            nsteps++;
    }
    rewind(plan);
    run_t0 = now_s();

    while (fgets(line, sizeof(line), plan)) {
        char *args[MAX_ARGS], *tok, *save = NULL, *p = line;
        int n = 0;

        line[strcspn(line, "\r\n")] = '\0';
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0' || *p == '#')
            continue;
        if (strncmp(p, "@env ", 5) == 0) {
            char *kv = strdup(p + 5);
            if (kv)
                putenv(kv);
            continue;
        }
        if (strncmp(p, "@do ", 4) == 0) {
            snprintf(todo, sizeof(todo), "%s", p + 4);
            continue;
        }
        if (strncmp(p, "@cd ", 4) == 0) {
            if (chdir(p + 4) != 0)
                printf("cd %s failed: %s\n", p + 4, strerror(errno));
            continue;
        }
        {
            /* name timeout !shell command line  -> /bin/sh -c "command line".
             * Scanned by hand: QNX's sscanf %n differs from glibc's. */
            char *q = p, *name_end, *to_start;
            while (*q && *q != ' ' && *q != '\t') q++;
            name_end = q;
            while (*q == ' ' || *q == '\t') q++;
            to_start = q;
            while (*q >= '0' && *q <= '9') q++;
            if (q > to_start && (*q == ' ' || *q == '\t')) {
                int timeout_s = atoi(to_start);
                while (*q == ' ' || *q == '\t') q++;
                if (*q == '!') {
                    char *sh[4];
                    *name_end = '\0';
                    sh[0] = "/bin/sh";
                    sh[1] = "-c";
                    sh[2] = q + 1;
                    sh[3] = NULL;
                    run_step(p, timeout_s, sh);
                    todo[0] = '\0';
                    continue;
                }
            }
        }
        for (tok = strtok_r(p, " \t", &save); tok && n < MAX_ARGS - 1; tok = strtok_r(NULL, " \t", &save))
            args[n++] = tok;
        args[n] = NULL;
        if (n < 3) {
            printf("bad plan line (need: name timeout cmd...): %s\n", line);
            continue;
        }
        run_step(args[0], atoi(args[1]), &args[2]);
        todo[0] = '\0';
    }
    fclose(plan);
    progress(NULL, 0);
    printf("@@PLAN-END\n");
    return 0;
}
