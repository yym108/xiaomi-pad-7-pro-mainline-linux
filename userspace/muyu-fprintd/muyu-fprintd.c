/*
 * muyu-fprintd - Native net.reactivated.Fprint D-Bus daemon for Xiaomi Pad 7 Pro (muyu)
 *
 * Bridges mainline Linux (GPIO 55/117 + QTEE fpcmuy TA + KeyMint/Gatekeeper HAT)
 * directly to the standard freedesktop.org fprintd D-Bus API so KDE Plasma 6
 * kscreenlocker, System Settings, Polkit, and pam_fprintd.so work out of the box.
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <pwd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/eventfd.h>
#include <linux/gpio.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>

#include "MinkCom.h"
#include "IClientEnv.h"
#include "IQSEEComCompatAppLoader.h"
#include "IQSEEComCompat.h"

extern int init(void);
extern void deinit(void);

#define MBN_PATH      "/usr/lib/firmware/qcom/sm8635/muyu/fpcmuy.mbn"
#define DB_DIR        "/var/lib/muyu-fp"
#define DB_PATH       "/var/lib/muyu-fp/user_0.db"
#define FINGERS_PATH  "/var/lib/muyu-fp/fingers.txt"
#define RST_GPIO      55
#define IRQ_GPIO      117
#define MAX_CHUNK     0xfff80u

#define MANAGER_PATH  "/net/reactivated/Fprint/Manager"
#define DEVICE_PATH   "/net/reactivated/Fprint/Device/0"
#define IFACE_MANAGER "net.reactivated.Fprint.Manager"
#define IFACE_DEVICE  "net.reactivated.Fprint.Device"
#define ERR_PREFIX    "net.reactivated.Fprint.Error."

#define NUM_ENROLL_STAGES 25

typedef struct __attribute__((packed)) {
    uint8_t  version;
    uint64_t challenge;
    uint64_t user_id;
    uint64_t authenticator_id;
    uint32_t authenticator_type;
    uint64_t timestamp;
    uint8_t  hmac[32];
} hw_auth_token_t;
_Static_assert(sizeof(hw_auth_token_t) == 69, "hw_auth_token_t must be 69 bytes");

enum notify_kind {
    NOTIFY_VERIFY_STATUS = 1,
    NOTIFY_ENROLL_STATUS = 2,
    NOTIFY_FINGER_PRESENT = 3,
    NOTIFY_FINGER_NEEDED = 4,
};

typedef struct {
    int kind;
    char status[64];
    bool flag;
} notify_msg_t;

typedef struct {
    /* QTEE / GPIO */
    Object root_env;
    Object client_env;
    Object loader;
    Object ctrl;
    Object km;
    bool hw_ready;
    bool rpmb_started;
    int rst_fd;
    int irq_fd;
    time_t loaded_db_mtime;
    off_t loaded_db_size;

    /* D-Bus & event loop */
    sd_bus *bus;
    sd_event *event;
    int notify_pipe[2];
    int cancel_fd;

    /* Claim & worker state */
    char claimed_sender[128];
    char claimed_user[128];
    char active_finger[64];
    bool finger_present;
    bool finger_needed;

    pthread_t worker;
    bool worker_running;
    bool is_enrolling;
    volatile bool cancel_req;
} daemon_t;

static daemon_t g_d;

/* ---------- Helpers ---------- */

static int64_t now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void post_notify(int kind, const char *status, bool flag) {
    notify_msg_t m;
    memset(&m, 0, sizeof(m));
    m.kind = kind;
    if (status) snprintf(m.status, sizeof(m.status), "%s", status);
    m.flag = flag;
    ssize_t w = write(g_d.notify_pipe[1], &m, sizeof(m));
    (void)w;
}

static void cancel_reset(void) {
    uint64_t v;
    while (read(g_d.cancel_fd, &v, sizeof(v)) > 0) {}
    g_d.cancel_req = false;
}

static void cancel_signal(void) {
    g_d.cancel_req = true;
    uint64_t one = 1;
    ssize_t w = write(g_d.cancel_fd, &one, sizeof(one));
    (void)w;
}

/* ---------- GPIO ---------- */

static int gpio_find_tlmm(char *out_path, size_t out_sz) {
    for (int i = 0; i < 8; i++) {
        char p[64];
        snprintf(p, sizeof(p), "/dev/gpiochip%d", i);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        struct gpiochip_info info = {0};
        if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 && info.lines >= 150) {
            snprintf(out_path, out_sz, "%s", p);
            close(fd);
            return 0;
        }
        close(fd);
    }
    return -1;
}

static int fpc_gpio_setup(void) {
    char chip[64] = {0};
    if (gpio_find_tlmm(chip, sizeof(chip)) < 0) return -1;
    int cfd = open(chip, O_RDONLY);
    if (cfd < 0) { perror("open gpiochip"); return -1; }

    struct gpio_v2_line_request rreq = {0};
    rreq.offsets[0] = RST_GPIO;
    rreq.num_lines = 1;
    snprintf(rreq.consumer, sizeof(rreq.consumer), "muyu_fprintd_rst");
    rreq.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
    if (ioctl(cfd, GPIO_V2_GET_LINE_IOCTL, &rreq) < 0) { close(cfd); return -1; }
    g_d.rst_fd = rreq.fd;

    struct gpio_v2_line_request ireq = {0};
    ireq.offsets[0] = IRQ_GPIO;
    ireq.num_lines = 1;
    snprintf(ireq.consumer, sizeof(ireq.consumer), "muyu_fprintd_irq");
    ireq.config.flags = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_EDGE_RISING | GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
    if (ioctl(cfd, GPIO_V2_GET_LINE_IOCTL, &ireq) < 0) { close(cfd); return -1; }
    g_d.irq_fd = ireq.fd;
    close(cfd);

    struct gpio_v2_line_values v = { .mask = 1 };
    v.bits = 1; ioctl(g_d.rst_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v); usleep(3000);
    v.bits = 0; ioctl(g_d.rst_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v); usleep(5000);
    v.bits = 1; ioctl(g_d.rst_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v); usleep(10000);
    return 0;
}

static void fpc_irq_drain(void) {
    struct pollfd pfd = { .fd = g_d.irq_fd, .events = POLLIN };
    struct gpio_v2_line_event ev;
    while (poll(&pfd, 1, 0) > 0) {
        if (read(g_d.irq_fd, &ev, sizeof(ev)) <= 0) break;
    }
}

