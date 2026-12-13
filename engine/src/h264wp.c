/*
 * h264wp.c - see h264wp.h. Syntax references are to ITU-T H.264 (7.3.2.1.1
 * SPS, 7.3.2.2 PPS, 7.3.3 slice header, 7.3.3.2 pred_weight_table).
 */
#include "h264wp.h"

#include <string.h>

#define MAX_RBSP (1u << 20)

/* ---- bit reader over an RBSP (emulation prevention already removed) ---- */

typedef struct {
    const uint8_t *b;
    size_t len, pos; /* pos in bits */
    int err;
} br_t;

static unsigned br_u1(br_t *r)
{
    unsigned v;
    if (r->pos >= r->len * 8) {
        r->err = 1;
        return 0;
    }
    v = (r->b[r->pos >> 3] >> (7 - (r->pos & 7))) & 1u;
    r->pos++;
    return v;
}

static uint32_t br_u(br_t *r, unsigned n)
{
    uint32_t v = 0;
    while (n--)
        v = (v << 1) | br_u1(r);
    return v;
}

static uint32_t br_ue(br_t *r)
{
    unsigned zeros = 0;
    while (!br_u1(r) && !r->err)
        if (++zeros > 31) {
            r->err = 1;
            return 0;
        }
    return zeros ? ((1u << zeros) - 1u) + br_u(r, zeros) : 0;
}

static int32_t br_se(br_t *r)
{
    uint32_t k = br_ue(r);
    return (k & 1u) ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2);
}

/* ---- bit writer producing an escaped NAL (emulation prevention added) ---- */

typedef struct {
    uint8_t *out;
    size_t cap, len;
    unsigned acc, nacc, zeros;
    int err;
} bw_t;

static void bw_byte(bw_t *w, unsigned v)
{
    if (w->zeros >= 2 && v <= 3) {
        if (w->len >= w->cap) {
            w->err = 1;
            return;
        }
        w->out[w->len++] = 3;
        w->zeros = 0;
    }
    if (w->len >= w->cap) {
        w->err = 1;
        return;
    }
    w->out[w->len++] = (uint8_t)v;
    w->zeros = v == 0 ? w->zeros + 1 : 0;
}

static void bw_u1(bw_t *w, unsigned bit)
{
    w->acc = (w->acc << 1) | (bit & 1u);
    if (++w->nacc == 8) {
        bw_byte(w, w->acc & 0xFFu);
        w->acc = 0;
        w->nacc = 0;
    }
}

static void bw_u(bw_t *w, uint32_t v, unsigned n)
{
    while (n--)
        bw_u1(w, (v >> n) & 1u);
}

static void bw_ue(bw_t *w, uint32_t v)
{
    uint32_t x = v + 1;
    int n = 0;
    while ((x >> n) > 1)
        n++;
    for (int i = 0; i < n; i++)
        bw_u1(w, 0);
    for (int i = n; i >= 0; i--)
        bw_u1(w, (x >> i) & 1u);
}

/* copy reader bits [from, to) to the writer */
static void bw_copy_bits(bw_t *w, const br_t *r, size_t from, size_t to)
{
    while (from < to) {
        if (!(from & 7) && !w->nacc && from + 8 <= to) {
            bw_byte(w, r->b[from >> 3]); /* both byte-aligned: whole bytes */
            from += 8;
        } else {
            bw_u1(w, (r->b[from >> 3] >> (7 - (from & 7))) & 1u);
            from++;
        }
    }
}

/* ---- NAL <-> RBSP ---- */

static size_t unescape(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    size_t n = 0;
    unsigned zeros = 0;
    for (size_t i = 0; i < len; i++) {
        if (zeros >= 2 && in[i] == 3) {
            zeros = 0;
            continue;
        }
        if (n >= cap)
            return 0;
        out[n++] = in[i];
        zeros = in[i] == 0 ? zeros + 1 : 0;
    }
    return n;
}

/* position (in bits) of the rbsp_stop_one_bit: the last 1 bit */
static size_t stop_bit_pos(const uint8_t *b, size_t len)
{
    while (len && b[len - 1] == 0)
        len--;
    if (!len)
        return 0;
    for (unsigned i = 0; i < 8; i++)
        if (b[len - 1] & (1u << i))
            return (len - 1) * 8 + (7 - i);
    return 0;
}

