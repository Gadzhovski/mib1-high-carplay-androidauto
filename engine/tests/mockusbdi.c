/*
 * mockusbdi - fake QNX libusbdi with a simulated Carlinkit dongle, to test
 * cpdongle's USB glue on the PC.
 *
 * - usbd_connect reports two interface instances of 1314:1521: a mass-storage
 *   one (class 08, iface 1) first, then the vendor one (class FF, iface 0),
 *   like the real dongle; attaching the storage one fails (EBUSY: devb-umass)
 * - bulk IN completes asynchronously from a thread and returns data from
 *   MOCKUSB_STREAM (a recorded dongle stream) once the host has sent Open (0x01),
 *   in random-sized chunks up to the requested length
 * - bulk OUT records every host message type to MOCKUSB_OUTLOG
 * - usbd_select_config increments a counter reported at exit (should stay 0)
 * - MOCKUSB_BPS=n paces bulk IN to about n bytes per second (like a live
 *   dongle) instead of delivering the stream as fast as it is read
 * - MOCKUSB_KEYFRAME=1: a keyframe request (command 12) is answered as the
 *   real dongle does (laptop: 150-250 ms): the recording's first video
 *   message with an IDR is sent again at the next message boundary
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/usbdi.h>

struct usbd_connection { usbd_funcs_t funcs; int has_events; };
struct usbd_device { int iface; };
struct usbd_pipe { int in; _Uint8t addr; volatile int aborted; };
struct usbd_urb { _Uint32t flags; void *addr; _Uint32t len, status, got; };

static unsigned char *g_stream;
static size_t g_size, g_pos;
static int g_opened, g_select_cfg_calls;
static FILE *g_outlog;
/* keyframe answers: the stream is cut only at message boundaries */
static unsigned char *g_kf;
static size_t g_kf_size, g_kf_pos, g_next_msg;
static int g_kf_want, g_kf_sent;
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;

static usbd_device_descriptor_t dev_desc = { 18, 1, 0x200, 0, 0, 0, 64, 0x1314, 0x1521, 0x100, 1, 2, 3, 1 };
static usbd_configuration_descriptor_t cfg_desc = { 9, 2, 39, 2, 1, 0, 0x80, 250 };
static usbd_interface_descriptor_t if_vendor = { 9, 4, 0, 0, 2, 0xFF, 0xF0, 0, 0 };
static usbd_interface_descriptor_t if_storage = { 9, 4, 1, 0, 2, 0x08, 0x06, 0x50, 0 };
/* The descriptor tree as the MIB's libusbdi keeps it: device -> config ->
 * interfaces -> endpoints. Each interface lists the default control endpoint
 * first (the car's usbprobe, run 17: "ep 0x00 attr 00 maxpkt 0"), then its
 * own; the dongle's are OUT 0x01 and IN 0x81 (laptop, run 16 usbprobe). */
struct usbd_desc_node { int level, idx; };
static struct usbd_desc_node n_dev = {1, 0}, n_cfg = {2, 0}, n_if[2] = {{4, 0}, {4, 1}}, n_ep[2][3];
static usbd_endpoint_descriptor_t eps[2][3] = {
    {{7, 5, 0x00, 0, 0, 0}, {7, 5, 0x01, 2, 512, 0}, {7, 5, 0x81, 2, 512, 0}}, /* iface 0: vendor */
    {{7, 5, 0x00, 0, 0, 0}, {7, 5, 0x02, 2, 512, 0}, {7, 5, 0x82, 2, 512, 0}}, /* iface 1: storage */
};

