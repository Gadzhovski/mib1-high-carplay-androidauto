/*
 * hookctl - talk to the HMI hook (mibcp.jar) over its bridge, for test
 * scripts on the car.
 *
 *   hookctl [-p port] [-w secs] [-e prefix] [command]...
 *
 * Sends each command line, prints its reply, then keeps printing event
 * lines ("EV ...") until -w seconds have passed. With -e it stops as soon
 * as a line starting with prefix arrives and exits 0; exit 1 if it never
 * came, 2 if the hook is not reachable.
 *
 *   hookctl PING
 *   hookctl -w 6 -e "EV AM_START 117" "AM_REQ 117"
 *   hookctl -w 120 > events.txt          (just record events)
 */
#include <errno.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static char buf[8192];
static size_t have;

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Reads one line (without newline) into out; 1 = line, 0 = timeout, -1 = closed. */
static int read_line(int fd, char *out, size_t cap, double deadline)
{
    for (;;) {
        char *nl = memchr(buf, '\n', have);
        if (nl) {
            size_t n = (size_t)(nl - buf);
            size_t c = n < cap - 1 ? n : cap - 1;
            memcpy(out, buf, c);
            out[c] = 0;
            if (c && out[c - 1] == '\r')
                out[c - 1] = 0;
            memmove(buf, nl + 1, have - n - 1);
            have -= n + 1;
            return 1;
        }
        if (have == sizeof buf)
            have = 0; /* overlong line: drop */
        double left = deadline - now_s();
        if (left <= 0)
            return 0;
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(fd, &rs);
        struct timeval tv = {(long)left, (long)((left - (long)left) * 1e6)};
        int r = select(fd + 1, &rs, NULL, NULL, &tv);
        if (r == 0)
            return 0;
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        ssize_t n = read(fd, buf + have, sizeof buf - have);
        if (n <= 0)
            return -1;
        have += (size_t)n;
    }
}

int main(int argc, char **argv)
{
    int port = 7655, opt;
    double wait_s = 0;
    const char *expect = NULL;
    while ((opt = getopt(argc, argv, "p:w:e:")) != -1) {
        switch (opt) {
        case 'p': port = atoi(optarg); break;
        case 'w': wait_s = atof(optarg); break;
        case 'e': expect = optarg; break;
        default:
            fprintf(stderr, "usage: hookctl [-p port] [-w secs] [-e prefix] [command]...\n");
            return 2;
        }
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        printf("RESULT hook not reachable on 127.0.0.1:%d (%s)\n", port, strerror(errno));
        return 2;
    }
    char line[8192];
    int found = 0;
    double start = now_s();
    if (read_line(fd, line, sizeof line, start + 5) == 1)
        printf("%s\n", line); /* HELLO */
    for (int i = optind; i < argc && !found; i++) {
        size_t n = strlen(argv[i]);
        if (write(fd, argv[i], n) != (ssize_t)n || write(fd, "\n", 1) != 1) {
            printf("RESULT write failed\n");
            return 2;
        }
        printf("> %s\n", argv[i]);
        /* print everything up to and including the reply (non-EV line) */
        for (;;) {
            int r = read_line(fd, line, sizeof line, now_s() + 5);
            if (r <= 0) {
                printf("RESULT no reply to %s\n", argv[i]);
                return 2;
            }
            printf("%s\n", line);
            if (expect && strncmp(line, expect, strlen(expect)) == 0)
                found = 1;
            if (strncmp(line, "EV ", 3) != 0)
                break;
        }
        fflush(stdout);
    }
    double deadline = now_s() + wait_s;
    while (!found) {
        int r = read_line(fd, line, sizeof line, deadline);
        if (r <= 0)
            break;
        printf("%s\n", line);
        fflush(stdout);
        if (expect && strncmp(line, expect, strlen(expect)) == 0)
            found = 1;
    }
    close(fd);
    if (expect) {
        printf("RESULT %s \"%s\"\n", found ? "got" : "did not get", expect);
        return found ? 0 : 1;
    }
    return 0;
}
