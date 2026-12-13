/*
 * h264wp.h - H.264 stream fix-up for the Tegra 2 hardware decoder.
 *
 * On the MIB1 High (OMX.Nvidia.h264.decode), High-profile streams whose PPS
 * has weighted_pred_flag = 0 decode to wrong, run-to-run different pictures,
 * while the same streams with weighted prediction decode bit-exact (car test
 * 2026-10-30, W10/W11 vs U10). This rewrites such streams so the decoder sees
 * explicit weighted prediction with neutral weights:
 *   - PPS: weighted_pred_flag 0 -> 1 (a single bit, length unchanged)
 *   - P slices: an all-default pred_weight_table (log2 denominators 0, no
 *     explicit weights) is inserted into the slice header.
 * By H.264 8.4.2.3 that gives weight 1 / offset 0, i.e. the same samples as
 * default prediction, so the decoded pictures are identical.
 *
 * poc2 (set it after h264wp_init): pic_order_cnt_type 0 -> 2. The real
 * CarPlay stream uses type 0; the Tegra decoder then holds ~12 frames (run 18:
 * 497 ms feed->output, the same decoder 61 ms with type 2). For a stream of
 * I/P reference frames only (CarPlay: max_num_reorder_frames 0, every frame
 * nal_ref_idc 1, no B) type 2 gives the same order: the SPS gets type 2
 * without log2_max_pic_order_cnt_lsb, every slice loses pic_order_cnt_lsb.
 * A B slice or a non-reference frame stops it (counted in errors).
 *
 * Works on one NAL unit at a time (without start code). No allocation.
 * Plain C99 for the Kali tests and the QNX 6.5 toolchain.
 */
#ifndef H264WP_H
#define H264WP_H

#include <stddef.h>
#include <stdint.h>

#define H264WP_MAX_SPS 32
#define H264WP_MAX_PPS 256

typedef struct {
    uint8_t valid, profile_idc, chroma_format_idc, separate_colour_plane;
    uint8_t log2_max_frame_num, poc_type, log2_max_poc_lsb, delta_pic_order_always_zero;
    uint8_t frame_mbs_only;
    uint16_t width_mbs, height_map_units; /* pic_width_in_mbs, pic_height_in_map_units */
    uint8_t poc2; /* written to the decoder as pic_order_cnt_type 2 (slices still carry the lsb) */
} h264wp_sps;

typedef struct {
    uint8_t valid, sps_id, cabac, bottom_field_pic_order, redundant_pic_cnt_present;
    uint8_t deblocking_control_present, weighted_pred, weighted_bipred, num_slice_groups;
    uint8_t num_ref_idx_l0, num_ref_idx_l1;
    uint8_t fixed; /* weighted_pred_flag was 0 and is set to 1 by us */
} h264wp_pps;

typedef struct {
    h264wp_sps sps[H264WP_MAX_SPS];
    h264wp_pps pps[H264WP_MAX_PPS];
    unsigned long nals, pps_fixed, slices_fixed, errors;
    int poc2;                 /* convert pic_order_cnt_type 0 -> 2 (see above) */
    unsigned long poc2_sps, poc2_slices;
    /* the last picture seen (its first slice), for h264wp_skip */
    int last_valid, last_ref;
    int last_marked;          /* its dec_ref_pic_marking was read */
    int last_long_term;       /* -1 short-term, else its LongTermFrameIdx */
    unsigned last_sps, last_frame_num;
    unsigned long skips;
} h264wp_ctx;

void h264wp_init(h264wp_ctx *c);

/*
 * Process one NAL unit (first byte = NAL header). Writes the NAL to out
 * (unchanged, or rewritten) and returns its length, or 0 if out is too small.
 * A NAL that cannot be parsed is passed through unchanged (c->errors counts it).
 * out needs at most len + 64 + len / 128 bytes.
 */
size_t h264wp_nal(h264wp_ctx *c, const uint8_t *nal, size_t len, uint8_t *out, size_t outcap);

/*
 * A "nothing changed" picture after the last one seen (Annex-B, 4-byte start
 * codes): our own PPS (id H264WP_SKIP_PPS, CAVLC, the last picture's SPS) and
 * one P slice with every macroblock skipped, nal_ref_idc 0, frame_num =
 * the last reference frame_num + 1, whose only reference is the last picture
 * (ref_pic_list_modification: the iPhone marks pictures long-term with
 * MMCO 6, so list position 0 would be an older picture otherwise). A non-reference picture changes neither
 * the reference pictures nor frame_num, so the stream after it decodes
 * exactly as without it; it shows the same picture again. Used to make the
 * Tegra decoder hand out a picture it holds until the next one arrives
 * (docs/NVDEC_RESEARCH.md). Returns 0 when it cannot be made: no picture
 * yet, the last one not a reference picture, POC type 0/1 as the decoder
 * sees it, separate colour planes, the phone using PPS id 255, out too small.
 * out needs 64 bytes.
 */
#define H264WP_SKIP_PPS 255
size_t h264wp_skip(h264wp_ctx *c, uint8_t *out, size_t outcap);

#endif