static void load_stream(void)
{
    const char *p = getenv("MOCKUSB_STREAM");
    FILE *f = p ? fopen(p, "rb") : NULL;
    if (!f) { fprintf(stderr, "mockusbdi: set MOCKUSB_STREAM\n"); return; }
    fseek(f, 0, SEEK_END); g_size = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    g_stream = malloc(g_size);
    if (fread(g_stream, 1, g_size, f) != g_size) g_size = 0;
    fclose(f);
    if (getenv("MOCKUSB_KEYFRAME")) { /* the first video message (type 6) with an IDR NAL */
        size_t at = 0;
        while (at + 16 <= g_size && !g_kf) {
            const unsigned char *h = g_stream + at;
            size_t len = (size_t)(h[4] | h[5] << 8 | h[6] << 16 | (unsigned)h[7] << 24);
            unsigned type = (unsigned)(h[8] | h[9] << 8);
            size_t i;
            if (h[0] != 0xAA || h[1] != 0x55 || at + 16 + len > g_size) break;
            for (i = at + 16; type == 6 && i + 4 < at + 16 + len; i++)
                if (!g_stream[i] && !g_stream[i + 1] && g_stream[i + 2] == 1 && (g_stream[i + 3] & 0x1F) == 5) {
                    g_kf_size = 16 + len;
                    g_kf = malloc(g_kf_size);
                    memcpy(g_kf, h, g_kf_size);
                    break;
                }
            at += 16 + len;
        }
        fprintf(stderr, "mockusbdi: keyframe answers %s (%zu bytes)\n", g_kf ? "on" : "NOT POSSIBLE", g_kf_size);
    }
    if (getenv("MOCKUSB_OUTLOG")) g_outlog = fopen(getenv("MOCKUSB_OUTLOG"), "a"); /* every program of a run */
}

int usbd_connect(usbd_connect_parm_t *parm, struct usbd_connection **c)
{
    usbd_device_instance_t inst;
    static struct usbd_connection conn;
    load_stream();
    /* the MIB's libusbdi starts its event thread only when funcs are given;
     * without it asynchronous transfers fail with EBADF (usbd_io) */
    conn.has_events = parm->funcs != NULL;
    if (parm->funcs)
        conn.funcs = *parm->funcs;
    *c = &conn;
    memset(&inst, 0, sizeof(inst));
    inst.path = 1; inst.devno = 2; inst.config = 1;
    inst.ident.vendor = 0x1314; inst.ident.device = 0x1521;
    inst.ident.dclass = 0x08; inst.iface = 1;         /* storage first */
    conn.funcs.insertion(&conn, &inst);
    /* MOCKUSB_IFCLASS: class of the CarPlay interface (default 0xFF) */
    if (getenv("MOCKUSB_IFCLASS"))
        if_vendor.bInterfaceClass = (_Uint8t)strtoul(getenv("MOCKUSB_IFCLASS"), NULL, 0);
    inst.ident.dclass = if_vendor.bInterfaceClass; inst.iface = 0; /* then vendor */
    conn.funcs.insertion(&conn, &inst);
    return EOK;
}

int usbd_disconnect(struct usbd_connection *c)
{
    (void)c;
    fprintf(stderr, "mockusbdi: select_config calls %d, stream sent %lu/%lu bytes, %d keyframe answer(s)\n",
            g_select_cfg_calls, (unsigned long)g_pos, (unsigned long)g_size, g_kf_sent);
    if (g_outlog) fclose(g_outlog);
    return EOK;
}

int usbd_attach(struct usbd_connection *c, usbd_device_instance_t *inst, size_t extra, struct usbd_device **d)
{
    static struct usbd_device dev;
    (void)c; (void)extra;
    if (inst->ident.dclass == 0x08)
        return EBUSY; /* devb-umass owns it */
    dev.iface = (int)inst->iface;
    *d = &dev;
    return EOK;
}

int usbd_detach(struct usbd_device *d) { (void)d; return EOK; }
int usbd_select_config(struct usbd_device *d, _Uint8t cfg) { (void)d; (void)cfg; g_select_cfg_calls++; return EOK; }
int usbd_select_interface(struct usbd_device *d, _Uint8t i, _Uint8t a) { (void)d; (void)i; (void)a; return EOK; }

