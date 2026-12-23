/*
 * gnssd.c -- raphael (SM8150) userland QMI_LOC -> CoreLocation bridge.
 *
 * Uses the MPSS QRTR/QMI transport already exposed by wland on
 * /var/run/hot-qrtr.sock (same socket used by cellulard/qmicli).
 * The protocol engine in redwood_gps.c drives QMI_LOC service 16 and emits
 * position events; we inject those into iOS 26 locationd through
 * CoreLocation's private CLSimulationManager (com.apple.locationd.simulation).
 *
 * Built for iOS arm64 (ad-hoc signed) and run as root from launchd.
 */

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "hot_qrtr.h"
#include "redwood_gps.h"

void rw_gps_state_on_transport_unbind(struct rw_gps_probe_state *st);

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

static volatile sig_atomic_t g_stop;

static struct rw_gps_probe_state g_st;
static struct rw_gps_ring g_ring;
static int g_fd = -1;
static uint8_t g_rx[65536];
static size_t g_rx_len;

static uint64_t g_next_connect_ms;
static uint64_t g_next_tick_ms;
static uint64_t g_next_status_ms;
static uint64_t g_next_sv_log_ms;
static uint64_t g_last_fix_log_ms;

static uint64_t g_loc_seen_ms;
static bool g_loc_logged;
static bool g_started;
static uint64_t g_next_start_ms;
static uint64_t g_next_utc_ms;
static uint64_t g_next_start_retry_ms;

static bool g_has_last_valid;
static struct redwood_gps_event g_last_valid;
static uint32_t g_fix_count;
static uint32_t g_sim_push_count;
static uint32_t g_tx_errors;
static uint32_t g_rx_bad;

/* CLSimulationManager state */
static id g_sim_mgr;
static bool g_sim_started;
static uint64_t g_sim_retry_ms;
static bool g_sim_missing_logged;

static uint32_t g_last_engine_state;
static uint16_t g_last_sv_visible;
static uint16_t g_last_sv_tracking;
static int32_t g_last_max_snr;
static uint64_t g_last_assist_log_ms;
static uint32_t g_assist_time_req;
static uint32_t g_assist_pos_req;
static uint32_t g_assist_orbits_req;

static void
gnssd_log(const char *fmt, ...)
{
	struct timeval tv;
	struct tm tm;
	char tbuf[32];
	va_list ap;

	(void)gettimeofday(&tv, NULL);
	localtime_r(&tv.tv_sec, &tm);
	strftime(tbuf, sizeof(tbuf), "%m-%d %H:%M:%S", &tm);
	fprintf(stderr, "[gnssd %s] ", tbuf);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

static void
gnssd_on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static uint64_t
gnssd_mono_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
		return 0ULL;
	}
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t
gnssd_wall_ms(void)
{
	struct timeval tv;

	if (gettimeofday(&tv, NULL) != 0 || tv.tv_sec <= 0) {
		return 0ULL;
	}
	return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000);
}

/* ---- CoreLocation CLSimulationManager bridge (dynamic ObjC runtime) ---- */

typedef struct {
	double lat;
	double lon;
} gnssd_coord_t;

struct gnssd_location {
	double lat_deg;
	double lon_deg;
	double alt_m;
	double hacc_m;
	double vacc_m;
	double course_deg;
	double speed_m_s;
	double utc_sec;
};

static bool
gnssd_responds(id obj, SEL sel)
{
	if (obj == nil || sel == NULL) {
		return false;
	}
	return ((BOOL (*)(id, SEL, SEL))objc_msgSend)(obj,
	    sel_registerName("respondsToSelector:"), sel) != NO;
}

