/*
 * qsh_als_proto.h - Pure C11 zero-allocation QRTR v1 + QMI SNS_CLIENT_SVC (400) + QSH Protobuf
 * codec for Qualcomm SM8550 ADSP Ambient Light Sensor (and 3D Accelerometer).
 *
 * Strictly matches:
 *   - Linux net/qrtr/qrtr.c (struct qrtr_hdr_v1, struct qrtr_ctrl_pkt)
 *   - QMI SNS_CLIENT_SVC_ID_V01 (400), REQ=0x0020, REPORT_IND=0x0021, JUMBO_IND=0x0022
 *   - Qualcomm SEE/QSH sns_client.proto, sns_suid.proto, sns_std.proto, sns_std_sensor.proto
 *
 * Tested offline on host with Clang ASan + UBSan (tests/test_qsh_als_host.c).
 */
#ifndef QSH_ALS_PROTO_H
#define QSH_ALS_PROTO_H

#include <stdint.h>
#include <stddef.h>
#include "qsh_pb.h"

/* QRTR v1 wire constants */
#define QRTR_VERSION_1              1U
#define QRTR_TYPE_DATA              1U
#define QRTR_TYPE_HELLO             2U
#define QRTR_TYPE_BYE               3U
#define QRTR_TYPE_NEW_SERVER        4U
#define QRTR_TYPE_DEL_SERVER        5U
#define QRTR_TYPE_DEL_CLIENT        6U
#define QRTR_TYPE_RESUME_TX         7U
#define QRTR_TYPE_EXIT              8U
#define QRTR_TYPE_PING              9U
#define QRTR_TYPE_NEW_LOOKUP        10U
#define QRTR_TYPE_DEL_LOOKUP        11U

#define QRTR_NODE_BCAST             0xFFFFFFFFU
#define QRTR_PORT_CTRL              0xFFFFFFFEU
#define QRTR_NODE_APSS              1U
#define QRTR_CLIENT_PORT            0x4001U

/* QMI SNS_CLIENT_SVC_V01 constants */
#define QMI_TYPE_REQ                0U
#define QMI_TYPE_RESP               2U
#define QMI_TYPE_IND                4U

#define QMI_SNS_CLIENT_SVC_ID       400U /* 0x0190 */
#define QMI_SNS_CLIENT_REQ_MSG      0x0020U
#define QMI_SNS_CLIENT_REPORT_IND   0x0021U
#define QMI_SNS_CLIENT_JUMBO_IND    0x0022U

/* QSH / SEE message IDs */
#define QSH_SUID_LOOKUP_LOW         0xABABABABABABABABULL
#define QSH_SUID_LOOKUP_HIGH        0xABABABABABABABABULL
#define QSH_MSGID_SUID_REQ          512U
#define QSH_MSGID_SUID_EVENT        768U
#define QSH_MSGID_STD_SENSOR_CFG    513U
#define QSH_MSGID_STD_ON_CHANGE_CFG 514U
#define QSH_MSGID_STD_SENSOR_EVENT  1025U

typedef struct _QSH_SUID {
    uint64_t low;
    uint64_t high;
} QSH_SUID;

typedef struct _QRTR_HDR_V1 {
    uint32_t version;
    uint32_t type;
    uint32_t src_node_id;
    uint32_t src_port_id;
    uint32_t confirm_rx;
    uint32_t size;
    uint32_t dst_node_id;
    uint32_t dst_port_id;
} QRTR_HDR_V1;
_Static_assert(sizeof(QRTR_HDR_V1) == 32, "QRTR_HDR_V1 size");

typedef struct _QRTR_CTRL_PKT {
    uint32_t cmd;
    uint32_t service;
    uint32_t instance;
    uint32_t node;
    uint32_t port;
} QRTR_CTRL_PKT;
_Static_assert(sizeof(QRTR_CTRL_PKT) == 20, "QRTR_CTRL_PKT size");

static inline uint16_t qsh_rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t qsh_rd32(const uint8_t *p) {
    return (uint32_t)qsh_rd16(p) | ((uint32_t)qsh_rd16(p + 2) << 16);
}
static inline void qsh_wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU); p[1] = (uint8_t)(v >> 8);
}
static inline void qsh_wr32(uint8_t *p, uint32_t v) {
    qsh_wr16(p, (uint16_t)(v & 0xFFFFU)); qsh_wr16(p + 2, (uint16_t)(v >> 16));
}