usbd_descriptors_t *usbd_parse_descriptors(struct usbd_device *d, struct usbd_desc_node *root, _Uint8t type, int index,
                                           struct usbd_desc_node **node)
{
    struct usbd_desc_node *n = NULL;
    void *r = NULL;
    (void)d;
    if (!root && type == 1 && index == 0) {
        r = &dev_desc;
        n = &n_dev;
    } else if (root == &n_dev && type == 2 && index == 0) {
        r = &cfg_desc;
        n = &n_cfg;
    } else if (root == &n_cfg && type == 4 && index >= 0 && index < 2) {
        r = index == 0 ? (void *)&if_vendor : (void *)&if_storage;
        n = &n_if[index];
    } else if (root && root->level == 4 && type == 5 && index >= 0 && index < 3) {
        r = &eps[root->idx][index];
        n = &n_ep[root->idx][index];
        n->level = 5;
        n->idx = index;
    }
    if (r && node)
        *node = n;
    return (usbd_descriptors_t *)r;
}

/* for usbprobe (the car plan lists the dongle before CarPlay starts) */
usbd_device_descriptor_t *usbd_device_descriptor(struct usbd_device *d, struct usbd_desc_node **n)
{ return (usbd_device_descriptor_t *)usbd_parse_descriptors(d, NULL, 1, 0, n); }

char *usbd_string(struct usbd_device *d, _Uint8t idx, int langid)
{ (void)d; (void)langid; return idx == 1 ? "Magic Communication Tec." : idx == 2 ? "Auto Box" : NULL; }

usbd_configuration_descriptor_t *usbd_configuration_descriptor(struct usbd_device *d, _Uint8t cfg, struct usbd_desc_node **n)
{
    struct usbd_desc_node *dev;
    int k;
    unsigned char *c;
    if (!usbd_parse_descriptors(d, NULL, 1, 0, &dev))
        return NULL;
    for (k = 0; (c = (unsigned char *)usbd_parse_descriptors(d, dev, 2, k, n)) != NULL; k++)
        if (c[5] == cfg) /* bConfigurationValue */
            return (usbd_configuration_descriptor_t *)c;
    return NULL;
}

/* usbd_interface_descriptor / usbd_endpoint_descriptor: line by line as the
 * MIB's libusbdi.so.2 (Ghidra, both copies in the firmware): the endpoint is
 * found by its ADDRESS (byte 2), not by an index (runs 16/17) */
usbd_interface_descriptor_t *usbd_interface_descriptor(struct usbd_device *d, _Uint8t cfg, _Uint8t ifc, _Uint8t alt,
                                                       struct usbd_desc_node **n)
{
    struct usbd_desc_node *dev, *cn;
    unsigned char *c, *i;
    int k;
    if (!usbd_parse_descriptors(d, NULL, 1, 0, &dev))
        return NULL;
    for (k = 0; (c = (unsigned char *)usbd_parse_descriptors(d, dev, 2, k, &cn)) != NULL; k++) {
        if (c[5] != cfg)
            continue;
        for (k = 0; (i = (unsigned char *)usbd_parse_descriptors(d, cn, 4, k, n)) != NULL; k++)
            if (i[2] == ifc && i[3] == alt)
                return (usbd_interface_descriptor_t *)i;
        return NULL;
    }
    return NULL;
}

usbd_endpoint_descriptor_t *usbd_endpoint_descriptor(struct usbd_device *d, _Uint8t cfg, _Uint8t ifc, _Uint8t alt,
                                                     _Uint8t ep, struct usbd_desc_node **n)
{
    struct usbd_desc_node *in;
    unsigned char *e;
    int k;
    if (!usbd_interface_descriptor(d, cfg, ifc, alt, &in))
        return NULL;
    for (k = 0; (e = (unsigned char *)usbd_parse_descriptors(d, in, 5, k, n)) != NULL; k++)
        if (e[2] == ep) /* bEndpointAddress */
            return (usbd_endpoint_descriptor_t *)e;
    return NULL;
}