static id
gnssd_sim_create(void)
{
	void *h;
	Class cls;
	id mgr;

	/* CoreLocation is already resident in locationd clients; dlopen is a
	 * harmless refcount bump and makes the class lookup deterministic. */
	h = dlopen("/System/Library/Frameworks/CoreLocation.framework/CoreLocation",
	    RTLD_LAZY | RTLD_GLOBAL);
	if (h == NULL) {
		h = RTLD_DEFAULT;
	}
	cls = objc_getClass("CLSimulationManager");
	if (cls == Nil) {
		return nil;
	}
	mgr = ((id (*)(Class, SEL))objc_msgSend)(cls, sel_registerName("alloc"));
	if (mgr == nil) {
		return nil;
	}
	mgr = ((id (*)(id, SEL))objc_msgSend)(mgr, sel_registerName("init"));
	if (mgr == nil) {
		return nil;
	}
	/* Immediate delivery (1), no repeat (0): never replay a stale fix. */
	SEL s_deliv = sel_registerName("setLocationDeliveryBehavior:");
	SEL s_rep = sel_registerName("setLocationRepeatBehavior:");
	if (gnssd_responds(mgr, s_deliv)) {
		((void (*)(id, SEL, uint8_t))objc_msgSend)(mgr, s_deliv, 1u);
	}
	if (gnssd_responds(mgr, s_rep)) {
		((void (*)(id, SEL, uint8_t))objc_msgSend)(mgr, s_rep, 0u);
	}
	return mgr;
}

static bool
gnssd_sim_ensure(uint64_t now_ms)
{
	if (g_sim_mgr != nil) {
		return true;
	}
	if (g_sim_retry_ms != 0ULL && now_ms >= g_sim_retry_ms &&
	    (now_ms - g_sim_retry_ms) < 5000ULL) {
		return false;
	}
	g_sim_retry_ms = now_ms;
	g_sim_mgr = gnssd_sim_create();
	if (g_sim_mgr != nil) {
		gnssd_log("CLSimulationManager connected");
		return true;
	}
	if (!g_sim_missing_logged) {
		g_sim_missing_logged = true;
		gnssd_log("CLSimulationManager unavailable (will retry)");
	}
	return false;
}

static bool
gnssd_sim_push(const struct gnssd_location *loc, bool start_first)
{
	void *pool;
	Class cl_cls, date_cls;
	id ts, cl_loc;
	gnssd_coord_t coord;
	bool ok = false;
	SEL s_alloc = sel_registerName("alloc");
	SEL s_rel = sel_registerName("release");

	if (loc == NULL) {
		return false;
	}
	if (g_sim_mgr == nil) {
		return false;
	}
	pool = objc_autoreleasePoolPush();
	cl_cls = objc_getClass("CLLocation");
	date_cls = objc_getClass("NSDate");
	if (cl_cls == Nil || date_cls == Nil) {
		objc_autoreleasePoolPop(pool);
		return false;
	}
	ts = ((id (*)(Class, SEL, double))objc_msgSend)(date_cls,
	    sel_registerName("dateWithTimeIntervalSince1970:"), loc->utc_sec);
	coord.lat = loc->lat_deg;
	coord.lon = loc->lon_deg;
	cl_loc = ((id (*)(Class, SEL))objc_msgSend)(cl_cls, s_alloc);
	if (cl_loc != nil) {
		SEL s_init = sel_registerName(
		    "initWithCoordinate:altitude:horizontalAccuracy:verticalAccuracy:course:speed:timestamp:");
		cl_loc = ((id (*)(id, SEL, gnssd_coord_t, double, double, double,
		    double, double, id))objc_msgSend)(cl_loc, s_init, coord,
		    loc->alt_m, loc->hacc_m, loc->vacc_m, loc->course_deg,
		    loc->speed_m_s, ts);
	}
	if (cl_loc != nil) {
		/*
		 * Apple CoreLocation sequence (required with repeatBehavior=0):
		 * clearSimulatedLocations -> appendSimulatedLocation: ->
		 * startLocationSimulation (first only) -> flush
		 */
		SEL s_clr = sel_registerName("clearSimulatedLocations");
		SEL s_app = sel_registerName("appendSimulatedLocation:");
		SEL s_start = sel_registerName("startLocationSimulation");
		SEL s_flush = sel_registerName("flush");
		if (gnssd_responds(g_sim_mgr, s_clr)) {
			((void (*)(id, SEL))objc_msgSend)(g_sim_mgr, s_clr);
		}
		if (gnssd_responds(g_sim_mgr, s_app)) {
			((void (*)(id, SEL, id))objc_msgSend)(g_sim_mgr, s_app, cl_loc);
			ok = true;
		}
		if (start_first && gnssd_responds(g_sim_mgr, s_start)) {
			((void (*)(id, SEL))objc_msgSend)(g_sim_mgr, s_start);
		}
		if (gnssd_responds(g_sim_mgr, s_flush)) {
			((void (*)(id, SEL))objc_msgSend)(g_sim_mgr, s_flush);
		}
		((void (*)(id, SEL))objc_msgSend)(cl_loc, s_rel);
	}
	objc_autoreleasePoolPop(pool);
	return ok;
}