/* Returns: 1 = IRQ edge, 0 = timeout, -ECANCELED = cancelled, <0 = error */
static int fpc_irq_wait_cancellable(int timeout_ms) {
    struct pollfd pfds[2] = {
        { .fd = g_d.irq_fd,    .events = POLLIN },
        { .fd = g_d.cancel_fd, .events = POLLIN },
    };
    int r = poll(pfds, 2, timeout_ms);
    if (r < 0) return -errno;
    if (r == 0) return 0;
    if (pfds[1].revents & POLLIN) return -ECANCELED;
    if (pfds[0].revents & POLLIN) {
        fpc_irq_drain();
        return 1;
    }
    return 0;
}

/* ---------- QTEE / KeyMint / FPC Protocol ---------- */

static int km_cbor_send(Object km, uint32_t cmd, const uint8_t *cbor, uint32_t cbor_len,
                        uint8_t *rsp, size_t rsp_sz, uint32_t *out_len) {
    uint8_t req[1024] = {0};
    size_t ro = 0, rso = 0;
    *(uint32_t *)(req + 0) = cmd;
    if (cbor && cbor_len) memcpy(req + 4, cbor, cbor_len);
    memset(rsp, 0, rsp_sz);
    int sr = IQSEEComCompat_sendRequest(
        km, req, 4 + cbor_len, rsp, rsp_sz,
        req, 4 + cbor_len, &ro, rsp, rsp_sz, &rso,
        NULL, 0, 1, Object_NULL, Object_NULL, Object_NULL, Object_NULL
    );
    if (out_len) *out_len = *(uint32_t *)(rsp + 4);
    return sr ? sr : *(int32_t *)rsp;
}

static int fpc_send(void *payload, size_t payload_sz) {
    Object mem = Object_NULL; void *addr = NULL; size_t actual_sz = 0;
    int ret = MinkCom_getMemoryObject(g_d.root_env, payload_sz, &mem);
    if (ret) return ret;
    ret = MinkCom_getMemoryObjectInfo(mem, &addr, &actual_sz);
    if (ret) { Object_release(mem); return ret; }

    memset(addr, 0, actual_sz);
    memcpy(addr, payload, payload_sz);

    uint8_t req[64] = {0}, rsp[64] = {0};
    size_t req_out = 0, rsp_out = 0;
    *(uint32_t *)(req + 0) = (uint32_t)payload_sz;
    uint32_t emb[1] = { 4 };

    ret = IQSEEComCompat_sendRequest(
        g_d.ctrl, req, 64, rsp, 64,
        req, 64, &req_out, rsp, 64, &rsp_out,
        emb, 1, 1, mem, Object_NULL, Object_NULL, Object_NULL
    );
    int32_t st = *(int32_t *)(rsp + 0);
    if (ret == 0) memcpy(payload, addr, payload_sz);
    Object_release(mem);
    return ret ? ret : st;
}

static int fpc_cmd(uint32_t target, uint32_t cmd, uint8_t *buf128) {
    *(uint32_t *)(buf128 + 0) = target;
    *(uint32_t *)(buf128 + 4) = cmd;
    return fpc_send(buf128, 128);
}

static int fpc_init_hw_auth(void) {
    uint32_t arch = 0;
    if (Object_isNull(g_d.km)) {
        if (IQSEEComCompatAppLoader_lookupTA(g_d.loader, "keymaster64", 11, &g_d.km, &arch) != 0) {
            fprintf(stderr, "muyu-fprintd: keymaster64 lookup failed\n");
            return -1;
        }
    }

    uint8_t rsp[512] = {0}; uint32_t rlen = 0;
    int st = km_cbor_send(g_d.km, 0x2706, NULL, 0, rsp, sizeof(rsp), &rlen);
    if (st != 0 || rlen < 73 || rsp[8] != 0xa2 || rsp[10] != 0x29 || rsp[12] != 0x20) return -1;

    uint8_t cbor[128] = {0};
    cbor[0] = 0xa1; cbor[1] = 0x18; cbor[2] = 0x2b; cbor[3] = 0x58; cbor[4] = 0x40;
    memcpy(cbor + 5, rsp + 13, 32);
    memcpy(cbor + 37, rsp + 49, 32);
    uint8_t crsp[512] = {0}; uint32_t crlen = 0;
    st = km_cbor_send(g_d.km, 0x2707, cbor, 69, crsp, sizeof(crsp), &crlen);
    if (st != 0) return -1;

    uint8_t kreq[64] = {0}, krsp[960] = {0};
    size_t ro = 0, rso = 0;
    *(uint32_t *)(kreq + 0) = 0x205;
    *(uint32_t *)(kreq + 4) = 0x2;
    int sr = IQSEEComCompat_sendRequest(
        g_d.km, kreq, 64, krsp, 960,
        kreq, 64, &ro, krsp, 960, &rso,
        NULL, 0, 1, Object_NULL, Object_NULL, Object_NULL, Object_NULL
    );
    int32_t kst = *(int32_t *)krsp;
    uint32_t koff = *(uint32_t *)(krsp + 4), klen = *(uint32_t *)(krsp + 8);
    if (sr != 0 || kst != 0 || klen == 0 || koff + klen > 960) return -1;

    uint8_t fb[1024] = {0};
    *(uint32_t *)(fb + 0) = 3;
    *(uint32_t *)(fb + 4) = 5;
    *(uint32_t *)(fb + 20) = klen;
    memcpy(fb + 24, krsp + koff, klen);
    return fpc_send(fb, 24 + klen + 64);
}

