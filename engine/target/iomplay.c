/*
 * iomplay - one file through our own io-media graph (target/iom.c), every
 * step logged with its errno: the car test that tells "io-media + the mixer
 * play our graph" apart from "streaming through the FIFO works" (nvplay -o
 * iom:...). The path must be absolute: io-media opens it itself.
 *
 *   iomplay -i /fs/sda0/mibcarplay/audio/stereo_lr.wav [-o MIX_MP1_O]... [-t secs]
 *
 * Several -o: the first mixer input that accepts the graph is used.
 * Exit 0 when the graph played for the whole time.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "iom.h"

int main(int argc, char **argv)
{
    const char *in = NULL, *outs[4];
    int nout = 0, opt, g, id = -1, i;
    double secs = 15;
    char name[48], dev[64];

    setvbuf(stdout, NULL, _IOLBF, 0);
    while ((opt = getopt(argc, argv, "i:o:t:")) != -1) {
        if (opt == 'i')
            in = optarg;
        else if (opt == 'o' && nout < 4)
            outs[nout++] = optarg;
        else if (opt == 't')
            secs = atof(optarg);
        else
            return 2;
    }
    if (!in || in[0] != '/') {
        printf("usage: iomplay -i /absolute/file.wav [-o MIX_MP1_O]... [-t secs]\n");
        return 2;
    }
    if (!nout)
        outs[nout++] = "MIX_MP1_O";
    if (access(in, R_OK) != 0) {
        printf("RESULT FAIL cannot read %s: %s\n", in, strerror(errno));
        return 1;
    }
    snprintf(name, sizeof(name), "mibcp_iomplay_%d", (int)getpid());
    g = iom_graph_create("trackplayer", name);
    printf("create /dev/io-media/graphs/trackplayer/%s: %s\n", name, g >= 0 ? "ok" : strerror(errno));
    if (g < 0) {
        printf("RESULT FAIL io-media graph\n");
        return 1;
    }
    for (i = 0; i < nout && id < 0; i++) {
        snprintf(dev, sizeof(dev), "mixer:%s", outs[i]);
        id = iom_attach_output(g, dev, IOM_OUT_AUDIO);
        printf("attach_output %s: %s (id %d)\n", dev, id >= 0 ? "ok" : strerror(errno), id);
    }
    if (id < 0) {
        iom_graph_destroy(g);
        printf("RESULT FAIL no mixer input accepted the graph\n");
        return 1;
    }
    if (iom_attach_input(g, in, 1) < 0) {
        printf("attach_input %s: %s\n", in, strerror(errno));
        iom_detach_output(g, id);
        iom_graph_destroy(g);
        printf("RESULT FAIL input\n");
        return 1;
    }
    printf("attach_input %s: ok\n", in);
    if (iom_play(g) < 0) {
        printf("play: %s\n", strerror(errno));
        iom_detach_input(g);
        iom_detach_output(g, id);
        iom_graph_destroy(g);
        printf("RESULT FAIL play\n");
        return 1;
    }
    printf("play: ok, %.0f s\n", secs);
    {
        struct timespec ts = { (time_t)secs, (long)((secs - (double)(time_t)secs) * 1e9) };
        nanosleep(&ts, NULL);
    }
    printf("stop: %s\n", iom_stop(g) == 0 ? "ok" : strerror(errno));
    iom_detach_input(g);
    iom_detach_output(g, id);
    iom_graph_destroy(g);
    printf("RESULT iomplay: played %s through %s for %.0f s\n", in, dev, secs);
    return 0;
}