/* ---- QRTR socket transport ---- */

static int
gnssd_tx_cb(void *ctx, uint32_t src_port, uint32_t dst_node, uint32_t dst_port,
    const uint8_t *qmi_pkt, uint32_t len)
{
	int fd = ctx != NULL ? *(int *)ctx : -1;
	uint8_t buf[sizeof(struct hot_qrtr_msg) + HOT_QRTR_MAX_DATA];
	struct hot_qrtr_msg hdr;
	size_t total, off;
	int spins = 0;

	(void)src_port;
	if (fd < 0 || qmi_pkt == NULL || len == 0u || len > HOT_QRTR_MAX_DATA) {
		return -1;
	}
	memset(&hdr, 0, sizeof(hdr));
	hdr.type = HOT_QRTR_TYPE_DATA;
	hdr.node = dst_node;
	hdr.port = dst_port;
	hdr.len = len;
	memcpy(buf, &hdr, sizeof(hdr));
	memcpy(buf + sizeof(hdr), qmi_pkt, len);
	total = sizeof(hdr) + len;

	off = 0;
	while (off < total) {
		ssize_t n = send(fd, buf + off, total - off, 0);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			struct pollfd pfd;
			pfd.fd = fd;
			pfd.events = POLLOUT;
			pfd.revents = 0;
			if (poll(&pfd, 1, 200) <= 0 && ++spins > 2) {
				g_tx_errors++;
				return -1;
			}
			continue;
		}
		g_tx_errors++;
		return -1;
	}
	return 0;
}

static int
gnssd_connect(void)
{
	int fd;
	int one = 1;
	int fl;
	struct sockaddr_un sun;

	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) {
		return -1;
	}