static int fpc_authorize_enrol(void) {
    uint8_t gk_cbor[] = { 0xa2, 0x03, 0x00, 0x08, 0x44, '1','2','3','4' };
    uint8_t gkrsp[512] = {0}; uint32_t gkrlen = 0;
    int st = km_cbor_send(g_d.km, 0x21001, gk_cbor, sizeof(gk_cbor), gkrsp, sizeof(gkrsp), &gkrlen);
    if (st != 0 || gkrlen == 0) return -1;

    const uint8_t *p = gkrsp + 8;
    const uint8_t *handle = NULL;
    uint32_t hlen = 0;
    for (uint32_t i = 0; i + 2 < gkrlen; i++) {
        if (p[i] == 0x58 && i + 2 + p[i+1] <= gkrlen) {
            handle = p + i + 2;
            hlen = p[i+1];
            break;
        }
    }
    if (!handle || hlen == 0) return -1;

    uint8_t fb[256] = {0};
    int fr = fpc_cmd(3, 2, fb);
    if (fr != 0) return fr;
    uint64_t chal = *(uint64_t *)(fb + 16);

    uint8_t vcbor[512];
    uint32_t vpos = 0;
    vcbor[vpos++] = 0xa4;
    vcbor[vpos++] = 0x03; vcbor[vpos++] = 0x00;
    vcbor[vpos++] = 0x04; vcbor[vpos++] = 0x1b;
    for (int b = 7; b >= 0; b--) vcbor[vpos++] = (uint8_t)((chal >> (b * 8)) & 0xff);
    vcbor[vpos++] = 0x06;
    if (hlen < 24) { vcbor[vpos++] = (uint8_t)(0x40 | hlen); }
    else { vcbor[vpos++] = 0x58; vcbor[vpos++] = (uint8_t)hlen; }
    memcpy(vcbor + vpos, handle, hlen); vpos += hlen;
    vcbor[vpos++] = 0x09; vcbor[vpos++] = 0x44;
    memcpy(vcbor + vpos, "1234", 4); vpos += 4;

    uint8_t vrsp[512] = {0}; uint32_t vrlen = 0;
    st = km_cbor_send(g_d.km, 0x21002, vcbor, vpos, vrsp, sizeof(vrsp), &vrlen);
    if (st != 0 || vrlen == 0) return -1;

    hw_auth_token_t hat;
    memset(&hat, 0, sizeof(hat));
    const uint8_t *vp = vrsp + 8;
    uint32_t pos = 0, got_hmac = 0;
    if (pos < vrlen && (vp[pos] & 0xe0) == 0xa0) {
        uint32_t nitems = vp[pos++] & 0x1f;
        for (uint32_t k = 0; k < nitems && pos < vrlen; k++) {
            uint8_t key = vp[pos++];
            uint8_t hdr = vp[pos++];
            uint8_t major = hdr >> 5, ai = hdr & 0x1f;
            if (major == 0) {
                uint64_t val = 0;
                if (ai < 24) val = ai;
                else if (ai == 24) val = vp[pos++];
                else if (ai == 25) { val = ((uint64_t)vp[pos] << 8) | vp[pos+1]; pos += 2; }
                else if (ai == 26) { for (int b = 0; b < 4; b++) val = (val << 8) | vp[pos++]; }
                else if (ai == 27) { for (int b = 0; b < 8; b++) val = (val << 8) | vp[pos++]; }
                if (key == 11) hat.version = (uint8_t)val;
                else if (key == 4) hat.challenge = val;
                else if (key == 12) hat.user_id = val;
                else if (key == 13) hat.authenticator_id = val;
                else if (key == 14) hat.authenticator_type = (uint32_t)val;
                else if (key == 15) hat.timestamp = val;
            } else if (major == 2) {
                uint32_t blen = (ai < 24) ? ai : (ai == 24 ? vp[pos++] : 0);
                if (key == 16 && blen == 32 && pos + 32 <= vrlen) {
                    memcpy(hat.hmac, vp + pos, 32);
                    got_hmac = 1;
                }
                pos += blen;
            }
        }
    }
    if (!got_hmac) return -1;

    memset(fb, 0, sizeof(fb));
    *(uint32_t *)(fb + 0) = 3;
    *(uint32_t *)(fb + 4) = 3;
    *(uint32_t *)(fb + 20) = sizeof(hat);
    memcpy(fb + 24, &hat, sizeof(hat));
    return fpc_send(fb, 128);
}

static int fpc_store_db(const char *path) {
    uint8_t b[128] = {0};
    int r = fpc_cmd(4, 7, b);
    if (r < 0) return r;
    uint32_t total = *(uint32_t *)(b + 20);
    if (total == 0) return -1;

    memset(b, 0, sizeof(b));
    *(uint32_t *)(b + 24) = 0;
    *(uint32_t *)(b + 28) = total;
    r = fpc_cmd(4, 15, b);
    if (r < 0) return r;

    uint32_t max_c = total < MAX_CHUNK ? total : MAX_CHUNK;
    uint8_t *chunk_buf = calloc(1, max_c + 0x80);
    uint8_t *out = malloc(total);
    uint32_t off = 0, rem = total;
    while (rem > 0) {
        uint32_t n = rem < max_c ? rem : max_c;
        memset(chunk_buf, 0, n + 0x80);
        *(uint32_t *)(chunk_buf + 0) = 4;
        *(uint32_t *)(chunk_buf + 4) = 17;
        *(uint32_t *)(chunk_buf + 20) = n;
        r = fpc_send(chunk_buf, n + 0x80);
        if (r < 0) { free(chunk_buf); free(out); return r; }
        memcpy(out + off, chunk_buf + 24, n);
        off += n;
        rem = (uint32_t)r;
    }
    free(chunk_buf);

    mkdir(DB_DIR, 0700);
    FILE *f = fopen(path, "wb");
    if (!f) { free(out); return -1; }
    fwrite(out, 1, total, f);
    fclose(f);
    chmod(path, 0600);
    free(out);

    struct stat st;
    if (stat(path, &st) == 0) {
        g_d.loaded_db_mtime = st.st_mtime;
        g_d.loaded_db_size = st.st_size;
    }
    return 0;
}

static int fpc_load_db_if_needed(void) {
    struct stat st;
    if (stat(DB_PATH, &st) != 0) return -ENOENT;
    if (g_d.loaded_db_mtime == st.st_mtime && g_d.loaded_db_size == st.st_size && st.st_size > 0) {
        return 0; /* Already loaded in TA */
    }
    FILE *f = fopen(DB_PATH, "rb");
    if (!f) return -ENOENT;
    uint32_t total = (uint32_t)st.st_size;
    uint8_t *data = malloc(total);
    if (fread(data, 1, total, f) != total) { fclose(f); free(data); return -EIO; }
    fclose(f);

    uint8_t b[128] = {0};
    *(uint32_t *)(b + 24) = 1;
    *(uint32_t *)(b + 28) = total;
    int r = fpc_cmd(4, 15, b);
    if (r < 0) { free(data); return r; }

    uint32_t max_c = total < MAX_CHUNK ? total : MAX_CHUNK;
    uint8_t *chunk_buf = calloc(1, max_c + 0x80);
    uint32_t off = 0, rem = total;
    while (rem > 0) {
        uint32_t n = rem < max_c ? rem : max_c;
        memset(chunk_buf, 0, n + 0x80);
        *(uint32_t *)(chunk_buf + 0) = 4;
        *(uint32_t *)(chunk_buf + 4) = 18;
        *(uint32_t *)(chunk_buf + 20) = n;
        memcpy(chunk_buf + 24, data + off, n);
        r = fpc_send(chunk_buf, n + 0x80);
        if (r < 0) { free(chunk_buf); free(data); return r; }
        off += n;
        rem = (uint32_t)r;
    }
    free(chunk_buf);
    free(data);

    memset(b, 0, sizeof(b));
    r = fpc_cmd(11, 11, b);
    if (r == 0) {
        g_d.loaded_db_mtime = st.st_mtime;
        g_d.loaded_db_size = st.st_size;
        fprintf(stderr, "muyu-fprintd: loaded template DB (%u bytes)\n", total);
    }
    return r;
}