int usbd_open_pipe(struct usbd_device *d, usbd_descriptors_t *desc, struct usbd_pipe **p)
{
    struct usbd_pipe *pp;
    (void)d;
    /* as the MIB's libusbdi: a device (control pipe) or endpoint descriptor only */
    if (desc->endpoint.bDescriptorType != 1 && desc->endpoint.bDescriptorType != 5)
        return EINVAL;
    pp = calloc(1, sizeof(*pp));
    pp->addr = desc->endpoint.bDescriptorType == 5 ? desc->endpoint.bEndpointAddress : 0;
    pp->in = (pp->addr & 0x80) != 0;
    *p = pp;
    return EOK;
}
int usbd_abort_pipe(struct usbd_pipe *p) { p->aborted++; return EOK; }
int usbd_close_pipe(struct usbd_pipe *p) { free(p); return EOK; }
int usbd_reset_pipe(struct usbd_pipe *p) { (void)p; return EOK; }

struct usbd_urb *usbd_alloc_urb(struct usbd_urb *link) { (void)link; return calloc(1, sizeof(struct usbd_urb)); }
struct usbd_urb *usbd_free_urb(struct usbd_urb *u) { free(u); return NULL; }
void *usbd_alloc(size_t n) { return malloc(n); }
void usbd_free(void *p) { free(p); }

int usbd_setup_bulk(struct usbd_urb *u, _Uint32t flags, void *addr, _Uint32t len)
{ u->flags = flags; u->addr = addr; u->len = len; return EOK; }

int usbd_urb_status(struct usbd_urb *u, _Uint32t *status, _Uint32t *len)
{ *status = u->status; *len = u->got; return EOK; }

typedef struct {
    struct usbd_urb *u; struct usbd_pipe *p;
    void (*f)(struct usbd_urb *, struct usbd_pipe *, void *); void *h; _Uint32t to;
} job_t;