#ifdef SO_NOSIGPIPE
	(void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_UNIX;
	strncpy(sun.sun_path, HOT_QRTR_SOCK, sizeof(sun.sun_path) - 1);
#ifdef __APPLE__
	sun.sun_len = (uint8_t)sizeof(sun);
#endif
	if (connect(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0) {
		close(fd);
		return -1;
	}
	fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0) {
		(void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	}
	return fd;
}

static void
gnssd_reset_transport(void)
{
	if (g_fd >= 0) {
		close(g_fd);
		g_fd = -1;
	}
	g_rx_len = 0;
	rw_gps_state_on_transport_unbind(&g_st);
	g_started = false;
	g_loc_seen_ms = 0ULL;
	g_loc_logged = false;
	g_next_start_ms = 0ULL;
	g_next_start_retry_ms = 0ULL;
	g_next_utc_ms = 0ULL;
	rw_gps_ring_reset(&g_ring);
}

/* ---- QMI_LOC engine helpers ---- */

static int
gnssd_inject_utc(const char *why)
{
	struct redwood_gps_ioctl_utc utc;
	uint64_t wt;
	int rc;

	if (g_fd < 0 || !g_st.loc_found) {
		return -1;
	}
	wt = gnssd_wall_ms();
	if (wt == 0ULL) {
		return -1;
	}
	memset(&utc, 0, sizeof(utc));
	utc.utc_time_ms = wt;
	utc.time_unc_ms = 2000u;
	utc.time_source = RW_GPS_TIME_SRC_NTP;
	rc = rw_gps_state_inject_utc(&g_st, gnssd_tx_cb, &g_fd, &utc);
	if (rc == 0) {
		gnssd_log("injected UTC (%s) utc_ms=%llu", why,
		    (unsigned long long)wt);
	}
	return rc;
}

static int
gnssd_request_start(uint64_t now_ms)
{
	struct redwood_gps_ioctl_start cfg;
	int rc;

	if (g_fd < 0 || !g_st.loc_found) {
		return -1;
	}
	memset(&cfg, 0, sizeof(cfg));
	cfg.session_id = 1u;
	cfg.op_mode = (uint32_t)RW_GPS_OPMODE_STANDALONE;
	cfg.nmea_mask = RW_GPS_NMEA_GGA;
	cfg.min_interval_ms = 1000u;
	cfg.reserved[0] = (uint8_t)RW_GPS_ACCURACY_HIGH;
	rc = rw_gps_state_start_configured(&g_st, gnssd_tx_cb, &g_fd, &cfg);
	if (rc == 0) {
		gnssd_log("start configured sid=1 op=STANDALONE interval=1000ms");
		g_started = true;
		g_next_start_retry_ms = now_ms + 10000ULL;
	} else {
		gnssd_log("start_configured rc=%d errno=%d", rc, errno);
		g_next_start_retry_ms = now_ms + 2000ULL;
	}
	return rc;
}

static void
gnssd_handle_assist_req(const struct redwood_gps_event *ev, uint64_t now_ms)
{
	if ((ev->valid_mask & RW_GPS_ASSIST_REQ_TIME) != 0u) {
		g_assist_time_req++;
		if (g_next_utc_ms == 0ULL || now_ms >= g_next_utc_ms) {
			(void)gnssd_inject_utc("assist-req");
			g_next_utc_ms = now_ms + 60000ULL;
		}
	}
	if ((ev->valid_mask & RW_GPS_ASSIST_REQ_POSITION) != 0u) {
		g_assist_pos_req++;
		if (g_has_last_valid &&
		    (g_last_valid.valid_mask & (RW_GPS_POS_VALID_LAT |
		    RW_GPS_POS_VALID_LON)) == (RW_GPS_POS_VALID_LAT |
		    RW_GPS_POS_VALID_LON)) {
			struct redwood_gps_ioctl_pos pos;
			memset(&pos, 0, sizeof(pos));
			pos.lat_e7 = g_last_valid.lat_e7;
			pos.lon_e7 = g_last_valid.lon_e7;
			pos.hor_unc_mm = g_last_valid.hor_unc_mm > 50000 ?
			    g_last_valid.hor_unc_mm : 50000;
			pos.pos_source = (uint32_t)RW_GPS_POS_SRC_GNSS;
			pos.utc_ms = gnssd_wall_ms();
			pos.hor_conf = 68u;
			pos.hor_rel = (uint8_t)RW_GPS_REL_MEDIUM;
			if (rw_gps_state_inject_pos(&g_st, gnssd_tx_cb, &g_fd,
			    &pos) == 0) {
				gnssd_log("injected coarse POS assist lat=%.7f lon=%.7f",
				    (double)pos.lat_e7 / 1e7,
				    (double)pos.lon_e7 / 1e7);
			}
		}
	}
	if ((ev->valid_mask & RW_GPS_ASSIST_REQ_ORBITS) != 0u) {
		g_assist_orbits_req++;
		if (g_last_assist_log_ms == 0ULL ||
		    now_ms - g_last_assist_log_ms >= 60000ULL) {
			g_last_assist_log_ms = now_ms;
			gnssd_log("assist orbits requested (no XTRA file on raphael)");
		}
	}
}

static void
gnssd_handle_position(const struct redwood_gps_event *ev, uint64_t now_ms)
{
	const uint32_t need = RW_GPS_POS_VALID_LAT | RW_GPS_POS_VALID_LON;
	double lat, lon, hacc, vacc, alt, speed, course, utc_sec;
	struct gnssd_location loc;
	bool pushed;

	if (ev->session_status != (uint32_t)RW_GPS_SESS_SUCCESS ||
	    (ev->valid_mask & need) != need) {
		if (ev->session_status == (uint32_t)RW_GPS_SESS_USER_ENDED ||
		    ev->session_status == (uint32_t)RW_GPS_SESS_BAD_PARAMETER ||
		    ev->session_status == (uint32_t)RW_GPS_SESS_PHONE_OFFLINE) {
			gnssd_log("position session aborted status=%u",
			    ev->session_status);
			g_started = false;
			g_next_start_retry_ms = now_ms + 2000ULL;
		}
		return;
	}
	lat = (double)ev->lat_e7 / 1e7;
	lon = (double)ev->lon_e7 / 1e7;
	if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
		return;
	}
	hacc = ev->hor_unc_mm > 0 ? (double)ev->hor_unc_mm / 1000.0 : 30.0;
	if (hacc < 1.0) {
		hacc = 1.0;
	}
	if (hacc > 500.0) {
		return;
	}
	vacc = ev->vert_unc_mm > 0 ? (double)ev->vert_unc_mm / 1000.0 : hacc * 2.0;
	if (vacc < 1.0) {
		vacc = 1.0;
	}
	alt = (ev->valid_mask & RW_GPS_POS_VALID_ALT_MSL) != 0u ?
	    (double)ev->alt_msl_mm / 1000.0 : 0.0;
	speed = (ev->valid_mask & RW_GPS_POS_VALID_SPEED) != 0u ?
	    (double)ev->speed_mm_s / 1000.0 : -1.0;
	course = (ev->valid_mask & RW_GPS_POS_VALID_HEADING) != 0u ?
	    (double)ev->heading_mdeg / 1000.0 : -1.0;
	if (ev->utc_ms != 0ULL &&
	    (ev->valid_mask & RW_GPS_POS_VALID_UTC) != 0u) {
		utc_sec = (double)ev->utc_ms / 1000.0;
	} else {
		utc_sec = (double)gnssd_wall_ms() / 1000.0;
	}

	g_last_valid = *ev;
	g_has_last_valid = true;
	g_fix_count++;

	/* Keep locationd engine awake; retry manager creation on first fix. */
	(void)gnssd_sim_ensure(now_ms);
	memset(&loc, 0, sizeof(loc));
	loc.lat_deg = lat;
	loc.lon_deg = lon;
	loc.alt_m = alt;
	loc.hacc_m = hacc;
	loc.vacc_m = vacc;
	loc.course_deg = course;
	loc.speed_m_s = speed;
	loc.utc_sec = utc_sec;
	pushed = gnssd_sim_push(&loc, !g_sim_started);
	if (pushed) {
		g_sim_started = true;
		g_sim_push_count++;
	}

	if (g_fix_count <= 5u || g_last_fix_log_ms == 0ULL ||
	    now_ms - g_last_fix_log_ms >= 5000ULL) {
		g_last_fix_log_ms = now_ms;
		gnssd_log("FIX #%u lat=%.7f lon=%.7f alt=%.1fm hacc=%.1fm "
		    "spd=%.1f crs=%.1f sv=%u/%u snr=%d eng=%u sim=%s",
		    g_fix_count, lat, lon, alt, hacc, speed, course,
		    g_last_sv_visible, g_last_sv_tracking,
		    g_last_max_snr, ev->engine_state,
		    pushed ? "pushed" : "pending");
	}
}