static int fpc_hw_ensure_init(void) {
    if (g_d.hw_ready) return 0;

    if (fpc_gpio_setup() < 0) return -1;
    if (MinkCom_getRootEnvObject(&g_d.root_env)) return -1;
    if (MinkCom_getClientEnvObject(g_d.root_env, &g_d.client_env)) return -1;
    if (IClientEnv_open(g_d.client_env, 122, &g_d.loader)) return -1;

    FILE *f = fopen(MBN_PATH, "rb");
    if (!f) { perror("open fpcmuy.mbn"); return -1; }
    fseek(f, 0, SEEK_END); size_t sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc(sz);
    if (fread(buf, 1, sz, f) != sz) { fclose(f); free(buf); return -1; }
    fclose(f);

    char dist[256] = {0}; size_t dlen = 0;
    int ret = IQSEEComCompatAppLoader_loadFromBuffer(g_d.loader, buf, sz, "fpcmuy", 7, dist, 256, &dlen, &g_d.ctrl);
    free(buf);
    if (ret) return ret;

    uint8_t b[128];
    memset(b, 0, sizeof(b)); *(int64_t *)(b + 8) = now_ms();
    if ((ret = fpc_cmd(10, 0, b))) return ret;
    memset(b, 0, sizeof(b)); *(int64_t *)(b + 8) = now_ms();
    if ((ret = fpc_cmd(10, 5, b))) return ret;
    memset(b, 0, sizeof(b));
    if ((ret = fpc_cmd(11, 0, b))) return ret;
    memset(b, 0, sizeof(b)); *(uint32_t *)(b + 16) = 0;
    if ((ret = fpc_cmd(11, 21, b))) return ret;

    if (fpc_load_db_if_needed() != 0) {
        memset(b, 0, sizeof(b));
        if ((ret = fpc_cmd(11, 8, b))) return ret;
        memset(b, 0, sizeof(b));
        if ((ret = fpc_cmd(11, 11, b))) return ret;
    }

    g_d.hw_ready = true;
    fprintf(stderr, "muyu-fprintd: FPC hardware ready (no permanent RPMB lock)\n");
    return 0;
}

static int fpc_wait_finger_down_cancellable(int timeout_ms) {
    uint8_t b[128];
    int64_t deadline = (timeout_ms > 0) ? (now_ms() + timeout_ms) : INT64_MAX;
    bool check_level_once = true;
    while (!g_d.cancel_req) {
        fpc_irq_drain();
        memset(b, 0, sizeof(b));
        *(int64_t *)(b + 8) = now_ms();
        int r = fpc_cmd(10, 3, b);
        if (r != 0) return r;

        struct gpio_v2_line_values v = { .mask = 1 };
        bool already_high = check_level_once &&
            (ioctl(g_d.irq_fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) == 0 && (v.bits & 1));
        check_level_once = false;
        if (!already_high) {
            int rem = -1;
            if (timeout_ms > 0) {
                rem = (int)(deadline - now_ms());
                if (rem <= 0) return -ETIMEDOUT;
            }
            int wr = fpc_irq_wait_cancellable(rem);
            if (wr == -ECANCELED) return -ECANCELED;
            if (wr <= 0) return (wr == 0) ? -ETIMEDOUT : wr;
        }
        if (g_d.cancel_req) return -ECANCELED;
        memset(b, 0, sizeof(b));
        *(int64_t *)(b + 8) = now_ms();
        r = fpc_cmd(10, 11, b);
        if (r > 0) return 0;
        if (r < 0) return r;
        struct pollfd pfd = { .fd = g_d.cancel_fd, .events = POLLIN };
        if (poll(&pfd, 1, 150) > 0) return -ECANCELED;
    }
    return -ECANCELED;
}

static int fpc_wait_finger_up_cancellable(int timeout_ms) {
    uint8_t b[128];
    int64_t deadline = now_ms() + timeout_ms;
    while (!g_d.cancel_req && now_ms() < deadline) {
        memset(b, 0, sizeof(b));
        *(int64_t *)(b + 8) = now_ms();
        int r = fpc_cmd(10, 1, b);
        if (r > 0) { usleep(150000); return 0; }
        if (r < 0) return r;
        struct pollfd pfd = { .fd = g_d.cancel_fd, .events = POLLIN };
        if (poll(&pfd, 1, 60) > 0) return -ECANCELED;
    }
    return g_d.cancel_req ? -ECANCELED : -ETIMEDOUT;
}

static int fpc_capture_image(void) {
    int r = 1;
    for (int attempt = 0; attempt < 20 && !g_d.cancel_req; attempt++) {
        uint8_t b[128] = {0};
        *(int64_t *)(b + 8) = now_ms();
        b[16] = 0;
        *(uint32_t *)(b + 20) = 0;
        *(uint32_t *)(b + 28) = 1;
        r = fpc_cmd(10, 4, b);
        if (r == 0) return 0;
        if (r != 1) return r;
        usleep(40000);
    }
    return g_d.cancel_req ? -ECANCELED : r;
}

/* ---------- Finger Metadata ---------- */

static int read_enrolled_fingers(char fingers[][64], int max_fingers) {
    if (access(DB_PATH, R_OK) != 0) return 0;
    FILE *f = fopen(FINGERS_PATH, "r");
    int n = 0;
    if (f) {
        char line[64];
        while (n < max_fingers && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0]) {
                snprintf(fingers[n], 64, "%s", line);
                n++;
            }
        }
        fclose(f);
    }
    if (n == 0) {
        snprintf(fingers[0], 64, "right-index-finger");
        n = 1;
    }
    return n;
}

