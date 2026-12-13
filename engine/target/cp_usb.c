/* cp_usb.c - see cp_usb.h (moved from cpdongle.c) */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/usbdi.h>

#include "cp_usb.h"

#define RX_SIZE (64 * 1024)

/* ---------------- synchronous transfers on top of usbd_io ---------------- */

typedef struct {
    pthread_mutex_t mx;
    pthread_cond_t cv;
    int done;
} waiter;

static void io_done(struct usbd_urb *urb, struct usbd_pipe *pipe, void *handle)
{
    waiter *w = (waiter *)handle;
    (void)urb; (void)pipe;
    pthread_mutex_lock(&w->mx);
    w->done = 1;
    pthread_cond_signal(&w->cv);
    pthread_mutex_unlock(&w->mx);
}

typedef struct {
    struct usbd_pipe *pipe;
    struct usbd_urb *urb;
    unsigned char *buf; /* usbd_alloc()ed, DMA-safe */
    size_t cap;
    waiter w;
} xfer;

static int xfer_init(xfer *x, struct usbd_pipe *pipe, size_t cap)
{
    memset(x, 0, sizeof(*x));
    x->pipe = pipe;
    x->cap = cap;
    x->urb = usbd_alloc_urb(NULL);
    x->buf = usbd_alloc(cap);
    pthread_mutex_init(&x->w.mx, NULL);
    pthread_cond_init(&x->w.cv, NULL);
    return x->urb && x->buf ? 0 : -1;
}

/* Returns bytes transferred (>= 0), or -1 on error/timeout. */
static long xfer_run(xfer *x, int in, size_t len, unsigned timeout_ms, int *timed_out)
{
    _Uint32t status = 0, got = 0;
    int rc;

    *timed_out = 0;
    /* the flags the MIB's own bulk drivers use (devb-umass, devnp-ecmplus,
     * decompiled): IN 5 = URB_DIR_IN | URB_SHORT_XFER_OK, OUT 2 = URB_DIR_OUT */
    usbd_setup_bulk(x->urb, in ? (URB_DIR_IN | URB_SHORT_XFER_OK) : URB_DIR_OUT, x->buf, (_Uint32t)len);
    pthread_mutex_lock(&x->w.mx);
    x->w.done = 0;
    rc = usbd_io(x->urb, x->pipe, io_done, &x->w, timeout_ms ? timeout_ms : USBD_TIME_INFINITY);
    if (rc != EOK) {
        pthread_mutex_unlock(&x->w.mx);
        return -1;
    }
    while (!x->w.done)
        pthread_cond_wait(&x->w.cv, &x->w.mx);
    pthread_mutex_unlock(&x->w.mx);
    usbd_urb_status(x->urb, &status, &got);
    if ((status & USBD_URB_STATUS_MASK) == USBD_STATUS_TIMEOUT ||
        (status & USBD_URB_STATUS_MASK) == USBD_STATUS_ABORTED) {
        /* our timeout ran out: io-usb may report it as either (only the
         * client library is in the firmware) - no data yet, not an error */
        *timed_out = 1;
        return (long)got;
    }
    if ((status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP) {
        if ((status & USBD_USB_STATUS_MASK) == USBD_STATUS_STALL)
            usbd_reset_pipe(x->pipe);
        return -1;
    }
    return (long)got;
}

/* ---------------- device discovery ---------------- */

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
#define MAX_INST 8
static usbd_device_instance_t g_insts[MAX_INST];
static int g_ninst, g_removed;

static void on_insert(struct usbd_connection *c, usbd_device_instance_t *inst)
{
    (void)c;
    pthread_mutex_lock(&g_mx);
    /* QNX reports one instance per interface; the dongle has a vendor (0xFF)
     * interface for CarPlay and a mass-storage one owned by devb-umass. */
    if (g_ninst < MAX_INST)
        g_insts[g_ninst++] = *inst;
    printf("dongle instance: bus %u dev %u %04x:%04x class %02x cfg %u iface %u\n", inst->path,
           inst->devno, (unsigned)inst->ident.vendor, (unsigned)inst->ident.device,
           (unsigned)inst->ident.dclass, (unsigned)inst->config, (unsigned)inst->iface);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mx);
}

static struct usbd_pipe *volatile g_in_pipe; /* the open dongle's bulk IN: ended on removal */

static void on_remove(struct usbd_connection *c, usbd_device_instance_t *inst)
{
    (void)c;
    if (inst->ident.vendor == CARLINKIT_VID) {
        printf("dongle removed\n");
        g_removed = 1;
        if (g_in_pipe)
            usbd_abort_pipe(g_in_pipe); /* a read without timeout must not wait for a gone device */
    }
}


static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

struct cp_usb {
    struct usbd_connection *conn;
    struct usbd_device *dev;
    struct usbd_pipe *pin, *pout;
    xfer in, out;
};