/* ---- parsing ---- */

static void skip_scaling_list(br_t *r, int size)
{
    int last = 8, next = 8;
    for (int j = 0; j < size && !r->err; j++) {
        if (next != 0)
            next = (last + br_se(r) + 256) % 256;
        last = next == 0 ? last : next;
    }
}

/* parses the SPS into c; *poc_at / *poc_end: bit positions of
 * pic_order_cnt_type and the end of its type-0 field; returns the SPS id or -1 */
static int parse_sps(h264wp_ctx *c, br_t *r, size_t *poc_at, size_t *poc_end)
{
    h264wp_sps s;
    uint32_t id;

    memset(&s, 0, sizeof(s));
    s.profile_idc = (uint8_t)br_u(r, 8);
    br_u(r, 16); /* constraint flags, level */
    id = br_ue(r);
    s.chroma_format_idc = 1;
    switch (s.profile_idc) {
    case 100: case 110: case 122: case 244: case 44: case 83: case 86: case 118: case 128: case 138: case 139: case 134: case 135:
        s.chroma_format_idc = (uint8_t)br_ue(r);
        if (s.chroma_format_idc == 3)
            s.separate_colour_plane = (uint8_t)br_u1(r);
        br_ue(r); /* bit_depth_luma_minus8 */
        br_ue(r); /* bit_depth_chroma_minus8 */
        br_u1(r); /* qpprime_y_zero_transform_bypass_flag */
        if (br_u1(r)) { /* seq_scaling_matrix_present_flag */
            int n = s.chroma_format_idc != 3 ? 8 : 12;
            for (int i = 0; i < n; i++)
                if (br_u1(r))
                    skip_scaling_list(r, i < 6 ? 16 : 64);
        }
        break;
    default:
        break;
    }
    s.log2_max_frame_num = (uint8_t)(br_ue(r) + 4);
    *poc_at = r->pos;
    s.poc_type = (uint8_t)br_ue(r);
    if (s.poc_type == 0) {
        s.log2_max_poc_lsb = (uint8_t)(br_ue(r) + 4);
        *poc_end = r->pos;
    } else if (s.poc_type == 1) {
        uint32_t n;
        s.delta_pic_order_always_zero = (uint8_t)br_u1(r);
        br_se(r);
        br_se(r);
        n = br_ue(r);
        for (uint32_t i = 0; i < n && !r->err; i++)
            br_se(r);
    }
    br_ue(r); /* max_num_ref_frames */
    br_u1(r); /* gaps_in_frame_num_value_allowed_flag */
    s.width_mbs = (uint16_t)(br_ue(r) + 1);        /* pic_width_in_mbs_minus1 */
    s.height_map_units = (uint16_t)(br_ue(r) + 1); /* pic_height_in_map_units_minus1 */
    s.frame_mbs_only = (uint8_t)br_u1(r);
    if (r->err || id >= H264WP_MAX_SPS || s.log2_max_frame_num > 16 || s.log2_max_poc_lsb > 16) {
        c->errors++;
        return -1;
    }
    s.valid = 1;
    c->sps[id] = s;
    return (int)id;
}

/* Parses the PPS; returns the bit position of weighted_pred_flag, or 0. */
static size_t parse_pps(h264wp_ctx *c, br_t *r, uint32_t *id_out)
{
    h264wp_pps p;
    uint32_t id, sps_id;
    size_t wp_pos;

    memset(&p, 0, sizeof(p));
    id = br_ue(r);
    sps_id = br_ue(r);
    p.sps_id = (uint8_t)sps_id;
    p.cabac = (uint8_t)br_u1(r);
    p.bottom_field_pic_order = (uint8_t)br_u1(r);
    p.num_slice_groups = (uint8_t)(br_ue(r) + 1);
    if (p.num_slice_groups > 1) { /* FMO: Baseline only, never rewritten */
        c->errors++;
        return 0;
    }
    p.num_ref_idx_l0 = (uint8_t)(br_ue(r) + 1);
    p.num_ref_idx_l1 = (uint8_t)(br_ue(r) + 1);
    wp_pos = r->pos;
    p.weighted_pred = (uint8_t)br_u1(r);
    p.weighted_bipred = (uint8_t)br_u(r, 2);
    br_se(r); /* pic_init_qp_minus26 */
    br_se(r); /* pic_init_qs_minus26 */
    br_se(r); /* chroma_qp_index_offset */
    p.deblocking_control_present = (uint8_t)br_u1(r);
    br_u1(r); /* constrained_intra_pred_flag */
    p.redundant_pic_cnt_present = (uint8_t)br_u1(r);
    if (r->err || id >= H264WP_MAX_PPS || sps_id >= H264WP_MAX_SPS || p.num_ref_idx_l0 > 32) {
        c->errors++;
        return 0;
    }
    p.valid = 1;
    c->pps[id] = p;
    *id_out = id;
    return wp_pos;
}