static void record_enrolled_finger(const char *finger_name) {
    char existing[10][64];
    int n = 0;
    FILE *f = fopen(FINGERS_PATH, "r");
    if (f) {
        char line[64];
        while (n < 10 && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0]) snprintf(existing[n++], 64, "%s", line);
        }
        fclose(f);
    }
    for (int i = 0; i < n; i++) {
        if (strcmp(existing[i], finger_name) == 0) return;
    }
    mkdir(DB_DIR, 0700);
    f = fopen(FINGERS_PATH, "a");
    if (f) {
        fprintf(f, "%s\n", finger_name);
        fclose(f);
        chmod(FINGERS_PATH, 0600);
    }
}

/* ---------- Worker Threads ---------- */

static int fpc_hw_reinit_sensor(void) {
    struct gpio_v2_line_values v = { .mask = 1 };
    v.bits = 1; ioctl(g_d.rst_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v); usleep(3000);
    v.bits = 0; ioctl(g_d.rst_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v); usleep(5000);
    v.bits = 1; ioctl(g_d.rst_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v); usleep(10000);

    uint8_t b[128];
    int ret;
    memset(b, 0, sizeof(b)); *(int64_t *)(b + 8) = now_ms();
    if ((ret = fpc_cmd(10, 0, b))) return ret;
    memset(b, 0, sizeof(b)); *(int64_t *)(b + 8) = now_ms();
    if ((ret = fpc_cmd(10, 5, b))) return ret;
    g_d.loaded_db_mtime = 0;
    return fpc_load_db_if_needed();
}

static void *verify_worker(void *arg) {
    (void)arg;
    if (fpc_hw_ensure_init() != 0 || fpc_load_db_if_needed() != 0) {
        post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
        post_notify(NOTIFY_VERIFY_STATUS, "verify-unknown-error", true);
        return NULL;
    }

    /* If user just pressed power button to lock, wait for finger lift first (1ms if already lifted) */
    if (fpc_wait_finger_up_cancellable(2500) == -ECANCELED) {
        post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
        post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
        return NULL;
    }

    uint8_t b[128] = {0};
    int r = fpc_cmd(11, 4, b); /* begin_identify */
    if (r != 0) {
        fprintf(stderr, "muyu-fprintd: begin_identify failed (%d), reinitializing sensor\n", r);
        if (fpc_hw_reinit_sensor() != 0 || (r = fpc_cmd(11, 4, b)) != 0) {
            post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
            post_notify(NOTIFY_VERIFY_STATUS, "verify-unknown-error", true);
            return NULL;
        }
    }

    while (!g_d.cancel_req) {
        r = fpc_wait_finger_down_cancellable(-1); /* wait indefinitely until touch or cancel */
        if (r == -ECANCELED) break;
        if (r != 0) {
            usleep(100000);
            continue;
        }
        post_notify(NOTIFY_FINGER_PRESENT, NULL, true);

        r = fpc_capture_image();
        if (r == -ECANCELED) break;
        if (r != 0) {
            post_notify(NOTIFY_VERIFY_STATUS, "verify-retry-scan", false);
            fpc_wait_finger_up_cancellable(3000);
            post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
            continue;
        }

        memset(b, 0, sizeof(b));
        r = fpc_cmd(11, 5, b); /* identify */
        if (r < 0) {
            /* Recover from TA state error (e.g. -90) or post-suspend sensor reset */
            fprintf(stderr, "muyu-fprintd: identify err=%d, reinitializing sensor & retrying\n", r);
            if (fpc_hw_reinit_sensor() == 0) {
                memset(b, 0, sizeof(b));
                if (fpc_cmd(11, 4, b) == 0 && fpc_capture_image() == 0) {
                    memset(b, 0, sizeof(b));
                    r = fpc_cmd(11, 5, b);
                }
            }
        }
        int32_t match = *(int32_t *)(b + 16);
        post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
        post_notify(NOTIFY_FINGER_NEEDED, NULL, false);

        if (r == 0 && match > 0) {
            fprintf(stderr, "muyu-fprintd: verify-match (id=%d)\n", match);
            /* Always finalize identify session via update_template (11, 6) */
            memset(b, 0, sizeof(b));
            int ur = fpc_cmd(11, 6, b);
            uint32_t updated = *(uint32_t *)(b + 16);
            if (ur == 0 && updated != 0) {
                fpc_store_db(DB_PATH);
            }
            post_notify(NOTIFY_VERIFY_STATUS, "verify-match", true);
        } else {
            fprintf(stderr, "muyu-fprintd: verify-no-match (r=%d match=%d)\n", r, match);
            post_notify(NOTIFY_VERIFY_STATUS, "verify-no-match", true);
        }
        return NULL;
    }

    post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
    post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
    return NULL;
}

static void *enroll_worker(void *arg) {
    (void)arg;
    if (fpc_hw_ensure_init() != 0) {
        post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
        post_notify(NOTIFY_ENROLL_STATUS, "enroll-unknown-error", true);
        return NULL;
    }

    /* Briefly start RPMB listener ONLY for KeyMint/Gatekeeper HAT exchange (~150ms),
     * then immediately release so xiaomi_devauth (Pogo keyboard) never conflicts on RPMB! */
    init();
    int auth_r = fpc_init_hw_auth();
    if (auth_r == 0) auth_r = fpc_authorize_enrol();
    deinit();
    if (auth_r != 0) {
        post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
        post_notify(NOTIFY_ENROLL_STATUS, "enroll-unknown-error", true);
        return NULL;
    }

    uint8_t b[128] = {0};
    if (fpc_cmd(11, 1, b) != 0) {
        post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
        post_notify(NOTIFY_ENROLL_STATUS, "enroll-unknown-error", true);
        return NULL;
    }

    for (int step = 0; step < 60 && !g_d.cancel_req; step++) {
        int r = fpc_wait_finger_down_cancellable(-1);
        if (r == -ECANCELED) goto cancelled;
        if (r != 0) { usleep(100000); continue; }
        post_notify(NOTIFY_FINGER_PRESENT, NULL, true);

        r = fpc_capture_image();
        if (r == -ECANCELED) goto cancelled;
        if (r != 0) {
            post_notify(NOTIFY_ENROLL_STATUS, "enroll-retry-scan", false);
            fpc_wait_finger_up_cancellable(3000);
            post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
            continue;
        }

        memset(b, 0, sizeof(b));
        r = fpc_cmd(11, 2, b);
        uint32_t remaining = *(uint32_t *)(b + 16);
        if (remaining == 0) {
            memset(b, 0, sizeof(b));
            r = fpc_cmd(11, 3, b); /* end_enrol */
            post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
            post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
            if (r == 0 && fpc_store_db(DB_PATH) == 0) {
                record_enrolled_finger(g_d.active_finger[0] ? g_d.active_finger : "right-index-finger");
                post_notify(NOTIFY_ENROLL_STATUS, "enroll-completed", true);
            } else {
                post_notify(NOTIFY_ENROLL_STATUS, "enroll-failed", true);
            }
            return NULL;
        }

        post_notify(NOTIFY_ENROLL_STATUS, "enroll-stage-passed", false);
        fpc_wait_finger_up_cancellable(5000);
        post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
    }

cancelled:
    post_notify(NOTIFY_FINGER_PRESENT, NULL, false);
    post_notify(NOTIFY_FINGER_NEEDED, NULL, false);
    return NULL;
}