static void
gnssd_drain_events(uint64_t now_ms)
{
	struct redwood_gps_event ev;

	while (rw_gps_ring_pop_event(&g_ring, &ev)) {
		if (ev.magic != RW_GPS_EVENT_MAGIC) {
			continue;
		}
		switch (ev.type) {
		case RW_GPS_EVENT_TYPE_POSITION:
			gnssd_handle_position(&ev, now_ms);
			break;
		case RW_GPS_EVENT_TYPE_SV_SUMMARY:
			g_last_sv_visible = ev.sv_visible;
			g_last_sv_tracking = ev.sv_tracking;
			g_last_max_snr = ev.max_snr_mdb;
			if (g_next_sv_log_ms == 0ULL ||
			    now_ms >= g_next_sv_log_ms) {
				g_next_sv_log_ms = now_ms + 10000ULL;
				gnssd_log("SV visible=%u tracking=%u max_snr=%d eng=%u",
				    ev.sv_visible, ev.sv_tracking,
				    ev.max_snr_mdb, ev.engine_state);
			}
			break;
		case RW_GPS_EVENT_TYPE_ENGINE_STATE:
			if (ev.engine_state != g_last_engine_state) {
				g_last_engine_state = ev.engine_state;
				gnssd_log("engine state=%u", ev.engine_state);
			}
			break;
		case RW_GPS_EVENT_TYPE_ASSIST_REQ:
			gnssd_handle_assist_req(&ev, now_ms);
			break;
		case RW_GPS_EVENT_TYPE_SESSION_STATE:
			gnssd_log("session state=%u (1=started 2=stopped)",
			    ev.session_status);
			if (ev.session_status == 2u) {
				g_started = false;
				g_next_start_retry_ms = now_ms + 2000ULL;
			}
			break;
		default:
			break;
		}
	}
}