/* The interface's bulk IN and OUT endpoints. The MIB's libusbdi (decompiled,
 * build/fw .../libusbdi.so.2): usbd_endpoint_descriptor()'s "endpoint" is the
 * endpoint ADDRESS (it compares bEndpointAddress), not an index - runs 16/17
 * asked for 0..2 and never got IN 0x81 ("no vendor bulk interface"). So the
 * interface node's endpoint children are walked by index with
 * usbd_parse_descriptors(); failing that, every address is asked for. */
static void find_bulk(struct usbd_device *dev, _Uint8t cfg, _Uint8t ifn, _Uint8t alt, struct usbd_desc_node *ifnode,
                      int verbose, usbd_endpoint_descriptor_t **in, usbd_endpoint_descriptor_t **out)
{
    struct usbd_desc_node *n;
    int k;
    *in = *out = NULL;
    for (k = 0; ifnode && k < 32; k++) {
        usbd_endpoint_descriptor_t *ed =
            (usbd_endpoint_descriptor_t *)usbd_parse_descriptors(dev, ifnode, USB_DESC_ENDPOINT, k, &n);
        if (!ed)
            break;
        if (verbose)
            printf("    ep %d: 0x%02x attr %02x maxpkt %u\n", k, ed->bEndpointAddress, ed->bmAttributes,
                   ed->wMaxPacketSize);
        if ((ed->bmAttributes & 3) != USB_ATTRIB_BULK)
            continue;
        if (ed->bEndpointAddress & USB_ENDPOINT_IN)
            *in = ed;
        else
            *out = ed;
    }
    for (k = 1; k < 16 && !(*in && *out); k++) { /* by address: 0x01..0x0F, 0x81..0x8F */
        usbd_endpoint_descriptor_t *o = usbd_endpoint_descriptor(dev, cfg, ifn, alt, (_Uint8t)k, &n);
        usbd_endpoint_descriptor_t *e = usbd_endpoint_descriptor(dev, cfg, ifn, alt, (_Uint8t)(k | USB_ENDPOINT_IN), &n);
        if (!*out && o && (o->bmAttributes & 3) == USB_ATTRIB_BULK)
            *out = o;
        if (!*in && e && (e->bmAttributes & 3) == USB_ATTRIB_BULK)
            *in = e;
    }
}