static void stop_worker(void) {
    if (!g_d.worker_running) return;
    cancel_signal();
    pthread_join(g_d.worker, NULL);
    g_d.worker_running = false;
    g_d.is_enrolling = false;
    g_d.finger_needed = false;
    g_d.finger_present = false;
}

/* ---------- D-Bus Notify Pipe Handler (Main Thread) ---------- */

static void emit_prop_bool(const char *prop, bool val) {
    sd_bus_message *sig = NULL;
    if (sd_bus_message_new_signal(g_d.bus, &sig, DEVICE_PATH,
                                  "org.freedesktop.DBus.Properties", "PropertiesChanged") < 0)
        return;
    sd_bus_message_append(sig, "s", IFACE_DEVICE);
    sd_bus_message_open_container(sig, 'a', "{sv}");
    sd_bus_message_open_container(sig, 'e', "sv");
    sd_bus_message_append(sig, "s", prop);
    sd_bus_message_open_container(sig, 'v', "b");
    sd_bus_message_append(sig, "b", val ? 1 : 0);
    sd_bus_message_close_container(sig);
    sd_bus_message_close_container(sig);
    sd_bus_message_close_container(sig);
    sd_bus_message_open_container(sig, 'a', "s");
    sd_bus_message_close_container(sig);
    sd_bus_send(g_d.bus, sig, NULL);
    sd_bus_message_unref(sig);
}

static int on_notify_pipe(sd_event_source *s, int fd, uint32_t revents, void *userdata) {
    (void)s; (void)revents; (void)userdata;
    notify_msg_t m;
    while (read(fd, &m, sizeof(m)) == (ssize_t)sizeof(m)) {
        if (m.kind == NOTIFY_VERIFY_STATUS) {
            sd_bus_emit_signal(g_d.bus, DEVICE_PATH, IFACE_DEVICE, "VerifyStatus", "sb", m.status, m.flag);
        } else if (m.kind == NOTIFY_ENROLL_STATUS) {
            sd_bus_emit_signal(g_d.bus, DEVICE_PATH, IFACE_DEVICE, "EnrollStatus", "sb", m.status, m.flag);
        } else if (m.kind == NOTIFY_FINGER_PRESENT) {
            g_d.finger_present = m.flag;
            emit_prop_bool("finger-present", m.flag);
        } else if (m.kind == NOTIFY_FINGER_NEEDED) {
            g_d.finger_needed = m.flag;
            emit_prop_bool("finger-needed", m.flag);
        }
    }
    return 0;
}

static int on_name_owner_changed(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
    if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0) return 0;
    if (g_d.claimed_sender[0] && strcmp(name, g_d.claimed_sender) == 0 && (!new_owner || !new_owner[0])) {
        fprintf(stderr, "muyu-fprintd: claimer %s disconnected, auto-releasing\n", g_d.claimed_sender);
        stop_worker();
        g_d.claimed_sender[0] = 0;
        g_d.claimed_user[0] = 0;
    }
    return 0;
}

/* ---------- D-Bus Manager Methods ---------- */

static int m_get_devices(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    sd_bus_message *reply = NULL;
    int r = sd_bus_message_new_method_return(m, &reply);
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "ao", 1, DEVICE_PATH);
    if (r < 0) { sd_bus_message_unref(reply); return r; }
    r = sd_bus_send(g_d.bus, reply, NULL);
    sd_bus_message_unref(reply);
    return r;
}

static int m_get_default_device(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    return sd_bus_reply_method_return(m, "o", DEVICE_PATH);
}

/* ---------- D-Bus Device Methods & Properties ---------- */

static int m_list_enrolled(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    const char *username = NULL;
    int r = sd_bus_message_read(m, "s", &username);
    if (r < 0) return r;

    char fingers[10][64];
    int n = read_enrolled_fingers(fingers, 10);
    if (n == 0) {
        return sd_bus_error_set(err, ERR_PREFIX "NoEnrolledPrints",
                                "User doesn't have any fingerprints enrolled");
    }
    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'a', "s");
    if (r < 0) { sd_bus_message_unref(reply); return r; }
    for (int i = 0; i < n; i++) {
        r = sd_bus_message_append(reply, "s", fingers[i]);
        if (r < 0) { sd_bus_message_unref(reply); return r; }
    }
    sd_bus_message_close_container(reply);
    r = sd_bus_send(g_d.bus, reply, NULL);
    sd_bus_message_unref(reply);
    return r;
}

static void do_delete_all(void) {
    stop_worker();
    unlink(DB_PATH);
    unlink(FINGERS_PATH);
    g_d.loaded_db_mtime = 0;
    g_d.loaded_db_size = 0;
    if (g_d.hw_ready) {
        uint8_t b[128] = {0};
        fpc_cmd(11, 8, b);
        memset(b, 0, sizeof(b));
        fpc_cmd(11, 11, b);
    }
}

static int m_delete_enrolled(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    const char *username = NULL;
    sd_bus_message_read(m, "s", &username);
    do_delete_all();
    return sd_bus_reply_method_return(m, "");
}

static int m_delete_enrolled2(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    do_delete_all();
    return sd_bus_reply_method_return(m, "");
}