static void
gnssd_handle_frame(const struct hot_qrtr_msg *hdr, const uint8_t *data,
    uint64_t now_ms)
{
	switch (hdr->type) {
	case HOT_QRTR_TYPE_NEW_SERVER:
		if (hdr->service == RW_GPS_QRTR_SVC_LOC) {
			rw_gps_state_on_qrtr_server(&g_st, hdr->service,
			    hdr->instance, hdr->node, hdr->port);
			gnssd_log("LOC server node=%u port=%#x ver=%u inst=%u",
			    hdr->node, hdr->port, hdr->instance & 0xffu,
			    hdr->instance >> 8);
			g_loc_seen_ms = now_ms;
			g_loc_logged = true;
			g_started = false;
			g_next_start_ms = now_ms + 800ULL;
			g_next_start_retry_ms = 0ULL;
			g_next_utc_ms = now_ms + 600ULL;
		} else {
			rw_gps_state_on_qrtr_server(&g_st, hdr->service,
			    hdr->instance, hdr->node, hdr->port);
			if (hdr->service == RW_GPS_QRTR_SVC_GNSS_CDFW ||
			    hdr->service == RW_GPS_QRTR_SVC_SLIM) {
				gnssd_log("aux service=%u node=%u port=%#x",
				    hdr->service, hdr->node, hdr->port);
			}
		}
		break;
	case HOT_QRTR_TYPE_DEL_SERVER:
		if (hdr->service == RW_GPS_QRTR_SVC_LOC) {
			gnssd_log("LOC server removed (MPSS restart?)");
			rw_gps_state_on_transport_unbind(&g_st);
			if (g_fd >= 0) {
				g_st.transport_bound = true;
			}
			g_started = false;
			g_loc_seen_ms = 0ULL;
			rw_gps_ring_reset(&g_ring);
		}
		break;
	case HOT_QRTR_TYPE_DATA:
		if (!rw_gps_state_on_qmi_rx_ring(&g_st, &g_ring, data,
		    hdr->len, now_ms, now_ms)) {
			g_rx_bad++;
		}
		break;
	default:
		break;
	}
}

static int
gnssd_pump_rx(uint64_t now_ms)
{
	for (;;) {
		ssize_t n;
		if (g_rx_len >= sizeof(g_rx)) {
			gnssd_log("rx overflow, dropping buffer");
			g_rx_len = 0;
		}
		n = recv(g_fd, g_rx + g_rx_len, sizeof(g_rx) - g_rx_len, 0);
		if (n > 0) {
			g_rx_len += (size_t)n;
			continue;
		}
		if (n == 0) {
			return -1;
		}
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		}
		if (errno == EINTR) {
			continue;
		}
		return -1;
	}
	while (g_rx_len >= sizeof(struct hot_qrtr_msg)) {
		struct hot_qrtr_msg hdr;
		size_t need;
		memcpy(&hdr, g_rx, sizeof(hdr));
		if (hdr.len > HOT_QRTR_MAX_DATA) {
			gnssd_log("bad rx frame len=%u", hdr.len);
			g_rx_len = 0;
			break;
		}
		need = sizeof(hdr) + hdr.len;
		if (g_rx_len < need) {
			break;
		}
		gnssd_handle_frame(&hdr, g_rx + sizeof(hdr), now_ms);
		memmove(g_rx, g_rx + need, g_rx_len - need);
		g_rx_len -= need;
	}
	gnssd_drain_events(now_ms);
	return 0;
}