/* Encode QRTR v1 packet into out (returns padded wire length, or 0 on error) */
static inline size_t qsh_qrtr_encode(uint8_t *out, size_t cap,
                                     uint32_t type, uint32_t src_node, uint32_t src_port,
                                     uint32_t dst_node, uint32_t dst_port,
                                     const uint8_t *payload, uint32_t payload_len) {
    size_t padded = (payload_len + 3U) & ~(size_t)3U;
    if (!out || cap < 32U + padded) return 0U;
    qsh_wr32(out +  0, QRTR_VERSION_1);
    qsh_wr32(out +  4, type);
    qsh_wr32(out +  8, src_node);
    qsh_wr32(out + 12, src_port);
    qsh_wr32(out + 16, 0U);
    qsh_wr32(out + 20, payload_len);
    qsh_wr32(out + 24, dst_node);
    qsh_wr32(out + 28, dst_port);
    for (size_t i = 0; i < payload_len; i++) out[32U + i] = payload[i];
    for (size_t i = payload_len; i < padded; i++) out[32U + i] = 0U;
    return 32U + padded;
}

static inline size_t qsh_qrtr_encode_hello(uint8_t *out, size_t cap) {
    uint8_t ctrl[20];
    for (size_t i = 0; i < sizeof(ctrl); i++) ctrl[i] = 0U;
    qsh_wr32(ctrl + 0, QRTR_TYPE_HELLO);
    return qsh_qrtr_encode(out, cap, QRTR_TYPE_HELLO, QRTR_NODE_APSS, QRTR_PORT_CTRL,
                           QRTR_NODE_BCAST, QRTR_PORT_CTRL, ctrl, sizeof(ctrl));
}

/* Encode sns_client_request_msg (exact fixed32 msg_id + susp_config + sns_std_request) */
static inline size_t qsh_pb_encode_client_req(uint8_t *out, size_t cap,
                                              QSH_SUID suid, uint32_t msg_id,
                                              const uint8_t *inner_payload, size_t inner_len) {
    qshpb_writer w;
    qshpb_writer_init(&w, out, cap);
    size_t m1 = 0, m3 = 0, m4 = 0;

    /* field 1: sns_std_suid suid */
    qshpb_submsg_begin(&w, 1U, &m1);
    qshpb_put_fixed64(&w, 1U, suid.low);
    qshpb_put_fixed64(&w, 2U, suid.high);
    qshpb_submsg_end(&w, m1);

    /* field 2: fixed32 msg_id (NOTE: wire type I32 per sns_client.proto!) */
    qshpb_put_fixed32(&w, 2U, msg_id);

    /* field 3: suspend_config (client_proc_type=0 APSS, delivery_type=0 WAKEUP) */
    qshpb_submsg_begin(&w, 3U, &m3);
    qshpb_put_uint64(&w, 1U, 0U);
    qshpb_put_uint64(&w, 2U, 0U);
    qshpb_submsg_end(&w, m3);

    /* field 4: sns_std_request request { bytes payload = 2; } */
    qshpb_submsg_begin(&w, 4U, &m4);
    if (inner_payload && inner_len > 0U) {
        qshpb_put_bytes(&w, 2U, inner_payload, inner_len);
    }
    qshpb_submsg_end(&w, m4);

    return (w.err == QSHPB_OK) ? w.pos : 0U;
}

static inline size_t qsh_pb_encode_suid_lookup(uint8_t *out, size_t cap, const char *data_type) {
    uint8_t inner[64];
    qshpb_writer iw;
    qshpb_writer_init(&iw, inner, sizeof(inner));
    size_t slen = 0;
    while (data_type && data_type[slen]) slen++;
    qshpb_put_bytes(&iw, 1U, (const uint8_t *)data_type, slen);
    qshpb_put_bool(&iw, 2U, 0); /* register_updates = false */
    qshpb_put_bool(&iw, 3U, 1); /* default_only = true */
    if (iw.err != QSHPB_OK) return 0U;
    QSH_SUID s = { QSH_SUID_LOOKUP_LOW, QSH_SUID_LOOKUP_HIGH };
    return qsh_pb_encode_client_req(out, cap, s, QSH_MSGID_SUID_REQ, inner, iw.pos);
}