static int m_delete_finger(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    const char *finger = NULL;
    sd_bus_message_read(m, "s", &finger);
    do_delete_all();
    return sd_bus_reply_method_return(m, "");
}

static int m_claim(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    const char *username = NULL;
    int r = sd_bus_message_read(m, "s", &username);
    if (r < 0) return r;
    const char *sender = sd_bus_message_get_sender(m);
    if (g_d.claimed_sender[0] && strcmp(g_d.claimed_sender, sender) != 0) {
        return sd_bus_error_set(err, ERR_PREFIX "AlreadyInUse", "Device is already claimed");
    }
    snprintf(g_d.claimed_sender, sizeof(g_d.claimed_sender), "%s", sender);
    if (username && username[0]) {
        snprintf(g_d.claimed_user, sizeof(g_d.claimed_user), "%s", username);
    } else {
        sd_bus_creds *creds = NULL;
        uid_t uid = 0;
        if (sd_bus_query_sender_creds(m, SD_BUS_CREDS_EUID, &creds) >= 0) {
            if (sd_bus_creds_get_euid(creds, &uid) >= 0) {
                struct passwd *pw = getpwuid(uid);
                if (pw) snprintf(g_d.claimed_user, sizeof(g_d.claimed_user), "%s", pw->pw_name);
            }
            sd_bus_creds_unref(creds);
        }
    }
    return sd_bus_reply_method_return(m, "");
}

static int m_release(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    const char *sender = sd_bus_message_get_sender(m);
    if (!g_d.claimed_sender[0] || strcmp(g_d.claimed_sender, sender) != 0) {
        return sd_bus_error_set(err, ERR_PREFIX "ClaimDevice", "Device was not claimed by caller");
    }
    stop_worker();
    g_d.claimed_sender[0] = 0;
    g_d.claimed_user[0] = 0;
    return sd_bus_reply_method_return(m, "");
}

static int m_verify_start(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    const char *finger = NULL;
    int r = sd_bus_message_read(m, "s", &finger);
    if (r < 0) return r;
    const char *sender = sd_bus_message_get_sender(m);
    if (!g_d.claimed_sender[0] || strcmp(g_d.claimed_sender, sender) != 0) {
        return sd_bus_error_set(err, ERR_PREFIX "ClaimDevice", "Device was not claimed");
    }
    char fingers[10][64];
    int n = read_enrolled_fingers(fingers, 10);
    if (n == 0) {
        return sd_bus_error_set(err, ERR_PREFIX "NoEnrolledPrints", "No fingerprints enrolled");
    }

    stop_worker();
    cancel_reset();
    g_d.finger_needed = true;
    g_d.is_enrolling = false;
    emit_prop_bool("finger-needed", true);
    sd_bus_emit_signal(g_d.bus, DEVICE_PATH, IFACE_DEVICE, "VerifyFingerSelected", "s",
                       (finger && finger[0]) ? finger : "any");

    if (pthread_create(&g_d.worker, NULL, verify_worker, NULL) != 0) {
        return sd_bus_error_set(err, ERR_PREFIX "Internal", "Failed to start verify thread");
    }
    g_d.worker_running = true;
    return sd_bus_reply_method_return(m, "");
}

static int m_verify_stop(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    stop_worker();
    emit_prop_bool("finger-needed", false);
    return sd_bus_reply_method_return(m, "");
}

static int m_enroll_start(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    const char *finger = NULL;
    int r = sd_bus_message_read(m, "s", &finger);
    if (r < 0) return r;
    const char *sender = sd_bus_message_get_sender(m);
    if (!g_d.claimed_sender[0] || strcmp(g_d.claimed_sender, sender) != 0) {
        return sd_bus_error_set(err, ERR_PREFIX "ClaimDevice", "Device was not claimed");
    }
    stop_worker();
    cancel_reset();
    snprintf(g_d.active_finger, sizeof(g_d.active_finger), "%s",
             (finger && finger[0]) ? finger : "right-index-finger");
    g_d.finger_needed = true;
    g_d.is_enrolling = true;
    emit_prop_bool("finger-needed", true);

    if (pthread_create(&g_d.worker, NULL, enroll_worker, NULL) != 0) {
        return sd_bus_error_set(err, ERR_PREFIX "Internal", "Failed to start enroll thread");
    }
    g_d.worker_running = true;
    return sd_bus_reply_method_return(m, "");
}

static int m_enroll_stop(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    stop_worker();
    emit_prop_bool("finger-needed", false);
    return sd_bus_reply_method_return(m, "");
}

static int append_prop_variant(sd_bus_message *reply, const char *prop) {
    if (strcmp(prop, "name") == 0) {
        sd_bus_message_open_container(reply, 'v', "s");
        sd_bus_message_append(reply, "s", "Xiaomi Pad 7 Pro FPC Capacitive Fingerprint");
        return sd_bus_message_close_container(reply);
    }
    if (strcmp(prop, "num-enroll-stages") == 0) {
        sd_bus_message_open_container(reply, 'v', "i");
        sd_bus_message_append(reply, "i", (int32_t)NUM_ENROLL_STAGES);
        return sd_bus_message_close_container(reply);
    }
    if (strcmp(prop, "scan-type") == 0) {
        sd_bus_message_open_container(reply, 'v', "s");
        sd_bus_message_append(reply, "s", "press");
        return sd_bus_message_close_container(reply);
    }
    if (strcmp(prop, "finger-present") == 0) {
        sd_bus_message_open_container(reply, 'v', "b");
        sd_bus_message_append(reply, "b", g_d.finger_present ? 1 : 0);
        return sd_bus_message_close_container(reply);
    }
    if (strcmp(prop, "finger-needed") == 0) {
        sd_bus_message_open_container(reply, 'v', "b");
        sd_bus_message_append(reply, "b", g_d.finger_needed ? 1 : 0);
        return sd_bus_message_close_container(reply);
    }
    return -ENOENT;
}