cp_usb *cp_usb_open(const char *path, int wait_s, volatile int *stop)
{
    usbd_device_ident_t ident = { CARLINKIT_VID, USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD,
                                  USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD };
    usbd_funcs_t funcs = { _USBDI_NFUNCS, on_insert, on_remove, NULL };
    usbd_connect_parm_t parm;
    struct usbd_desc_node *node;
    usbd_endpoint_descriptor_t *ep_in = NULL, *ep_out = NULL;
    int cfgv, iface = -1, alt, i, pass, cur_cfg = 0, rc;
    double start;
    cp_usb *u = calloc(1, sizeof(*u));

    if (!u)
        return NULL;
    pthread_mutex_lock(&g_mx);
    g_ninst = 0;
    g_removed = 0;
    pthread_mutex_unlock(&g_mx);
    memset(&parm, 0, sizeof(parm));
    parm.path = path;
    parm.vusb = USB_VERSION;
    parm.vusbd = USBD_VERSION;
    parm.ident = &ident;
    parm.funcs = &funcs;
    parm.connect_wait = 5;
    rc = usbd_connect(&parm, &u->conn);
    if (rc != EOK) {
        printf("RESULT FAIL usbd_connect(%s): %s\n", path, strerror(rc));
        free(u);
        return NULL;
    }
    if (wait_s >= 0)
        printf("waiting up to %d s for the dongle on %s...\n", wait_s, path);
    else
        printf("waiting for the dongle on %s...\n", path);
    pthread_mutex_lock(&g_mx);
    start = now_s();
    while (!g_ninst && (wait_s < 0 || now_s() - start < wait_s) && !(stop && *stop)) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 1;
        pthread_cond_timedwait(&g_cv, &g_mx, &ts);
    }
    pthread_mutex_unlock(&g_mx);
    if (!g_ninst) {
        printf("RESULT FAIL no dongle (VID 1314) on %s\n", path);
        usbd_disconnect(u->conn);
        free(u);
        return NULL;
    }
    { /* let all interface instances arrive, then prefer the vendor one */
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);
    }
    rc = -1;
    for (pass = 0; pass < 2 && rc != EOK; pass++) {
        for (i = 0; i < g_ninst && rc != EOK; i++) {
            int vendor = g_insts[i].ident.dclass == 0xFF;
            if ((pass == 0) != vendor)
                continue;
            rc = usbd_attach(u->conn, &g_insts[i], 0, &u->dev);
            printf("usbd_attach(iface %u, class %02x): %s\n", (unsigned)g_insts[i].iface,
                   (unsigned)g_insts[i].ident.dclass, rc == EOK ? "ok" : strerror(rc));
            if (rc == EOK)
                cur_cfg = (int)g_insts[i].config;
        }
    }
    if (rc != EOK) {
        printf("RESULT FAIL usbd_attach on every interface instance\n");
        usbd_disconnect(u->conn);
        free(u);
        return NULL;
    }

    /* Find the vendor-specific interface with one bulk IN and one bulk OUT;
     * failing that, like AutoKit (which ignores the class), any interface
     * with both except mass storage. */
    for (pass = 0; pass < 2 && iface < 0; pass++)
    for (cfgv = 1; cfgv <= 2 && iface < 0; cfgv++) {
        usbd_configuration_descriptor_t *cd = usbd_configuration_descriptor(u->dev, (_Uint8t)cfgv, &node);
        if (!cd)
            continue;
        for (i = 0; i < cd->bNumInterfaces && iface < 0; i++) {
            for (alt = 0; alt < 4 && iface < 0; alt++) {
                usbd_interface_descriptor_t *id =
                    usbd_interface_descriptor(u->dev, (_Uint8t)cfgv, (_Uint8t)i, (_Uint8t)alt, &node);
                if (!id)
                    break;
                if (pass == 0)
                    printf("  cfg %d iface %d alt %d class 0x%02x eps %u\n", cfgv, i, alt,
                           id->bInterfaceClass, id->bNumEndpoints);
                if (pass == 0 ? id->bInterfaceClass != 0xFF : id->bInterfaceClass == 0x08)
                    continue;
                find_bulk(u->dev, (_Uint8t)cfgv, (_Uint8t)i, (_Uint8t)alt, node, pass == 0, &ep_in, &ep_out);
                if (ep_in && ep_out) {
                    iface = i;
                    /* Re-selecting the configuration would disturb devb-umass on
                     * the storage interface: only do it if not already active. */
                    if (cur_cfg != cfgv)
                        printf("select_config(%d): %s\n", cfgv,
                               usbd_select_config(u->dev, (_Uint8t)cfgv) == EOK ? "ok" : "failed");
                    if (alt != 0)
                        usbd_select_interface(u->dev, (_Uint8t)i, (_Uint8t)alt);
                    printf("using cfg %d iface %d alt %d, IN 0x%02x OUT 0x%02x (maxpkt %u)\n", cfgv, i,
                           alt, ep_in->bEndpointAddress, ep_out->bEndpointAddress, ep_in->wMaxPacketSize);
                }
            }
        }
    }
    if (iface < 0) {
        printf("RESULT FAIL no vendor bulk interface\n");
        cp_usb_close(u);
        return NULL;
    }
    if ((rc = usbd_open_pipe(u->dev, (usbd_descriptors_t *)ep_in, &u->pin)) != EOK ||
        (rc = usbd_open_pipe(u->dev, (usbd_descriptors_t *)ep_out, &u->pout)) != EOK) {
        printf("RESULT FAIL usbd_open_pipe: %s\n", strerror(rc));
        cp_usb_close(u);
        return NULL;
    }
    if (xfer_init(&u->in, u->pin, RX_SIZE) || xfer_init(&u->out, u->pout, 4096)) {
        printf("RESULT FAIL usbd_alloc\n");
        cp_usb_close(u);
        return NULL;
    }
    g_in_pipe = u->pin;
    return u;
}

long cp_usb_read(cp_usb *u, const uint8_t **data, unsigned timeout_ms)
{
    int to;
    long n = xfer_run(&u->in, 1, u->in.cap, timeout_ms, &to);
    *data = u->in.buf;
    return n;
}

int cp_usb_write(cp_usb *u, const uint8_t *b, size_t n)
{
    int to;
    if (n > u->out.cap)
        return -1;
    memcpy(u->out.buf, b, n);
    return xfer_run(&u->out, 0, n, 1000, &to) == (long)n ? 0 : -1;
}

int cp_usb_removed(cp_usb *u)
{
    (void)u;
    return g_removed;
}

void cp_usb_cancel(cp_usb *u)
{
    if (u && u->pin)
        usbd_abort_pipe(u->pin);
}

void cp_usb_close(cp_usb *u)
{
    if (!u)
        return;
    g_in_pipe = NULL;
    /* the MIB's usbd_close_pipe refuses (EBUSY) while a transfer is pending */
    if (u->pin) {
        usbd_abort_pipe(u->pin);
        usbd_close_pipe(u->pin);
    }
    if (u->pout) {
        usbd_abort_pipe(u->pout);
        usbd_close_pipe(u->pout);
    }
    if (u->dev)
        usbd_detach(u->dev);
    if (u->conn)
        usbd_disconnect(u->conn);
    free(u);
}