static inline size_t qsh_pb_encode_on_change_enable(uint8_t *out, size_t cap, QSH_SUID sensor_suid) {
    /* SNS_STD_SENSOR_MSGID_SNS_STD_ON_CHANGE_CONFIG (514) takes empty payload */
    return qsh_pb_encode_client_req(out, cap, sensor_suid, QSH_MSGID_STD_ON_CHANGE_CFG, NULL, 0U);
}

/* Encode SNS_STD_SENSOR_MSGID_SNS_STD_SENSOR_CONFIG (513): required float sample_rate = 1 */
static inline size_t qsh_pb_encode_std_sensor_cfg(uint8_t *out, size_t cap,
                                                  QSH_SUID sensor_suid, float sample_rate_hz) {
    uint8_t inner[16];
    qshpb_writer iw;
    qshpb_writer_init(&iw, inner, sizeof(inner));
    qshpb_put_fixed32(&iw, 1U, qshpb_f32_to_bits(sample_rate_hz));
    if (iw.err != QSHPB_OK) return 0U;
    return qsh_pb_encode_client_req(out, cap, sensor_suid, QSH_MSGID_STD_SENSOR_CFG, inner, iw.pos);
}

static inline int qsh_suid_eq(QSH_SUID a, QSH_SUID b) {
    return (a.low == b.low) && (a.high == b.high);
}

static inline int16_t qsh_clamp_accel_mg(float v) {
    if (v > 16000.0f) return 16000;
    if (v < -16000.0f) return -16000;
    return (v >= 0.0f) ? (int16_t)(v + 0.5f) : (int16_t)(v - 0.5f);
}

/* Convert Xiaomi Pad 6S Pro (sheng) QSH proper acceleration (m/s^2, calibrated Android
 * portrait frame: +X_qsh = landscape UP, +Y_qsh = landscape LEFT, +Z_qsh = out of screen)
 * to Windows Landscape HID 3D Accelerometer gravity vector (milli-G: +X = right, +Y = up,
 * +Z = out of screen; upright landscape = (0, -1000, 0), flat face-up = (0, 0, -1000)). */
static inline void qsh_accel_ms2_to_win_mg(float ax_ms2, float ay_ms2, float az_ms2, int16_t out_mg[3]) {
    const float scale = 1000.0f / 9.80665f;
    out_mg[0] = qsh_clamp_accel_mg( ay_ms2 * scale);
    out_mg[1] = qsh_clamp_accel_mg(-ax_ms2 * scale);
    out_mg[2] = qsh_clamp_accel_mg(-az_ms2 * scale);
}

/* OPD2404 (OnePlus Pad Pro) QSH "accel" / "gyro" mount orientation.
 *
 * OPD2404 is a landscape-first tablet (native 3000x2120 panel):
 *     Windows landscape frame: +X = right along the 3000px long edge,
 *                              +Y = up along the 2120px short edge (front camera up),
 *                              +Z = out of the screen.
 *
 * The stock icm4x607 registry carries orient {x=-x, y=-y, z=+z}.  ADSP applies that
 * orient to the raw ICM4x607 axes, but the resulting QSH stream is expressed in
 * Qualcomm's Android-portrait sensor frame (identical to the frame documented by
 * upstream SharkyWoA/QcomSensors for sheng):
 *     +X_qsh = landscape UP    (= +Y_win)
 *     +Y_qsh = landscape LEFT  (= -X_win)
 *     +Z_qsh = out of screen   (= +Z_win)
 *
 * So QSH -> Windows is the proper +90 deg rotation about +Z:
 *     R = [ 0 -1  0 ]        v_win = R * v_qsh = (-y_qsh, +x_qsh, +z_qsh)
 *         [ 1  0  0 ]
 *         [ 0  0  1 ]
 *
 * Windows HID accelerometers report the gravity vector (flat face-up = (0,0,-1000),
 * upright landscape = (0,-1000,0), right-edge-down portrait = (+1000,0,0)), which is
 * the negative of Android proper acceleration R * a_qsh:
 *     G_win = -R * a_qsh = (+ay_qsh, -ax_qsh, -az_qsh).
 * The gyrometer is an axial vector: same proper rotation R, no gravity negation:
 *     w_win = R * w_qsh = (-wy_qsh, +wx_qsh, +wz_qsh). */