/* ---- public ---- */

void h264wp_init(h264wp_ctx *c)
{
    memset(c, 0, sizeof(*c));
}

static size_t passthrough(const uint8_t *nal, size_t len, uint8_t *out, size_t outcap)
{
    if (len > outcap)
        return 0;
    memcpy(out, nal, len);
    return len;
}

static uint8_t g_rbsp[MAX_RBSP];

size_t h264wp_nal(h264wp_ctx *c, const uint8_t *nal, size_t len, uint8_t *out, size_t outcap)
{
    unsigned type, ref_idc;
    size_t rlen;
    br_t r;

    c->nals++;
    if (len < 2)
        return passthrough(nal, len, out, outcap);
    type = nal[0] & 0x1Fu;
    ref_idc = (nal[0] >> 5) & 3u;
    if (type != 1 && type != 5 && type != 7 && type != 8)
        return passthrough(nal, len, out, outcap);
    rlen = unescape(nal + 1, len - 1, g_rbsp, sizeof(g_rbsp));
    if (!rlen) {
        c->errors++;
        return passthrough(nal, len, out, outcap);
    }
    memset(&r, 0, sizeof(r));
    r.b = g_rbsp;
    r.len = rlen;

    if (type == 7) {
        size_t poc_at = 0, poc_end = 0, stop;
        int id = parse_sps(c, &r, &poc_at, &poc_end);
        bw_t w;
        if (id < 0 || !c->poc2 || c->sps[id].poc_type != 0 || !c->sps[id].frame_mbs_only)
            return passthrough(nal, len, out, outcap);
        stop = stop_bit_pos(g_rbsp, rlen);
        if (stop < poc_end) {
            c->errors++;
            return passthrough(nal, len, out, outcap);
        }
        /* ... pic_order_cnt_type = 2 (no further field) ..., the rest unchanged */
        memset(&w, 0, sizeof(w));
        w.out = out;
        w.cap = outcap;
        bw_byte(&w, nal[0]);
        w.zeros = 0;
        bw_copy_bits(&w, &r, 0, poc_at);
        bw_ue(&w, 2);
        bw_copy_bits(&w, &r, poc_end, stop);
        bw_u1(&w, 1); /* rbsp_stop_one_bit */
        while (w.nacc)
            bw_u1(&w, 0);
        if (w.err)
            return 0;
        c->sps[id].poc2 = 1;
        c->poc2_sps++;
        return w.len;
    }

    if (type == 8) {
        uint32_t id = 0;
        size_t wp_pos = parse_pps(c, &r, &id);
        h264wp_pps *p = &c->pps[id];
        const h264wp_sps *s;
        bw_t w;

        if (!wp_pos || !p->valid || p->weighted_pred)
            return passthrough(nal, len, out, outcap);
        s = &c->sps[p->sps_id];
        if (!s->valid || s->profile_idc < 100) /* Main/Baseline decode fine */
            return passthrough(nal, len, out, outcap);
        /* flip weighted_pred_flag, re-escape */
        g_rbsp[wp_pos >> 3] |= (uint8_t)(0x80u >> (wp_pos & 7));
        memset(&w, 0, sizeof(w));
        w.out = out;
        w.cap = outcap;
        bw_byte(&w, nal[0]);
        w.zeros = 0;
        for (size_t i = 0; i < rlen; i++)
            bw_byte(&w, g_rbsp[i]);
        if (w.err)
            return 0;
        p->fixed = 1;
        c->pps_fixed++;
        return w.len;
    }

    /* slice: a pred_weight_table for P slices of a PPS we fixed; without
     * pic_order_cnt_lsb when its SPS went to pic_order_cnt_type 2 */
    {
        uint32_t first_mb, slice_type, pps_id, num_l0 = 0;
        const h264wp_pps *p;
        const h264wp_sps *s;
        size_t ins, hdr_end, stop, poc_start = 0, poc_end = 0;
        int field = 0, need_wp, need_poc, inter, first_slice = 0;
        bw_t w;

        first_mb = br_ue(&r);
        slice_type = br_ue(&r) % 5;
        pps_id = br_ue(&r);
        if (r.err || pps_id >= H264WP_MAX_PPS || !c->pps[pps_id].valid)
            return passthrough(nal, len, out, outcap);
        p = &c->pps[pps_id];
        s = &c->sps[p->sps_id];
        if (first_mb == 0 && s->valid && !s->separate_colour_plane) { /* a picture starts: remember it */
            br_t f = r;
            unsigned fn = br_u(&f, s->log2_max_frame_num);
            if (!f.err) {
                c->last_valid = 1;
                c->last_ref = ref_idc != 0;
                c->last_sps = p->sps_id;
                c->last_frame_num = fn;
                c->last_marked = 0;
                c->last_long_term = -1;
                first_slice = 1;
            }
        }
        inter = slice_type == 0 || slice_type == 3; /* P / SP */
        need_wp = p->fixed && inter;
        need_poc = s->poc2;
        if (!s->valid) /* (the header is read anyway: h264wp_skip needs the marking) */
            return passthrough(nal, len, out, outcap);
        if (need_poc && (slice_type == 1 || !ref_idc)) {
            /* B or a non-reference frame: type 2 does not describe this stream */
            c->errors++;
            return passthrough(nal, len, out, outcap);
        }

        if (s->separate_colour_plane)
            br_u(&r, 2);
        br_u(&r, s->log2_max_frame_num); /* frame_num */
        if (!s->frame_mbs_only) {
            field = (int)br_u1(&r);
            if (field)
                br_u1(&r); /* bottom_field_flag */
        }
        if (type == 5)
            br_ue(&r); /* idr_pic_id */
        poc_start = r.pos;
        if (s->poc_type == 0) {
            br_u(&r, s->log2_max_poc_lsb);
            if (p->bottom_field_pic_order && !field)
                br_se(&r);
        } else if (s->poc_type == 1 && !s->delta_pic_order_always_zero) {
            br_se(&r);
            if (p->bottom_field_pic_order && !field)
                br_se(&r);
        }
        poc_end = r.pos;
        if (p->redundant_pic_cnt_present)
            br_ue(&r);
        if (inter) {
            num_l0 = p->num_ref_idx_l0;
            if (br_u1(&r)) /* num_ref_idx_active_override_flag */
                num_l0 = br_ue(&r) + 1;
            if (br_u1(&r)) { /* ref_pic_list_modification_flag_l0 */
                uint32_t idc;
                int guard = 0;
                do {
                    idc = br_ue(&r);
                    if (idc < 3)
                        br_ue(&r);
                } while (idc != 3 && !r.err && ++guard < 64);
            }
        }
        if (r.err || num_l0 > 32) {
            c->errors++;
            return passthrough(nal, len, out, outcap);
        }
        ins = r.pos; /* pred_weight_table goes here */

        /* parse the rest of the header to find where slice data starts */
        if (ref_idc) {
            int lt = -1;
            if (type == 5) {
                br_u1(&r); /* no_output_of_prior_pics_flag */
                if (br_u1(&r)) /* long_term_reference_flag */
                    lt = 0;
            } else if (br_u1(&r)) { /* adaptive_ref_pic_marking_mode_flag */
                uint32_t op;
                int guard = 0;
                do {
                    op = br_ue(&r);
                    if (op == 1 || op == 3)
                        br_ue(&r);
                    if (op == 2)
                        br_ue(&r);
                    if (op == 3)
                        br_ue(&r);
                    if (op == 6) /* this picture becomes long-term */
                        lt = (int)br_ue(&r);
                    if (op == 4)
                        br_ue(&r);
                } while (op != 0 && !r.err && ++guard < 64);
            }
            if (first_slice && !r.err) {
                c->last_marked = 1;
                c->last_long_term = lt;
            }
        }
        if (p->cabac && inter)
            br_ue(&r); /* cabac_init_idc (not in I / SI slices) */
        br_se(&r); /* slice_qp_delta */
        if (slice_type == 3) {
            br_u1(&r); /* sp_for_switch_flag */
            br_se(&r); /* slice_qs_delta */
        }
        if (slice_type == 4)
            br_se(&r); /* slice_qs_delta (SI) */
        if (p->deblocking_control_present && br_ue(&r) != 1) {
            br_se(&r);
            br_se(&r);
        }
        hdr_end = r.pos;
        if (!need_wp && !need_poc)
            return passthrough(nal, len, out, outcap);
        stop = stop_bit_pos(g_rbsp, rlen);
        if (r.err || stop < hdr_end) {
            c->errors++;
            return passthrough(nal, len, out, outcap);
        }

        memset(&w, 0, sizeof(w));
        w.out = out;
        w.cap = outcap;
        bw_byte(&w, nal[0]);
        w.zeros = 0;
        if (need_poc) {
            bw_copy_bits(&w, &r, 0, poc_start);
            bw_copy_bits(&w, &r, poc_end, ins);
        } else {
            bw_copy_bits(&w, &r, 0, ins);
        }
        if (need_wp) { /* neutral pred_weight_table */
            bw_ue(&w, 0); /* luma_log2_weight_denom */
            if (!s->separate_colour_plane && s->chroma_format_idc != 0)
                bw_ue(&w, 0); /* chroma_log2_weight_denom */
            for (uint32_t i = 0; i < num_l0; i++) {
                bw_u1(&w, 0); /* luma_weight_l0_flag */
                if (!s->separate_colour_plane && s->chroma_format_idc != 0)
                    bw_u1(&w, 0); /* chroma_weight_l0_flag */
            }
        }
        bw_copy_bits(&w, &r, ins, hdr_end);
        if (p->cabac) {
            /* new cabac_alignment_one_bits, then the byte-aligned slice data
             * (and stop bit / cabac_zero_words) unchanged */
            size_t data = (hdr_end + 7) & ~(size_t)7;
            while (w.nacc)
                bw_u1(&w, 1);
            for (size_t i = data >> 3; i < rlen; i++)
                bw_byte(&w, g_rbsp[i]);
        } else {
            bw_copy_bits(&w, &r, hdr_end, stop);
            bw_u1(&w, 1); /* rbsp_stop_one_bit */
            while (w.nacc)
                bw_u1(&w, 0);
        }
        if (w.err)
            return 0;
        if (need_wp)
            c->slices_fixed++;
        if (need_poc)
            c->poc2_slices++;
        return w.len;
    }
}