static void *complete(void *arg)
{
    job_t *j = (job_t *)arg;
    struct usbd_urb *u = j->u;
    int ab = j->p->aborted;
    usleep(1000 + (unsigned)(rand() % 3000));
    pthread_mutex_lock(&g_mx);
    if (j->p->in) {
        size_t left = g_opened ? g_size - g_pos : 0;
        if (j->to == USBD_TIME_INFINITY) { /* no timeout: until data or usbd_abort_pipe */
            while ((left = g_opened ? g_size - g_pos : 0) == 0 && j->p->aborted == ab) {
                pthread_mutex_unlock(&g_mx);
                usleep(5000);
                pthread_mutex_lock(&g_mx);
            }
        }
        if (left == 0 && j->to == USBD_TIME_INFINITY) {
            u->got = 0;
            u->status = USBD_STATUS_ABORTED;
        } else if (left > 0 && j->to != USBD_TIME_INFINITY && getenv("MOCKUSB_TIMEOUT_LOSS") && rand() % 8 == 0) {
            /* the car (run 18): a timeout that ends while data arrives loses it */
            size_t k = left < 16 ? left : 16;
            g_pos += k;
            u->got = 0;
            u->status = USBD_STATUS_TIMEOUT;
        } else if (left == 0) {
            pthread_mutex_unlock(&g_mx);
            usleep(j->to * 1000);
            pthread_mutex_lock(&g_mx);
            u->got = 0;
            /* MOCKUSB_TIMEOUT_ABORTED=1: io-usb might report a timed-out URB as aborted */
            u->status = getenv("MOCKUSB_TIMEOUT_ABORTED") ? USBD_STATUS_ABORTED : USBD_STATUS_TIMEOUT;
        } else {
            size_t n = 1 + (size_t)rand() % u->len; /* random chunking */
            const char *bps = getenv("MOCKUSB_BPS");
            if (bps && atol(bps) > 0) {
                if (n > 8192) n = 8192;
                pthread_mutex_unlock(&g_mx);
                usleep((useconds_t)(n * 1000000ULL / (unsigned long long)atol(bps)));
                pthread_mutex_lock(&g_mx);
                left = g_size - g_pos;
            }
            if (n > left) n = left;
            if (g_kf && g_pos == g_next_msg && g_kf_want && !g_kf_pos) {
                g_kf_want = 0; /* a keyframe answer starts here */
                g_kf_pos = 1;
            }
            if (g_kf_pos) {
                size_t k = g_kf_size - (g_kf_pos - 1);
                if (n > k) n = k;
                memcpy(u->addr, g_kf + g_kf_pos - 1, n);
                g_kf_pos = g_kf_pos - 1 + n == g_kf_size ? 0 : g_kf_pos + n;
                if (!g_kf_pos) g_kf_sent++;
            } else {
                /* cut at the next message start only while an answer waits */
                if (g_kf && g_kf_want && g_pos + n > g_next_msg && g_next_msg > g_pos) n = g_next_msg - g_pos;
                memcpy(u->addr, g_stream + g_pos, n);
                g_pos += n;
                while (g_kf && g_next_msg < g_pos && g_next_msg + 16 <= g_size) {
                    const unsigned char *h = g_stream + g_next_msg;
                    g_next_msg += 16 + (size_t)(h[4] | h[5] << 8 | h[6] << 16 | (unsigned)h[7] << 24);
                }
            }
            u->got = (_Uint32t)n;
            u->status = USBD_STATUS_CMP;
        }
    } else {
        const unsigned char *b = (const unsigned char *)u->addr;
        unsigned type = u->len >= 12 ? (unsigned)(b[8] | b[9] << 8) : 0xFFFF;
        if (g_outlog && type == 0x08 && u->len >= 20) /* a command: its number */
            fprintf(g_outlog, "OUT type 0x08 len %u command %u\n", u->len,
                    (unsigned)(b[16] | b[17] << 8 | b[18] << 16 | (unsigned)b[19] << 24));
        else if (g_outlog && type == 0x99 && u->len >= 20) { /* SendFile: the path, a 4-byte value */
            unsigned nl = (unsigned)(b[16] | b[17] << 8), cl;
            if (20 + nl + 4 <= u->len) {
                cl = (unsigned)(b[20 + nl] | b[21 + nl] << 8);
                fprintf(g_outlog, "OUT type 0x99 len %u file %.*s", u->len, (int)(nl ? nl - 1 : 0), (const char *)b + 20);
                if (cl == 4 && 20 + nl + 8 <= u->len)
                    fprintf(g_outlog, " = %u", (unsigned)(b[24 + nl] | b[25 + nl] << 8 | b[26 + nl] << 16 |
                                                        (unsigned)b[27 + nl] << 24));
                fprintf(g_outlog, "\n");
            } else {
                fprintf(g_outlog, "OUT type 0x99 len %u\n", u->len);
            }
        } else if (g_outlog && type == 0x01 && u->len >= 44) /* Open: phoneMode (the iPhone side) */
            fprintf(g_outlog, "OUT type 0x01 len %u phone_mode %u\n", u->len,
                    (unsigned)(b[40] | b[41] << 8 | b[42] << 16 | (unsigned)b[43] << 24));
        else if (g_outlog && type == 0x19) /* BoxSettings: the JSON */
            fprintf(g_outlog, "OUT type 0x19 len %u %.*s\n", u->len, (int)(u->len - 16), (const char *)b + 16);
        else if (g_outlog)
            fprintf(g_outlog, "OUT type 0x%02x len %u\n", type, u->len);
        if (type == 0x01) g_opened = 1;
        if (type == 0x08 && u->len >= 20 && b[16] == 12 && !b[17] && !b[18] && !b[19]) g_kf_want = 1;
        u->got = u->len;
        u->status = USBD_STATUS_CMP;
    }
    pthread_mutex_unlock(&g_mx);
    j->f(u, j->p, j->h);
    free(j);
    return NULL;
}

int usbd_io(struct usbd_urb *u, struct usbd_pipe *p, void (*f)(struct usbd_urb *, struct usbd_pipe *, void *),
            void *h, _Uint32t timeout)
{
    pthread_t t;
    job_t *j;
    /* as the MIB's libusbdi: endpoint pipes are asynchronous and need the
     * connection's event thread; the control pipe (address 0) is synchronous
     * and calls no callback - carplayd uses bulk pipes only */
    if (p->addr == 0)
        return ENOTSUP;
    j = malloc(sizeof(*j));
    j->u = u; j->p = p; j->f = f; j->h = h; j->to = timeout;
    pthread_create(&t, NULL, complete, j);
    pthread_detach(t);
    return EOK;
}