static inline int16_t qsh_clamp_accel_i64(int64_t v) {
    if (v > 16000) return 16000;
    if (v < -16000) return -16000;
    return (int16_t)v;
}

static inline void qsh_accel_opd2404_ms2_to_win_mg(float ax_ms2, float ay_ms2, float az_ms2, int16_t out_mg[3]) {
    const float scale = 1000.0f / 9.80665f;
    out_mg[0] = qsh_clamp_accel_mg( ay_ms2 * scale);
    out_mg[1] = qsh_clamp_accel_mg(-ax_ms2 * scale);
    out_mg[2] = qsh_clamp_accel_mg(-az_ms2 * scale);
}

/* Integer path used by the live QSH event decoder (inputs are milli-m/s^2). */
static inline int16_t qsh_accel_axis_milli_to_mg(int64_t scaled) {
    int64_t v = (scaled >= 0) ? ((scaled + 4903LL) / 9807LL)
                              : -(((-scaled) + 4903LL) / 9807LL);
    return qsh_clamp_accel_i64(v);
}

static inline void qsh_accel_opd2404_milli_to_win_mg(const int32_t milli[3], int16_t out_mg[3]) {
    int64_t mx = (int64_t)milli[0] * 1000LL;
    int64_t my = (int64_t)milli[1] * 1000LL;
    int64_t mz = (int64_t)milli[2] * 1000LL;
    out_mg[0] = qsh_accel_axis_milli_to_mg( my); /* +ay_qsh */
    out_mg[1] = qsh_accel_axis_milli_to_mg(-mx); /* -ax_qsh */
    out_mg[2] = qsh_accel_axis_milli_to_mg(-mz); /* -az_qsh */
}

static inline int32_t qsh_clamp_mdps_i64(int64_t v) {
    if (v > 2000000000LL) return 2000000000;
    if (v < -2000000000LL) return -2000000000;
    return (int32_t)v;
}

/* QSH gyro (milli-rad/s) -> Windows HID 3D Gyrometer (millideg/s) with axis remap. */
static inline void qsh_gyro_opd2404_milli_to_win_mdps(const int32_t milli_rad_s[3], int32_t out_mdps[3]) {
    int64_t x = ((int64_t)milli_rad_s[0] * 57296LL) / 1000LL;
    int64_t y = ((int64_t)milli_rad_s[1] * 57296LL) / 1000LL;
    int64_t z = ((int64_t)milli_rad_s[2] * 57296LL) / 1000LL;
    out_mdps[0] = qsh_clamp_mdps_i64(-y); /* -wy_qsh */
    out_mdps[1] = qsh_clamp_mdps_i64( x); /* +wx_qsh */
    out_mdps[2] = qsh_clamp_mdps_i64( z); /* +wz_qsh */
}

/* ---- Ambient light lux mapping + adaptive brightness smoothing ---- */
typedef struct {
    uint32_t value_q8;      /* filtered lux, Q8 fixed point */
    uint32_t reported;      /* last value emitted to the HID stack */
    uint64_t last_ms;
    uint64_t last_emit_ms;
    uint8_t  init;
} QSH_ALS_FILTER;

static inline uint32_t qsh_als_mlux_to_lux(int32_t mlux) {
    if (mlux <= 0) return 0U;
    int64_t lux = ((int64_t)mlux + 500LL) / 1000LL;
    if (lux > 100000LL) lux = 100000LL;
    return (uint32_t)lux;
}

/* Round-to-lux + clamp to the HID logical max (100000), then asymmetric time-based
 * EMA (fast rise tau=120 ms, slower fall tau=420 ms) with a 1% / 1-lux deadband and
 * 1 s heartbeat for tiny but persistent changes.  A gap > 1.5 s (standby resume or
 * sensor idle) snaps directly to the fresh reading.  Returns filtered lux; *emit_out
 * is 1 when the HID report should be pushed. */