/* ---- the "nothing changed" picture ---- */

static void bw_se(bw_t *w, int32_t v)
{
    bw_ue(w, v > 0 ? (uint32_t)(2 * v - 1) : (uint32_t)(-2 * v));
}

/* a 4-byte start code, raw (no emulation prevention) */
static void bw_start(bw_t *w)
{
    static const uint8_t sc[4] = {0, 0, 0, 1};
    for (int i = 0; i < 4; i++) {
        if (w->len >= w->cap) {
            w->err = 1;
            return;
        }
        w->out[w->len++] = sc[i];
    }
    w->zeros = 0;
}

static void bw_trailing(bw_t *w)
{
    bw_u1(w, 1); /* rbsp_stop_one_bit */
    while (w->nacc)
        bw_u1(w, 0);
}

size_t h264wp_skip(h264wp_ctx *c, uint8_t *out, size_t outcap)
{
    const h264wp_sps *s;
    unsigned mbs, chroma;
    bw_t w;

    if (!c->last_valid || !c->last_ref || !c->last_marked || c->last_sps >= H264WP_MAX_SPS || c->pps[H264WP_SKIP_PPS].valid)
        return 0;
    s = &c->sps[c->last_sps];
    if (!s->valid || s->separate_colour_plane || !(s->poc2 || s->poc_type == 2))
        return 0;
    mbs = (unsigned)s->width_mbs * s->height_map_units * (s->frame_mbs_only ? 1u : 2u);
    chroma = s->chroma_format_idc != 0;
    memset(&w, 0, sizeof(w));
    w.out = out;
    w.cap = outcap;

    /* PPS (7.3.2.2), CAVLC, no High-profile extension */
    bw_start(&w);
    bw_byte(&w, 0x68); /* nal_ref_idc 3, type 8 */
    w.zeros = 0;
    bw_ue(&w, H264WP_SKIP_PPS);  /* pic_parameter_set_id */
    bw_ue(&w, c->last_sps);      /* seq_parameter_set_id */
    bw_u1(&w, 0);                /* entropy_coding_mode_flag: CAVLC */
    bw_u1(&w, 0);                /* bottom_field_pic_order_in_frame_present_flag */
    bw_ue(&w, 0);                /* num_slice_groups_minus1 */
    bw_ue(&w, 0);                /* num_ref_idx_l0_default_active_minus1 */
    bw_ue(&w, 0);                /* num_ref_idx_l1_default_active_minus1 */
    bw_u1(&w, 1);                /* weighted_pred_flag (see h264wp.h: the Tegra bug) */
    bw_u(&w, 0, 2);              /* weighted_bipred_idc */
    bw_se(&w, 0);                /* pic_init_qp_minus26 */
    bw_se(&w, 0);                /* pic_init_qs_minus26 */
    bw_se(&w, 0);                /* chroma_qp_index_offset */
    bw_u1(&w, 1);                /* deblocking_filter_control_present_flag */
    bw_u1(&w, 0);                /* constrained_intra_pred_flag */
    bw_u1(&w, 0);                /* redundant_pic_cnt_present_flag */
    bw_trailing(&w);

    /* P slice, every macroblock skipped (7.3.3, 7.3.4) */
    bw_start(&w);
    bw_byte(&w, 0x01); /* nal_ref_idc 0, type 1 */
    w.zeros = 0;
    bw_ue(&w, 0);                /* first_mb_in_slice */
    bw_ue(&w, 5);                /* slice_type: P (all slices of the picture) */
    bw_ue(&w, H264WP_SKIP_PPS);  /* pic_parameter_set_id */
    bw_u(&w, (c->last_frame_num + 1) & ((1u << s->log2_max_frame_num) - 1), s->log2_max_frame_num);
    if (!s->frame_mbs_only)
        bw_u1(&w, 0);            /* field_pic_flag */
    /* POC type 2: nothing; no redundant_pic_cnt */
    bw_u1(&w, 0);                /* num_ref_idx_active_override_flag (1 reference) */
    bw_u1(&w, 1);                /* ref_pic_list_modification_flag_l0: the last picture first */
    if (c->last_long_term < 0) {
        bw_ue(&w, 0);            /* modification_of_pic_nums_idc 0: CurrPicNum - 1 */
        bw_ue(&w, 0);            /* abs_diff_pic_num_minus1 */
    } else {
        bw_ue(&w, 2);            /* modification_of_pic_nums_idc 2: a long-term picture */
        bw_ue(&w, (uint32_t)c->last_long_term); /* long_term_pic_num */
    }
    bw_ue(&w, 3);                /* end of the list modification */
    bw_ue(&w, 0);                /* luma_log2_weight_denom */
    if (chroma)
        bw_ue(&w, 0);            /* chroma_log2_weight_denom */
    bw_u1(&w, 0);                /* luma_weight_l0_flag */
    if (chroma)
        bw_u1(&w, 0);            /* chroma_weight_l0_flag */
    /* nal_ref_idc 0: no dec_ref_pic_marking; CAVLC: no cabac_init_idc */
    bw_se(&w, 0);                /* slice_qp_delta */
    bw_ue(&w, 1);                /* disable_deblocking_filter_idc: off */
    bw_ue(&w, mbs);              /* slice_data: mb_skip_run = every macroblock */
    bw_trailing(&w);
    if (w.err)
        return 0;
    c->skips++;
    return w.len;
}