static void
gnssd_log_status(uint64_t now_ms)
{
	struct redwood_gps_ioctl_status st;

	memset(&st, 0, sizeof(st));
	rw_gps_state_fill_status(&g_st, &st);
	gnssd_log("STATUS tx_err=%u rx_bad=%u loc=%u:%#x active=%u eng=%u "
	    "fix=%u pos_ind=%u sv_ind=%u nmea_ind=%u utc_ok=%u pos_ok=%u "
	    "started=%u sim_push=%u assist=%u/%u/%u",
	    g_tx_errors, g_rx_bad, g_st.loc_node, g_st.loc_port,
	    st.stage2_active, st.engine_state, st.pos_fix_cnt,
	    st.pos_ind_cnt, st.sv_ind_cnt, st.nmea_ind_cnt,
	    st.utc_inject_ok_cnt, st.pos_inject_ok_cnt,
	    g_started ? 1u : 0u, g_sim_push_count,
	    g_assist_time_req, g_assist_pos_req, g_assist_orbits_req);
	(void)now_ms;
}

int
main(int argc, char **argv)
{
	struct sigaction sa;

	(void)argc;
	(void)argv;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = gnssd_on_signal;
	(void)sigaction(SIGINT, &sa, NULL);
	(void)sigaction(SIGTERM, &sa, NULL);
	(void)signal(SIGPIPE, SIG_IGN);

	rw_gps_state_reset(&g_st);
	rw_gps_ring_reset(&g_ring);
	g_st.transport_bound = false;
	gnssd_log("starting (socket=%s build bridge->CLSimulationManager)",
	    HOT_QRTR_SOCK);

	uint64_t now;
	while (!g_stop) {
		now = gnssd_mono_ms();
		if (g_fd < 0 && now >= g_next_connect_ms) {
			g_fd = gnssd_connect();
			if (g_fd >= 0) {
				g_rx_len = 0;
				g_st.transport_bound = true;
				g_next_tick_ms = 0ULL;
				g_next_status_ms = now + 15000ULL;
				gnssd_log("connected to wland QRTR mux");
			} else {
				g_next_connect_ms = now + 2000ULL;
			}
		}
		if (g_fd < 0) {
			struct timespec ts = { .tv_sec = 0, .tv_nsec = 200000000L };
			(void)nanosleep(&ts, NULL);
			continue;
		}

		{
			struct pollfd pfd;
			pfd.fd = g_fd;
			pfd.events = POLLIN;
			pfd.revents = 0;
			(void)poll(&pfd, 1, 50);
			if (gnssd_pump_rx(now) < 0) {
				gnssd_log("QRTR socket closed, reconnecting");
				gnssd_reset_transport();
				g_next_connect_ms = now + 2000ULL;
				continue;
			}
		}

		now = gnssd_mono_ms();
		if (now >= g_next_tick_ms) {
			g_next_tick_ms = now + 100ULL;
			g_st.transport_bound = true;

			if (g_st.loc_found) {
				/* Time assistance before START helps cold TTFF. */
				if (g_next_utc_ms != 0ULL && now >= g_next_utc_ms) {
					if (gnssd_inject_utc("periodic") == 0) {
						g_next_utc_ms = now + 120000ULL;
					} else {
						g_next_utc_ms = now + 5000ULL;
					}
				}
				if (!g_started && now >= g_next_start_ms) {
					(void)gnssd_request_start(now);
				} else if (g_started && !g_st.stage2_active &&
				    now >= g_next_start_retry_ms) {
					/* Session stopped by modem/SSR: re-arm. */
					(void)gnssd_request_start(now);
				}
			}
			(void)rw_gps_state_poll_runtime(&g_st, gnssd_tx_cb,
			    &g_fd, now);
			gnssd_drain_events(now);

			if (now >= g_next_status_ms) {
				g_next_status_ms = now + 30000ULL;
				gnssd_log_status(now);
			}
		}
	}

	gnssd_log("stopping");
	gnssd_reset_transport();
	return 0;
}