static inline uint32_t qsh_als_filter_step(QSH_ALS_FILTER *f, int32_t mlux, uint64_t now_ms, int *emit_out) {
    uint32_t raw = qsh_als_mlux_to_lux(mlux);
    if (!f->init) {
        f->init = 1;
        f->value_q8 = raw << 8;
        f->reported = raw;
        f->last_ms = now_ms;
        f->last_emit_ms = now_ms;
        if (emit_out) *emit_out = 1;
        return raw;
    }
    uint64_t dt = (now_ms > f->last_ms) ? (now_ms - f->last_ms) : 0ULL;
    f->last_ms = now_ms;
    if (dt > 1500ULL) {
        f->value_q8 = raw << 8;
    } else {
        if (dt < 10ULL) dt = 10ULL;
        uint32_t cur = f->value_q8 >> 8;
        uint32_t tau = (raw > cur) ? 120U : 420U;
        uint32_t alpha = (uint32_t)((dt << 16) / (dt + tau));
        if (alpha < 64U) alpha = 64U;
        if (alpha > 65536U) alpha = 65536U;
        int64_t diff = ((int64_t)raw << 8) - (int64_t)f->value_q8;
        int64_t step = (diff * (int64_t)alpha) >> 16;
        if (step == 0 && diff != 0) step = (diff > 0) ? 1 : -1;
        f->value_q8 = (uint32_t)((int64_t)f->value_q8 + step);
    }
    uint32_t out = (f->value_q8 + 128U) >> 8;
    if (out > 100000U) out = 100000U;
    uint32_t last = f->reported;
    uint32_t d = (out > last) ? (out - last) : (last - out);
    uint32_t thresh = last / 100U;
    if (thresh < 1U) thresh = 1U;
    int emit = 0;
    if (d >= thresh) emit = 1;
    else if (d >= 1U && now_ms >= f->last_emit_ms + 1000ULL) emit = 1;
    if (emit) {
        f->reported = out;
        f->last_emit_ms = now_ms;
    }
    if (emit_out) *emit_out = emit;
    return out;
}

static inline uint64_t qsh_accel_pack(const int16_t mg[3]) {
    return ((uint64_t)(uint16_t)mg[0]) |
           (((uint64_t)(uint16_t)mg[1]) << 16) |
           (((uint64_t)(uint16_t)mg[2]) << 32);
}

static inline void qsh_accel_unpack(uint64_t packed, int16_t out_mg[3]) {
    out_mg[0] = (int16_t)(uint16_t)(packed & 0xFFFFU);
    out_mg[1] = (int16_t)(uint16_t)((packed >> 16) & 0xFFFFU);
    out_mg[2] = (int16_t)(uint16_t)((packed >> 32) & 0xFFFFU);
}

/* Wrap serialized sns_client_request_msg in QMI SNS_CLIENT_REQ_V01 (0x0020) TLV 0x01 */
static inline size_t qsh_qmi_encode_sns_req(uint8_t *out, size_t cap, uint16_t txn_id,
                                            const uint8_t *pb, uint16_t pb_len) {
    uint16_t tlv_val_len = (uint16_t)(2U + pb_len);
    uint16_t msg_len = (uint16_t)(3U + tlv_val_len);
    if (!out || cap < (size_t)(7U + msg_len)) return 0U;
    out[0] = QMI_TYPE_REQ;
    qsh_wr16(out + 1, txn_id);
    qsh_wr16(out + 3, QMI_SNS_CLIENT_REQ_MSG);
    qsh_wr16(out + 5, msg_len);
    /* TLV 0x01: u16 array_len + bytes */
    out[7] = 0x01U;
    qsh_wr16(out + 8, tlv_val_len);
    qsh_wr16(out + 10, pb_len);
    for (uint16_t i = 0; i < pb_len; i++) out[12U + i] = pb[i];
    return (size_t)(7U + msg_len);
}