static int on_device_props(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    if (!sd_bus_message_is_method_call(m, "org.freedesktop.DBus.Properties", NULL))
        return 0;

    if (sd_bus_message_is_method_call(m, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface = NULL, *prop = NULL;
        if (sd_bus_message_read(m, "ss", &iface, &prop) < 0) return 0;
        if (strcmp(iface, IFACE_DEVICE) != 0) return 0;
        sd_bus_message *reply = NULL;
        int r = sd_bus_message_new_method_return(m, &reply);
        if (r < 0) return r;
        if (append_prop_variant(reply, prop) < 0) {
            sd_bus_message_unref(reply);
            return sd_bus_error_set(err, SD_BUS_ERROR_UNKNOWN_PROPERTY, "Unknown property");
        }
        r = sd_bus_send(g_d.bus, reply, NULL);
        sd_bus_message_unref(reply);
        return r < 0 ? r : 1;
    }

    if (sd_bus_message_is_method_call(m, "org.freedesktop.DBus.Properties", "GetAll")) {
        const char *iface = NULL;
        if (sd_bus_message_read(m, "s", &iface) < 0) return 0;
        if (iface[0] && strcmp(iface, IFACE_DEVICE) != 0) return 0;
        sd_bus_message *reply = NULL;
        int r = sd_bus_message_new_method_return(m, &reply);
        if (r < 0) return r;
        sd_bus_message_open_container(reply, 'a', "{sv}");
        const char *props[] = { "name", "num-enroll-stages", "scan-type", "finger-present", "finger-needed" };
        for (size_t i = 0; i < 5; i++) {
            sd_bus_message_open_container(reply, 'e', "sv");
            sd_bus_message_append(reply, "s", props[i]);
            append_prop_variant(reply, props[i]);
            sd_bus_message_close_container(reply);
        }
        sd_bus_message_close_container(reply);
        r = sd_bus_send(g_d.bus, reply, NULL);
        sd_bus_message_unref(reply);
        return r < 0 ? r : 1;
    }
    return 0;
}

static const sd_bus_vtable manager_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetDevices", "", "ao", m_get_devices, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetDefaultDevice", "", "o", m_get_default_device, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

static const sd_bus_vtable device_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ListEnrolledFingers", "s", "as", m_list_enrolled, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DeleteEnrolledFingers", "s", "", m_delete_enrolled, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DeleteEnrolledFingers2", "", "", m_delete_enrolled2, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DeleteEnrolledFinger", "s", "", m_delete_finger, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Claim", "s", "", m_claim, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Release", "", "", m_release, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("VerifyStart", "s", "", m_verify_start, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("VerifyStop", "", "", m_verify_stop, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EnrollStart", "s", "", m_enroll_start, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EnrollStop", "", "", m_enroll_stop, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("VerifyStatus", "sb", 0),
    SD_BUS_SIGNAL("VerifyFingerSelected", "s", 0),
    SD_BUS_SIGNAL("EnrollStatus", "sb", 0),
    SD_BUS_VTABLE_END
};

static int on_sigterm(sd_event_source *s, const struct signalfd_siginfo *si, void *u) {
    (void)s; (void)si; (void)u;
    sd_event_exit(g_d.event, 0);
    return 0;
}

int main(void) {
    memset(&g_d, 0, sizeof(g_d));
    g_d.rst_fd = g_d.irq_fd = -1;

    if (pipe2(g_d.notify_pipe, O_NONBLOCK | O_CLOEXEC) < 0) { perror("pipe2"); return 1; }
    g_d.cancel_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (g_d.cancel_fd < 0) { perror("eventfd"); return 1; }

    sigset_t ss;
    sigemptyset(&ss);
    sigaddset(&ss, SIGTERM);
    sigaddset(&ss, SIGINT);
    sigprocmask(SIG_BLOCK, &ss, NULL);

    int r = sd_event_default(&g_d.event);
    if (r < 0) { fprintf(stderr, "sd_event_default: %s\n", strerror(-r)); return 1; }

    sd_event_add_signal(g_d.event, NULL, SIGTERM, on_sigterm, NULL);
    sd_event_add_signal(g_d.event, NULL, SIGINT, on_sigterm, NULL);
    sd_event_add_io(g_d.event, NULL, g_d.notify_pipe[0], EPOLLIN, on_notify_pipe, NULL);

    r = sd_bus_open_system(&g_d.bus);
    if (r < 0) { fprintf(stderr, "sd_bus_open_system: %s\n", strerror(-r)); return 1; }

    r = sd_bus_add_object_vtable(g_d.bus, NULL, MANAGER_PATH, IFACE_MANAGER, manager_vtable, NULL);
    if (r < 0) { fprintf(stderr, "add manager vtable: %s\n", strerror(-r)); return 1; }

    r = sd_bus_add_object(g_d.bus, NULL, DEVICE_PATH, on_device_props, NULL);
    if (r < 0) { fprintf(stderr, "add device props handler: %s\n", strerror(-r)); return 1; }

    r = sd_bus_add_object_vtable(g_d.bus, NULL, DEVICE_PATH, IFACE_DEVICE, device_vtable, NULL);
    if (r < 0) { fprintf(stderr, "add device vtable: %s\n", strerror(-r)); return 1; }

    sd_bus_match_signal(g_d.bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                        "org.freedesktop.DBus", "NameOwnerChanged", on_name_owner_changed, NULL);

    r = sd_bus_request_name(g_d.bus, "net.reactivated.Fprint", 0);
    if (r < 0) { fprintf(stderr, "request_name net.reactivated.Fprint: %s\n", strerror(-r)); return 1; }

    r = sd_bus_attach_event(g_d.bus, g_d.event, SD_EVENT_PRIORITY_NORMAL);
    if (r < 0) { fprintf(stderr, "sd_bus_attach_event: %s\n", strerror(-r)); return 1; }

    /* Pre-initialize hardware so first unlock is instantaneous */
    fpc_hw_ensure_init();

    fprintf(stderr, "muyu-fprintd: listening on D-Bus net.reactivated.Fprint\n");
    sd_event_loop(g_d.event);

    stop_worker();
    if (g_d.rpmb_started) deinit();
    if (!Object_isNull(g_d.ctrl)) Object_release(g_d.ctrl);
    if (!Object_isNull(g_d.km)) Object_release(g_d.km);
    if (!Object_isNull(g_d.loader)) Object_release(g_d.loader);
    if (!Object_isNull(g_d.client_env)) Object_release(g_d.client_env);
    if (!Object_isNull(g_d.root_env)) Object_release(g_d.root_env);
    if (g_d.rst_fd >= 0) close(g_d.rst_fd);
    if (g_d.irq_fd >= 0) close(g_d.irq_fd);
    sd_bus_unref(g_d.bus);
    sd_event_unref(g_d.event);
    close(g_d.cancel_fd);
    close(g_d.notify_pipe[0]);
    close(g_d.notify_pipe[1]);
    return 0;
}