/* Extract protobuf payload from QMI SNS_CLIENT_REPORT_IND (0x0021) or JUMBO_IND (0x0022) */
static inline int qsh_qmi_extract_ind_pb(const uint8_t *qmi, size_t qmi_len,
                                         uint64_t *client_id_out,
                                         const uint8_t **pb_out, size_t *pb_len_out) {
    if (!qmi || qmi_len < 7U || !pb_out || !pb_len_out) return -1;
    uint8_t type = qmi[0];
    uint16_t msg_id = qsh_rd16(qmi + 3);
    uint16_t msg_len = qsh_rd16(qmi + 5);
    if (type != QMI_TYPE_IND) return -2;
    if (msg_id != QMI_SNS_CLIENT_REPORT_IND && msg_id != QMI_SNS_CLIENT_JUMBO_IND) return -3;
    if (7U + (size_t)msg_len > qmi_len) return -4;

    size_t pos = 7U, end = 7U + (size_t)msg_len;
    int found_pb = 0;
    while (pos + 3U <= end) {
        uint8_t tag = qmi[pos];
        uint16_t len = qsh_rd16(qmi + pos + 1);
        pos += 3U;
        if (pos + len > end) return -5;
        if (tag == 0x01U && len == 8U && client_id_out) {
            uint64_t lo = qsh_rd32(qmi + pos);
            uint64_t hi = qsh_rd32(qmi + pos + 4);
            *client_id_out = lo | (hi << 32);
        } else if (tag == 0x02U && len >= 2U) {
            /* OPD2404 encodes the array as u16 len + bytes; accept u32-len or raw fallback too */
            const uint8_t *arr = qmi + pos;
            size_t asz = (size_t)len;
            if (asz >= 2U && (size_t)qsh_rd16(arr) == asz - 2U) {
                *pb_out = arr + 2U; *pb_len_out = asz - 2U; found_pb = 1;
            } else if (asz >= 4U && (size_t)qsh_rd32(arr) == asz - 4U) {
                *pb_out = arr + 4U; *pb_len_out = asz - 4U; found_pb = 1;
            } else {
                *pb_out = arr; *pb_len_out = asz; found_pb = 1;
            }
        }
        pos += len;
    }
    return found_pb ? 0 : -6;
}

#define QSH_MAX_CLIENT_EVENTS 20u

typedef struct _QSH_CLIENT_EVENT {
    uint32_t msg_id;
    uint32_t pay_len;
    uint32_t pay_w0;
    uint32_t pay_w1;
    int      has_suid_resp;
    char     suid_data_type[32];
    QSH_SUID found_suid;
    int      has_sensor_data;
    uint32_t data_count;
    float    data[4];
    uint32_t accuracy;
} QSH_CLIENT_EVENT;

typedef struct _QSH_EVENT_LIST {
    QSH_SUID src_suid;
    uint32_t count;
    QSH_CLIENT_EVENT ev[QSH_MAX_CLIENT_EVENTS];
} QSH_EVENT_LIST;

typedef struct _QSH_EVENT_PARSED {
    QSH_SUID src_suid;
    int      has_suid_resp;
    char     suid_data_type[32];
    QSH_SUID found_suid;
    int      has_sensor_data;
    uint32_t data_count;
    float    data[4];
    uint32_t accuracy;
} QSH_EVENT_PARSED;

/* Placeholder SUIDs used by OPD2404 registry defaults (0x1111... / 0xADDEADDE...):
 * all four 32-bit words identical. Real runtime SUIDs are random 128-bit values. */
static inline int qsh_suid_is_placeholder(uint64_t lo, uint64_t hi) {
    uint32_t a = (uint32_t)lo, b = (uint32_t)(lo >> 32);
    uint32_t c = (uint32_t)hi, d = (uint32_t)(hi >> 32);
    if (!a && !b && !c && !d) return 1;
    return (a == b && b == c && c == d) ? 1 : 0;
}

static inline int qsh_pb_parse_suid_msg(qshpb_reader *r, QSH_SUID *out) {
    uint32_t f = 0, w = 0;
    int rc, got = 0;
    out->low = 0; out->high = 0;
    while ((rc = qshpb_next_field(r, &f, &w)) == QSHPB_OK) {
        if (f == 1U && w == QSHPB_WT_I64) {
            if (qshpb_get_fixed64(r, w, &out->low) != QSHPB_OK) return -1;
            got |= 1;
        } else if (f == 1U && w == QSHPB_WT_VARINT) {
            uint64_t v = 0;
            if (qshpb_get_uint64(r, w, &v) != QSHPB_OK) return -1;
            out->low = v; got |= 1;
        } else if (f == 2U && w == QSHPB_WT_I64) {
            if (qshpb_get_fixed64(r, w, &out->high) != QSHPB_OK) return -1;
            got |= 2;
        } else if (f == 2U && w == QSHPB_WT_VARINT) {
            uint64_t v = 0;
            if (qshpb_get_uint64(r, w, &v) != QSHPB_OK) return -1;
            out->high = v; got |= 2;
        } else {
            if (qshpb_skip(r, w) != QSHPB_OK) return -1;
        }
    }
    return (rc == QSHPB_END && got == 3) ? 0 : -1;
}

/* Decode ONE sns_client_event payload into a freshly-zeroed QSH_CLIENT_EVENT. */
static inline void qsh_pb_parse_one_event_payload(uint32_t msg_id, const uint8_t *pay, size_t plen,
                                                  QSH_CLIENT_EVENT *ce) {
    qshpb_reader sr;
    uint32_t sf = 0, sw = 0;
    int rc;
    int have_any_suid = 0;
    ce->msg_id = msg_id;
    ce->pay_len = (uint32_t)plen;
    if (pay && plen >= 4U) ce->pay_w0 = qsh_rd32(pay);
    if (pay && plen >= 8U) ce->pay_w1 = qsh_rd32(pay + 4U);
    if ((msg_id == QSH_MSGID_SUID_EVENT || msg_id == 1024U) && pay && plen > 0U) {
        qshpb_reader_init(&sr, pay, plen);
        while ((rc = qshpb_next_field(&sr, &sf, &sw)) == QSHPB_OK) {
            if (sf == 1U && sw == QSHPB_WT_LEN) {
                const uint8_t *dt = NULL; size_t dlen = 0;
                if (qshpb_get_bytes(&sr, sw, &dt, &dlen) != QSHPB_OK) break;
                size_t cpy = (dlen < sizeof(ce->suid_data_type) - 1U) ? dlen : (sizeof(ce->suid_data_type) - 1U);
                for (size_t k = 0; k < cpy; k++) ce->suid_data_type[k] = (char)dt[k];
                while (cpy > 0U && ce->suid_data_type[cpy - 1U] == 0) cpy--;
                ce->suid_data_type[cpy] = 0;
            } else if (sf == 2U && sw == QSHPB_WT_LEN) {
                qshpb_reader ssub;
                QSH_SUID t;
                if (qshpb_get_submsg(&sr, sw, &ssub) == QSHPB_OK && qsh_pb_parse_suid_msg(&ssub, &t) == 0) {
                    if (!have_any_suid) {
                        ce->found_suid = t;
                        have_any_suid = 1;
                    } else if (qsh_suid_is_placeholder(ce->found_suid.low, ce->found_suid.high) &&
                               !qsh_suid_is_placeholder(t.low, t.high)) {
                        /* Prefer a real SUID over a registry placeholder anywhere in the list */
                        ce->found_suid = t;
                    }
                }
            } else {
                if (qshpb_skip(&sr, sw) != QSHPB_OK) break;
            }
        }
        ce->has_suid_resp = have_any_suid;
    } else if ((msg_id == QSH_MSGID_STD_SENSOR_EVENT || msg_id == 1028U || msg_id == 1029U) && pay && plen > 0U) {
        qshpb_reader_init(&sr, pay, plen);
        while ((rc = qshpb_next_field(&sr, &sf, &sw)) == QSHPB_OK) {
            if (sf == 1U && sw == QSHPB_WT_LEN) {
                const uint8_t *fp = NULL; size_t flen = 0;
                if (qshpb_get_bytes(&sr, sw, &fp, &flen) != QSHPB_OK) break;
                size_t cnt = flen / 4U;
                for (size_t k = 0; k < cnt && ce->data_count < 4U; k++)
                    ce->data[ce->data_count++] = qshpb_f32_from_bits(qsh_rd32(fp + k * 4U));
                if (cnt) ce->has_sensor_data = 1;
            } else if (sf == 1U && sw == QSHPB_WT_I32) {
                uint32_t bits = 0;
                if (qshpb_get_fixed32(&sr, sw, &bits) != QSHPB_OK) break;
                if (ce->data_count < 4U) ce->data[ce->data_count++] = qshpb_f32_from_bits(bits);
                ce->has_sensor_data = 1;
            } else if (sf == 2U && sw == QSHPB_WT_VARINT) {
                uint64_t st = 0;
                if (qshpb_get_uint64(&sr, sw, &st) != QSHPB_OK) break;
                ce->accuracy = (uint32_t)st;
            } else {
                if (qshpb_skip(&sr, sw) != QSHPB_OK) break;
            }
        }
    }
}

/* Parse EVERY client event in sns_client_event_msg into an independent QSH_CLIENT_EVENT.
 * A single indication can carry many events (OPD2404 batches SUID lookup updates), each
 * with its own msg_id / data_type / SUID; never merge fields across events. */
static inline int qsh_pb_parse_client_events(const uint8_t *pb, size_t pb_len, QSH_EVENT_LIST *out) {
    if (!pb || !out) return -1;
    for (size_t i = 0; i < sizeof(*out); i++) ((uint8_t *)out)[i] = 0;
    qshpb_reader r;
    uint32_t f = 0, w = 0;
    int rc;

    /* Pass 1: locate top-level src SUID (field 1) regardless of field ordering */
    qshpb_reader_init(&r, pb, pb_len);
    while ((rc = qshpb_next_field(&r, &f, &w)) == QSHPB_OK) {
        if (f == 1U && w == QSHPB_WT_LEN) {
            qshpb_reader sub;
            if (qshpb_get_submsg(&r, w, &sub) == QSHPB_OK) {
                QSH_SUID t;
                if (qsh_pb_parse_suid_msg(&sub, &t) == 0) out->src_suid = t;
            }
        } else {
            if (qshpb_skip(&r, w) != QSHPB_OK) break;
        }
    }

    /* Pass 2: decode every client event (field 2) independently */
    qshpb_reader_init(&r, pb, pb_len);
    while ((rc = qshpb_next_field(&r, &f, &w)) == QSHPB_OK) {
        if (f == 2U && w == QSHPB_WT_LEN) {
            qshpb_reader ev;
            if (qshpb_get_submsg(&r, w, &ev) != QSHPB_OK) break;
            uint32_t ef = 0, ew = 0, msg_id = 0;
            const uint8_t *pay = NULL;
            size_t plen = 0;
            int erc;
            while ((erc = qshpb_next_field(&ev, &ef, &ew)) == QSHPB_OK) {
                if (ef == 1U && ew == QSHPB_WT_I32) {
                    if (qshpb_get_fixed32(&ev, ew, &msg_id) != QSHPB_OK) break;
                } else if (ef == 1U && ew == QSHPB_WT_VARINT) {
                    uint64_t v = 0;
                    if (qshpb_get_uint64(&ev, ew, &v) != QSHPB_OK) break;
                    msg_id = (uint32_t)v;
                } else if (ef == 3U && ew == QSHPB_WT_LEN) {
                    if (qshpb_get_bytes(&ev, ew, &pay, &plen) != QSHPB_OK) break;
                } else {
                    if (qshpb_skip(&ev, ew) != QSHPB_OK) break;
                }
            }
            if (pay && plen > 0U && out->count < QSH_MAX_CLIENT_EVENTS) {
                QSH_CLIENT_EVENT *ce = &out->ev[out->count];
                for (size_t i = 0; i < sizeof(*ce); i++) ((uint8_t *)ce)[i] = 0;
                qsh_pb_parse_one_event_payload(msg_id, pay, plen, ce);
                out->count++;
            }
        } else {
            if (qshpb_skip(&r, w) != QSHPB_OK) break;
        }
    }
    return (out->count > 0u || out->src_suid.low || out->src_suid.high) ? 0 : -1;
}

/* Legacy single-event view (first SUID resp / first sensor data in the message) */
static inline int qsh_pb_parse_client_event(const uint8_t *pb, size_t pb_len, QSH_EVENT_PARSED *out) {
    if (!pb || !out) return -1;
    for (size_t i = 0; i < sizeof(*out); i++) ((uint8_t *)out)[i] = 0;
    QSH_EVENT_LIST lst;
    if (qsh_pb_parse_client_events(pb, pb_len, &lst) != 0) return -1;
    out->src_suid = lst.src_suid;
    for (uint32_t i = 0; i < lst.count; i++) {
        const QSH_CLIENT_EVENT *ce = &lst.ev[i];
        if (ce->has_suid_resp && !out->has_suid_resp) {
            out->has_suid_resp = 1;
            out->found_suid = ce->found_suid;
            for (size_t k = 0; k < sizeof(out->suid_data_type); k++) out->suid_data_type[k] = ce->suid_data_type[k];
        }
        if (ce->has_sensor_data && !out->has_sensor_data) {
            out->has_sensor_data = 1;
            out->data_count = ce->data_count;
            out->accuracy = ce->accuracy;
            for (size_t k = 0; k < 4U; k++) out->data[k] = ce->data[k];
        }
    }
    return (out->has_suid_resp || out->has_sensor_data || out->suid_data_type[0] ||
            out->src_suid.low || out->src_suid.high) ? 0 : -1;
}

#endif /* QSH_ALS_PROTO_H */
