// SPDX-License-Identifier: GPL-2.0
/*
 * lacd - PPPoE -> L2TPv2 access concentrator (LAC).
 *
 * Subscribers start PPPoE on one interface; each session is carried to an
 * LNS in its own L2TPv2 (RFC 2661) call.  lacd handles control only: PPPoE
 * discovery, L2TP control connections (one per LNS), and kernel plumbing.
 * PPP frames are forwarded by the kernel between the PPPoE channel and the
 * L2TP channel (PPPIOCBRIDGECHAN, Linux >= 5.13).
 *
 * Two modes:
 *   transparent  one LNS, no local PPP: the call is set up at PADR and the LNS
 *                negotiates LCP and authentication end to end.
 *   steering     lacd runs LCP and CHAP/PAP itself to learn the user name,
 *                picks the LNS (domain rules, default), and hands the session
 *                over with RFC 2661 proxy LCP / proxy authentication AVPs in
 *                the ICCN.  An LNS that ignores them renegotiates LCP.
 *
 * usage: lacd -i IFACE (-c CONFFILE | -l LNS_IP [-p 1701] [-s SECRET | -S FILE])
 *             [-H hostname] [-a ac-name] [-n max-sessions] [-f] [-d]
 * See docs/LAC.md for the config file.
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <net/if.h>		/* before the linux/ uapi headers */
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <linux/if_pppox.h>
#include <linux/ppp-ioctl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "md5.h"

#ifndef PPPIOCBRIDGECHAN
#define PPPIOCBRIDGECHAN _IOW('t', 53, int)
#endif

/* ------------------------------------------------------------------ util */

static int g_debug, g_fg;
static volatile sig_atomic_t g_stop;

static void logm(int pri, const char *fmt, ...)
{
	va_list ap;

	if (pri == LOG_DEBUG && !g_debug)
		return;
	va_start(ap, fmt);
	if (g_fg) {
		vfprintf(stderr, fmt, ap);
		fputc('\n', stderr);
	} else {
		vsyslog(pri, fmt, ap);
	}
	va_end(ap);
}

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void rnd(void *p, size_t n)
{
	int fd = open("/dev/urandom", O_RDONLY);

	if (fd < 0 || read(fd, p, n) != (ssize_t)n)
		memset(p, 0x5a, n);
	if (fd >= 0)
		close(fd);
}

static uint16_t get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

#define MACFMT "%02x:%02x:%02x:%02x:%02x:%02x"
#define MACARG(m) (m)[0], (m)[1], (m)[2], (m)[3], (m)[4], (m)[5]

/* ---------------------------------------------------------------- config */

static const char *g_ifname, *g_host = "vigor2850-lac", *g_acname = "vigor2850";
static int g_max = 64;
static const char *g_status = "/var/run/lacd.status";
static int g_dirty = 1;		/* rewrite the status file now */

enum { AUTH_NONE, AUTH_CHAP, AUTH_PAP };
static int g_auth = -1;		/* -1 = decide from the config */
static int g_chap_only;		/* auth chap-only: no fallback to PAP */
static int g_steer;		/* run local LCP/auth and pick the LNS */

/* ------------------------------------------------------------- tunnels */

enum { MT_SCCRQ = 1, MT_SCCRP, MT_SCCCN, MT_STOPCCN, MT_HELLO = 6,
       MT_ICRQ = 10, MT_ICRP, MT_ICCN, MT_CDN = 14 };

enum tstate { T_DOWN, T_WAIT_SCCRP, T_UP };

#define QN 64			/* control tx queue (power of 2) */
#define RXQ 16			/* out-of-sequence receive slots */
#define RXMAX 1024		/* largest control message we accept */
#define TXMAX 768		/* largest control message we send */
#define MAXT 16			/* LNSes / tunnels */

struct rxq {
	uint8_t buf[RXMAX];
	int len;		/* 0 = empty */
};

struct txq {			/* queued / unacknowledged control message */
	uint8_t buf[TXMAX];
	int len;
	double next;		/* retransmit time (0 = not yet sent) */
	int tries;
};

struct tunnel {
	int used;
	char name[32];
	struct sockaddr_in peer;
	char secret[128];
	char host[64];		/* our host name in SCCRQ ('' = global) */
	int dynamic;		/* created from a RADIUS reply */
	double idle_since;	/* dynamic: last time it carried no session */
	double close_at;	/* dynamic: StopCCN sent, free after this */
	enum tstate st;
	int ufd;		/* UDP socket to the LNS */
	int mfd;		/* PPPoL2TP tunnel management socket */
	uint16_t ltid, ptid;	/* local / peer tunnel ids */
	uint16_t ns, nr;	/* next Ns to send, next Ns expected */
	uint8_t chal[16];	/* our challenge (if secret) */
	uint16_t una;		/* oldest unacknowledged Ns */
	uint16_t pwin;		/* peer receive window */
	double last_rx, last_tx, down_until;
	double t_state;		/* when st last changed */
	struct txq q[QN];
	struct rxq rq[RXQ];
};

static struct tunnel g_t[MAXT];
static struct tunnel *g_default;	/* NULL = reject unmatched users */

struct rule {			/* user@DOMAIN -> tunnel */
	char domain[64];
	struct tunnel *t;
};
#define MAXR 64
static struct rule g_rule[MAXR];
static int g_nrule;

/* RADIUS steering */
enum { RAD_USER, RAD_DOMAIN };
static int g_rad_on, g_rad_mode, g_radfd = -1;
static struct sockaddr_in g_rad;
static char g_rad_secret[128], g_rad_pw[64] = "cisco", g_rad_nasid[64];
static uint8_t g_rad_id;

static const char *tname(const struct tunnel *t)
{
	return t ? t->name : "-";
}

/* ------------------------------------------------------------- sessions */

enum sstate { S_FREE, S_LCP, S_AUTH, S_RADIUS, S_WAIT_TUNNEL, S_WAIT_ICRP, S_UP };

#define OPTMAX 128

struct sess {
	enum sstate st;
	uint16_t psid;			/* PPPoE session id */
	uint8_t mac[6];			/* client */
	uint8_t hu[64]; int hulen;	/* Host-Uniq to echo */
	uint8_t sn[64]; int snlen;	/* Service-Name to echo */
	uint16_t lsid, psid_l2tp;	/* L2TP local / peer session ids */
	int pfd, lfd, cha, chb;		/* pppoe sock, pppol2tp sock, /dev/ppp x2 */
	int chan_a, chan_b;
	double t0;			/* session start */
	double t_phase;			/* current state entered */
	struct tunnel *t;

	/* local PPP (steering mode) */
	double tx_next;			/* LCP / CHAP retransmit */
	int tx_tries;
	uint8_t lcp_id;			/* id of our current Configure-Request */
	uint32_t magic;
	uint16_t mru;
	int auth;			/* AUTH_CHAP / AUTH_PAP we ask for */
	int our_acked, peer_acked;
	uint8_t init_rx[OPTMAX]; int init_rx_len, have_init;	/* proxy LCP */
	uint8_t last_rx[OPTMAX]; int last_rx_len;
	uint8_t last_tx[OPTMAX]; int last_tx_len;
	uint8_t chap_id, chap_chal[16];
	char user[128];
	uint8_t resp[128]; int resp_len;	/* CHAP response value / PAP password */
	uint8_t auth_id;

	/* RADIUS lookup */
	uint8_t rad_id, rad_auth[16];
	uint8_t rad_pkt[1024]; int rad_len;
	double rad_next; int rad_tries;
};

static struct sess *g_s;
static uint32_t g_callserial;

/* -------------------------------------------------------------- PPPoE disc */

#define PADI 0x09
#define PADO 0x07
#define PADR 0x19
#define PADS 0x65
#define PADT 0xa7
#define TAG_END 0x0000
#define TAG_SN  0x0101
#define TAG_AC  0x0102
#define TAG_HU  0x0103
#define TAG_CK  0x0104
#define TAG_RS  0x0110
#define TAG_GE  0x0203

static int g_disc = -1, g_ifindex;
static uint8_t g_ifmac[6], g_cookie_key[16];

static void cookie(const uint8_t *mac, uint8_t out[16])
{
	MD5_CTX c;

	MD5Init(&c);
	MD5Update(&c, g_cookie_key, 16);
	MD5Update(&c, mac, 6);
	MD5Final(out, &c);
}

/* build and send a discovery packet; tags is a pre-built TLV block */
static void disc_send(const uint8_t *dst, uint8_t code, uint16_t sid,
		      const uint8_t *tags, int tlen)
{
	uint8_t f[1514];
	struct sockaddr_ll ll = { .sll_family = AF_PACKET, .sll_ifindex = g_ifindex,
				  .sll_halen = 6, .sll_protocol = htons(ETH_P_PPP_DISC) };

	if (tlen > 1494)
		return;
	memcpy(f, dst, 6);
	memcpy(f + 6, g_ifmac, 6);
	put16(f + 12, ETH_P_PPP_DISC);
	f[14] = 0x11;
	f[15] = code;
	put16(f + 16, sid);
	put16(f + 18, tlen);
	memcpy(f + 20, tags, tlen);
	memcpy(ll.sll_addr, dst, 6);
	if (sendto(g_disc, f, 20 + tlen, 0, (struct sockaddr *)&ll, sizeof(ll)) < 0)
		logm(LOG_WARNING, "pppoe send: %s", strerror(errno));
}

static int tag_add(uint8_t *b, int off, uint16_t type, const void *v, int len)
{
	if (off + 4 + len > 1494)
		return off;
	put16(b + off, type);
	put16(b + off + 2, len);
	memcpy(b + off + 4, v, len);
	return off + 4 + len;
}

static void send_padt(struct sess *s, const char *why)
{
	uint8_t t[128];
	int n = 0;

	if (why)
		n = tag_add(t, n, TAG_GE, why, strlen(why));
	disc_send(s->mac, PADT, s->psid, t, n);
}

static void send_pads(struct sess *s)
{
	uint8_t t[256];
	int n = 0;

	n = tag_add(t, n, TAG_SN, s->sn, s->snlen);
	if (s->hulen)
		n = tag_add(t, n, TAG_HU, s->hu, s->hulen);
	disc_send(s->mac, PADS, s->psid, t, n);
}

/* ----------------------------------------------------------------- L2TP */

static int avp_m(uint8_t *b, int off, uint16_t type, const void *v, int len, int mand)
{
	if (off + 6 + len > TXMAX)
		return off;			/* drop rather than overflow */
	put16(b + off, (mand ? 0x8000 : 0) | (6 + len));	/* M bit, length */
	put16(b + off + 2, 0);			/* vendor: IETF */
	put16(b + off + 4, type);
	memcpy(b + off + 6, v, len);
	return off + 6 + len;
}

static int avp(uint8_t *b, int off, uint16_t type, const void *v, int len)
{
	return avp_m(b, off, type, v, len, 1);
}

/* RFC 2661 4.4.5: proxy LCP / authentication AVPs SHOULD NOT be mandatory, so
 * an LNS that doesn't do proxying ignores them (xl2tpd closes the call on an
 * unknown mandatory AVP) */
static int avp_opt(uint8_t *b, int off, uint16_t type, const void *v, int len)
{
	return avp_m(b, off, type, v, len, 0);
}

static int avp_opt16(uint8_t *b, int off, uint16_t type, uint16_t v)
{
	uint8_t x[2];

	put16(x, v);
	return avp_opt(b, off, type, x, 2);
}

static int avp16(uint8_t *b, int off, uint16_t type, uint16_t v)
{
	uint8_t x[2];

	put16(x, v);
	return avp(b, off, type, x, 2);
}

static int avp32(uint8_t *b, int off, uint16_t type, uint32_t v)
{
	uint8_t x[4];

	put32(x, v);
	return avp(b, off, type, x, 4);
}

static int ctl_start(uint8_t *b, uint16_t mt)
{
	return avp16(b, 12, 0, mt);		/* after the 12-byte header */
}

static void ctl_hdr(struct tunnel *t, uint8_t *b, int len, uint16_t sid, uint16_t ns)
{
	put16(b, 0xc802);			/* T L S, version 2 */
	put16(b + 2, len);
	put16(b + 4, t->ptid);
	put16(b + 6, sid);
	put16(b + 8, ns);
	put16(b + 10, t->nr);
}

/* send queued messages that fit in the peer's receive window */
static void ctl_flush(struct tunnel *t)
{
	uint16_t ns;

	for (ns = t->una; ns != t->ns && (uint16_t)(ns - t->una) < t->pwin; ns++) {
		struct txq *q = &t->q[ns % QN];

		if (q->next)
			continue;
		put16(q->buf + 10, t->nr);
		send(t->ufd, q->buf, q->len, 0);
		q->next = now() + 1;
		t->last_tx = now();
		logm(LOG_DEBUG, "l2tp %s tx mt=%u ns=%u nr=%u sid=%u", t->name,
		     get16(q->buf + 18), ns, t->nr, get16(q->buf + 6));
	}
}

static int ctl_send(struct tunnel *t, uint8_t *b, int len, uint16_t sid)
{
	struct txq *q;

	if ((uint16_t)(t->ns - t->una) >= QN) {
		logm(LOG_WARNING, "l2tp %s: tx queue full, dropping message", t->name);
		return -1;
	}
	ctl_hdr(t, b, len, sid, t->ns);
	q = &t->q[t->ns % QN];
	memcpy(q->buf, b, len);
	q->len = len;
	q->next = 0;
	q->tries = 0;
	t->ns++;
	ctl_flush(t);
	return 0;
}

static void send_zlb(struct tunnel *t)
{
	uint8_t b[12];
	uint16_t ns = t->una;

	/* Ns of a ZLB = next Ns the peer will see from us: skip messages already
	 * sent, stop at the first one still queued behind the window */
	while (ns != t->ns && t->q[ns % QN].next)
		ns++;
	ctl_hdr(t, b, 12, 0, ns);
	send(t->ufd, b, 12, 0);
	t->last_tx = now();
}

static void chal_resp(struct tunnel *t, uint8_t type, const uint8_t *chal, int clen, uint8_t out[16])
{
	MD5_CTX c;

	MD5Init(&c);
	MD5Update(&c, &type, 1);
	MD5Update(&c, (const uint8_t *)t->secret, strlen(t->secret));
	MD5Update(&c, chal, clen);
	MD5Final(out, &c);
}

static void tunnel_reset(struct tunnel *t, const char *why);

static int tunnel_open(struct tunnel *t)
{
	uint8_t b[TXMAX];
	char addr[INET_ADDRSTRLEN];
	int n;

	if (t->st != T_DOWN)
		return 0;
	if (now() < t->down_until)
		return -1;
	t->ufd = socket(AF_INET, SOCK_DGRAM, 0);
	if (t->ufd < 0 || connect(t->ufd, (struct sockaddr *)&t->peer, sizeof(t->peer)) < 0) {
		logm(LOG_ERR, "l2tp %s socket: %s", t->name, strerror(errno));
		tunnel_reset(t, "socket");
		return -1;
	}
	rnd(&t->ltid, 2);
	if (!t->ltid)
		t->ltid = 1;
	t->ptid = 0;
	t->ns = t->nr = t->una = 0;
	memset(t->rq, 0, sizeof(t->rq));
	t->pwin = 1;		/* until SCCRP tells us (RFC 2661: default 4, but
				   nothing else may be sent before SCCRP anyway) */
	memset(t->q, 0, sizeof(t->q));

	n = ctl_start(b, MT_SCCRQ);
	n = avp16(b, n, 2, 0x0100);			/* protocol version 1.0 */
	n = avp(b, n, 7, *t->host ? t->host : g_host,
		strlen(*t->host ? t->host : g_host));	/* host name */
	n = avp32(b, n, 3, 3);				/* framing caps: sync+async */
	n = avp16(b, n, 9, t->ltid);			/* assigned tunnel id */
	n = avp16(b, n, 10, 4);				/* receive window */
	if (*t->secret) {
		rnd(t->chal, 16);
		n = avp(b, n, 11, t->chal, 16);		/* challenge */
	}
	t->st = T_WAIT_SCCRP;
	t->t_state = now(); g_dirty = 1;
	ctl_send(t, b, n, 0);
	inet_ntop(AF_INET, &t->peer.sin_addr, addr, sizeof(addr));
	logm(LOG_INFO, "l2tp %s: SCCRQ to %s:%d (tunnel %u)", t->name, addr,
	     ntohs(t->peer.sin_port), t->ltid);
	return 0;
}

/* attach the UDP socket to the kernel as an L2TP tunnel (session 0/0) */
static int tunnel_kernel(struct tunnel *t)
{
	struct sockaddr_pppol2tp sa;

	t->mfd = socket(AF_PPPOX, SOCK_DGRAM, PX_PROTO_OL2TP);
	if (t->mfd < 0) {
		logm(LOG_ERR, "pppol2tp socket: %s (kmod-pppol2tp loaded?)", strerror(errno));
		return -1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sa_family = AF_PPPOX;
	sa.sa_protocol = PX_PROTO_OL2TP;
	sa.pppol2tp.fd = t->ufd;
	sa.pppol2tp.addr = t->peer;
	sa.pppol2tp.s_tunnel = t->ltid;
	sa.pppol2tp.d_tunnel = t->ptid;
	if (connect(t->mfd, (struct sockaddr *)(void *)&sa, sizeof(sa)) < 0) {
		logm(LOG_ERR, "pppol2tp tunnel connect: %s", strerror(errno));
		return -1;
	}
	return 0;
}

static void sess_free(struct sess *s, int padt, int cdn);

static void tunnel_reset(struct tunnel *t, const char *why)
{
	int i;

	if (t->st != T_DOWN)
		logm(LOG_WARNING, "l2tp %s: tunnel down (%s)", t->name, why);
	for (i = 0; i < g_max; i++)
		if (g_s[i].st != S_FREE && g_s[i].t == t)
			sess_free(&g_s[i], 1, 0);
	if (t->mfd >= 0)
		close(t->mfd);
	if (t->ufd >= 0)
		close(t->ufd);
	t->mfd = t->ufd = -1;
	t->st = T_DOWN;
	t->t_state = now(); g_dirty = 1;
	t->down_until = now() + 5;	/* back off before reconnecting */
}

static void tunnel_stop(struct tunnel *t)
{
	uint8_t b[128];
	int n;
	uint8_t rc[2];

	if (t->st != T_UP)
		return;
	n = ctl_start(b, MT_STOPCCN);
	n = avp16(b, n, 9, t->ltid);
	put16(rc, 1);					/* general request */
	n = avp(b, n, 1, rc, 2);
	ctl_send(t, b, n, 0);
}

/* ----------------------------------------------------- session plumbing */

static int ppp_attach(int sock, int *chan)
{
	int fd;

	if (ioctl(sock, PPPIOCGCHAN, chan) < 0)
		return -1;
	fd = open("/dev/ppp", O_RDWR | O_NONBLOCK);
	if (fd < 0)
		return -1;
	if (ioctl(fd, PPPIOCATTCHAN, chan) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* PPPoE session socket + its PPP channel (the subscriber side) */
static int sess_pppoe(struct sess *s)
{
	struct sockaddr_pppox pa;

	s->pfd = socket(AF_PPPOX, SOCK_STREAM, PX_PROTO_OE);
	if (s->pfd < 0)
		return -1;
	memset(&pa, 0, sizeof(pa));
	pa.sa_family = AF_PPPOX;
	pa.sa_protocol = PX_PROTO_OE;
	pa.sa_addr.pppoe.sid = htons(s->psid);
	memcpy(pa.sa_addr.pppoe.remote, s->mac, 6);
	strncpy(pa.sa_addr.pppoe.dev, g_ifname, IFNAMSIZ - 1);
	if (connect(s->pfd, (struct sockaddr *)(void *)&pa, sizeof(pa)) < 0)
		return -1;
	s->cha = ppp_attach(s->pfd, &s->chan_a);
	return s->cha < 0 ? -1 : 0;
}

static int sess_bridge(struct sess *s)
{
	struct sockaddr_pppol2tp la;
	struct tunnel *t = s->t;

	if (s->cha < 0 && sess_pppoe(s) < 0)
		goto err;
	s->lfd = socket(AF_PPPOX, SOCK_DGRAM, PX_PROTO_OL2TP);
	if (s->lfd < 0)
		goto err;
	memset(&la, 0, sizeof(la));
	la.sa_family = AF_PPPOX;
	la.sa_protocol = PX_PROTO_OL2TP;
	la.pppol2tp.fd = t->ufd;
	la.pppol2tp.addr = t->peer;
	la.pppol2tp.s_tunnel = t->ltid;
	la.pppol2tp.s_session = s->lsid;
	la.pppol2tp.d_tunnel = t->ptid;
	la.pppol2tp.d_session = s->psid_l2tp;
	if (connect(s->lfd, (struct sockaddr *)(void *)&la, sizeof(la)) < 0)
		goto err;
	s->chb = ppp_attach(s->lfd, &s->chan_b);
	if (s->chb < 0)
		goto err;
	if (ioctl(s->cha, PPPIOCBRIDGECHAN, &s->chan_b) < 0)
		goto err;
	return 0;
err:
	logm(LOG_ERR, "session %u: kernel plumbing failed: %s", s->psid, strerror(errno));
	return -1;
}

static void sess_free(struct sess *s, int padt, int cdn)
{
	struct tunnel *t = s->t;

	g_dirty = 1;
	if (cdn && t && t->st == T_UP && (s->psid_l2tp || s->st == S_WAIT_ICRP)) {
		uint8_t b[128], rc[2];
		int n = ctl_start(b, MT_CDN);

		put16(rc, 3);			/* admin disconnect */
		n = avp(b, n, 1, rc, 2);
		n = avp16(b, n, 14, s->lsid);
		ctl_send(t, b, n, s->psid_l2tp);
	}
	if (padt)
		send_padt(s, "session closed");
	if (s->cha >= 0)
		close(s->cha);
	if (s->chb >= 0)
		close(s->chb);
	if (s->pfd >= 0)
		close(s->pfd);
	if (s->lfd >= 0)
		close(s->lfd);
	if (s->st == S_UP)
		logm(LOG_INFO, "session %u (" MACFMT "%s%s) closed", s->psid, MACARG(s->mac),
		     *s->user ? ", " : "", s->user);
	memset(s, 0, sizeof(*s));
	s->pfd = s->lfd = s->cha = s->chb = -1;
}

static void sess_state(struct sess *s, enum sstate st)
{
	s->st = st;
	s->t_phase = now();
	g_dirty = 1;
}

static void send_icrq(struct sess *s)
{
	uint8_t b[TXMAX];
	char calling[24];
	int n;

	snprintf(calling, sizeof(calling), MACFMT, MACARG(s->mac));
	n = ctl_start(b, MT_ICRQ);
	n = avp16(b, n, 14, s->lsid);			/* assigned session id */
	n = avp32(b, n, 15, ++g_callserial);		/* call serial number */
	n = avp32(b, n, 18, 0);				/* bearer type */
	n = avp(b, n, 22, calling, strlen(calling));	/* calling number */
	sess_state(s, S_WAIT_ICRP);
	ctl_send(s->t, b, n, 0);
}

static void send_iccn(struct sess *s)
{
	uint8_t b[TXMAX];
	int n;

	n = ctl_start(b, MT_ICCN);
	n = avp32(b, n, 24, 100000000);			/* tx connect speed */
	n = avp32(b, n, 19, 1);				/* framing: sync */
	if (g_steer) {
		/* RFC 2661 4.4.5: proxy LCP and proxy authentication */
		if (s->have_init)
			n = avp_opt(b, n, 26, s->init_rx, s->init_rx_len);	/* initial received CONFREQ */
		n = avp_opt(b, n, 27, s->last_tx, s->last_tx_len);		/* last sent CONFREQ */
		n = avp_opt(b, n, 28, s->last_rx, s->last_rx_len);		/* last received CONFREQ */
		if (s->auth == AUTH_CHAP) {
			n = avp_opt16(b, n, 29, 2);				/* proxy authen type: CHAP */
			n = avp_opt(b, n, 30, s->user, strlen(s->user));	/* name */
			n = avp_opt(b, n, 31, s->chap_chal, 16);		/* challenge */
			n = avp_opt16(b, n, 32, s->chap_id);		/* id */
			n = avp_opt(b, n, 33, s->resp, s->resp_len);	/* response */
		} else {
			n = avp_opt16(b, n, 29, 3);				/* PAP */
			n = avp_opt(b, n, 30, s->user, strlen(s->user));
			n = avp_opt16(b, n, 32, s->auth_id);
			n = avp_opt(b, n, 33, s->resp, s->resp_len);	/* password */
		}
	}
	ctl_send(s->t, b, n, s->psid_l2tp);
}

static struct sess *sess_by_lsid(uint16_t lsid)
{
	int i;

	for (i = 0; i < g_max; i++)
		if (g_s[i].st != S_FREE && g_s[i].lsid == lsid)
			return &g_s[i];
	return NULL;
}

/* the session is ready for its tunnel: open it or place the call */
static void sess_dial(struct sess *s)
{
	sess_state(s, S_WAIT_TUNNEL);
	if (s->t->st == T_UP)
		send_icrq(s);
	else
		tunnel_open(s->t);
}

/* ---------------------------------------------------- local PPP (steering) */

#define PPP_LCP  0xc021
#define PPP_PAP  0xc023
#define PPP_CHAP 0xc223

enum { CONFREQ = 1, CONFACK, CONFNAK, CONFREJ, TERMREQ, TERMACK, CODEREJ,
       PROTREJ, ECHOREQ, ECHOREP, DISCREQ };

static void ppp_send(struct sess *s, uint16_t proto, uint8_t code, uint8_t id,
		     const void *data, int dlen)
{
	uint8_t f[1500];

	if (dlen > (int)sizeof(f) - 6)
		return;
	put16(f, proto);
	f[2] = code;
	f[3] = id;
	put16(f + 4, 4 + dlen);
	memcpy(f + 6, data, dlen);
	if (write(s->cha, f, 6 + dlen) < 0)
		logm(LOG_DEBUG, "session %u: ppp write: %s", s->psid, strerror(errno));
}

static void lcp_confreq(struct sess *s)
{
	uint8_t o[OPTMAX];
	int n = 0;

	o[n++] = 1; o[n++] = 4; put16(o + n, s->mru); n += 2;		/* MRU */
	if (s->auth == AUTH_CHAP) {
		o[n++] = 3; o[n++] = 5; put16(o + n, PPP_CHAP); n += 2; o[n++] = 5;	/* CHAP MD5 */
	} else {
		o[n++] = 3; o[n++] = 4; put16(o + n, PPP_PAP); n += 2;
	}
	o[n++] = 5; o[n++] = 6; put32(o + n, s->magic); n += 4;	/* magic */
	memcpy(s->last_tx, o, n);
	s->last_tx_len = n;
	s->lcp_id++;
	ppp_send(s, PPP_LCP, CONFREQ, s->lcp_id, o, n);
	s->tx_next = now() + 3;
}

static void chap_challenge(struct sess *s)
{
	uint8_t d[1 + 16 + 64];
	int hl = strlen(g_host) > 64 ? 64 : strlen(g_host);

	d[0] = 16;
	memcpy(d + 1, s->chap_chal, 16);
	memcpy(d + 17, g_host, hl);
	ppp_send(s, PPP_CHAP, 1, s->chap_id, d, 17 + hl);
	s->tx_next = now() + 3;
}

/* refuse the user: auth failure, LCP terminate, PADT */
static void sess_reject(struct sess *s, const char *why)
{
	logm(LOG_NOTICE, "session %u (" MACFMT ") user '%s' rejected: %s", s->psid,
	     MACARG(s->mac), s->user, why);
	if (s->auth == AUTH_CHAP)
		ppp_send(s, PPP_CHAP, 4, s->chap_id, why, strlen(why));	/* Failure */
	else
		ppp_send(s, PPP_PAP, 3, s->auth_id, "\0", 1);		/* Auth-Nak, no msg */
	ppp_send(s, PPP_LCP, TERMREQ, ++s->lcp_id, NULL, 0);
	sess_free(s, 1, 0);
}

static void lcp_opened(struct sess *s)
{
	sess_state(s, S_AUTH);
	s->tx_tries = 0;
	if (s->auth == AUTH_CHAP) {
		rnd(s->chap_chal, 16);
		rnd(&s->chap_id, 1);
		chap_challenge(s);
	} else {
		s->tx_next = 0;			/* PAP: the peer sends */
	}
	logm(LOG_DEBUG, "session %u: LCP up, %s", s->psid, s->auth == AUTH_CHAP ? "CHAP" : "PAP");
}

/* the LNS whose domain list has the user's realm, or NULL */
static struct tunnel *steer_rule(const char *user)
{
	const char *at = strrchr(user, '@');
	int i;

	if (at)
		for (i = 0; i < g_nrule; i++)
			if (!strcasecmp(at + 1, g_rule[i].domain))
				return g_rule[i].t;
	return NULL;
}

static struct tunnel *steer(const char *user)
{
	struct tunnel *t = steer_rule(user);

	return t ? t : g_default;
}

/* ---------------------------------------------------------------- RADIUS */

static struct tunnel *tunnel_add(const char *name, const char *addr, int port);
static struct tunnel *tunnel_find(const char *name);

static int tunnel_users(const struct tunnel *t)
{
	int i, n = 0;

	for (i = 0; i < g_max; i++)
		if (g_s[i].st != S_FREE && g_s[i].t == t)
			n++;
	return n;
}

static void hmac_md5(const uint8_t *key, int klen, const uint8_t *d, int dlen, uint8_t out[16])
{
	uint8_t k[64], ip[64], op[64];
	MD5_CTX c;
	int i;

	memset(k, 0, sizeof(k));
	if (klen > 64) {
		MD5Init(&c); MD5Update(&c, key, klen); MD5Final(k, &c);
	} else {
		memcpy(k, key, klen);
	}
	for (i = 0; i < 64; i++) {
		ip[i] = k[i] ^ 0x36;
		op[i] = k[i] ^ 0x5c;
	}
	MD5Init(&c); MD5Update(&c, ip, 64); MD5Update(&c, d, dlen); MD5Final(out, &c);
	MD5Init(&c); MD5Update(&c, op, 64); MD5Update(&c, out, 16); MD5Final(out, &c);
}

static int ra(uint8_t *p, int off, int type, const void *v, int len)
{
	if (len > 253 || off + 2 + len > 1024)
		return off;
	p[off] = type;
	p[off + 1] = 2 + len;
	memcpy(p + off + 2, v, len);
	return off + 2 + len;
}

static int ra32(uint8_t *p, int off, int type, uint32_t v)
{
	uint8_t x[4];

	put32(x, v);
	return ra(p, off, type, x, 4);
}

/* User-Password (RFC 2865 5.2) */
static int ra_pw(uint8_t *p, int off, const uint8_t auth[16], const uint8_t *pw, int pwlen)
{
	uint8_t c[128], b[16];
	const uint8_t *prev = auth;
	MD5_CTX m;
	int n, i, j;

	if (pwlen > 128)
		pwlen = 128;
	n = pwlen ? (pwlen + 15) / 16 * 16 : 16;
	memset(c, 0, n);
	memcpy(c, pw, pwlen);
	for (i = 0; i < n; i += 16) {
		MD5Init(&m);
		MD5Update(&m, (const uint8_t *)g_rad_secret, strlen(g_rad_secret));
		MD5Update(&m, prev, 16);
		MD5Final(b, &m);
		for (j = 0; j < 16; j++)
			c[i + j] ^= b[j];
		prev = c + i;
	}
	return ra(p, off, 2, c, n);
}

static void sess_dial_to(struct sess *s, struct tunnel *t, const char *how)
{
	s->t = t;
	logm(LOG_INFO, "session %u (" MACFMT ") user '%s' -> LNS %s (%s)", s->psid,
	     MACARG(s->mac), s->user, t->name, how);
	sess_dial(s);
}

/* no usable answer from RADIUS: the configured domains / default */
static void rad_fallback(struct sess *s, const char *why)
{
	struct tunnel *t = steer(s->user);

	logm(LOG_INFO, "session %u: %s, using the configured rules", s->psid, why);
	if (t)
		sess_dial_to(s, t, "config");
	else
		sess_reject(s, "no LNS for this user");
}

static void rad_send(struct sess *s)
{
	if (send(g_radfd, s->rad_pkt, s->rad_len, 0) < 0)
		logm(LOG_WARNING, "radius send: %s", strerror(errno));
	s->rad_next = now() + 3;
}

static void rad_request(struct sess *s)
{
	uint8_t *p = s->rad_pkt, ma[16];
	const char *at = strrchr(s->user, '@'), *nasid = *g_rad_nasid ? g_rad_nasid : g_host;
	struct sockaddr_in me;
	socklen_t ml = sizeof(me);
	char calling[24];
	int n = 20, i, tries;

	for (tries = 0; tries < 256; tries++) {		/* a free id */
		g_rad_id++;
		for (i = 0; i < g_max; i++)
			if (g_s[i].st == S_RADIUS && g_s[i].rad_id == g_rad_id)
				break;
		if (i == g_max)
			break;
	}
	s->rad_id = g_rad_id;
	rnd(s->rad_auth, 16);
	p[0] = 1;				/* Access-Request */
	p[1] = s->rad_id;
	memcpy(p + 4, s->rad_auth, 16);
	if (g_rad_mode == RAD_DOMAIN) {		/* Cisco-style VPDN lookup */
		const char *dom = at ? at + 1 : s->user;

		n = ra(p, n, 1, dom, strlen(dom));
		n = ra_pw(p, n, s->rad_auth, (const uint8_t *)g_rad_pw, strlen(g_rad_pw));
		n = ra32(p, n, 6, 5);			/* Service-Type: Outbound */
	} else {				/* the subscriber's own credentials */
		n = ra(p, n, 1, s->user, strlen(s->user));
		if (s->auth == AUTH_CHAP) {
			uint8_t cp[17];

			cp[0] = s->chap_id;
			memcpy(cp + 1, s->resp, 16);
			n = ra(p, n, 3, cp, s->resp_len == 16 ? 17 : 1);	/* CHAP-Password */
			n = ra(p, n, 60, s->chap_chal, 16);			/* CHAP-Challenge */
		} else {
			n = ra_pw(p, n, s->rad_auth, s->resp, s->resp_len);
		}
		n = ra32(p, n, 6, 2);			/* Service-Type: Framed */
		n = ra32(p, n, 7, 1);			/* Framed-Protocol: PPP */
	}
	n = ra(p, n, 32, nasid, strlen(nasid));		/* NAS-Identifier */
	if (getsockname(g_radfd, (struct sockaddr *)&me, &ml) == 0)
		n = ra(p, n, 4, &me.sin_addr, 4);	/* NAS-IP-Address */
	n = ra32(p, n, 5, s->psid);			/* NAS-Port */
	n = ra32(p, n, 61, 15);				/* NAS-Port-Type: Ethernet */
	snprintf(calling, sizeof(calling), MACFMT, MACARG(s->mac));
	n = ra(p, n, 31, calling, strlen(calling));	/* Calling-Station-Id */
	memset(ma, 0, 16);
	i = n;
	n = ra(p, n, 80, ma, 16);			/* Message-Authenticator */
	put16(p + 2, n);
	hmac_md5((const uint8_t *)g_rad_secret, strlen(g_rad_secret), p, n, ma);
	memcpy(p + i + 2, ma, 16);
	s->rad_len = n;
	s->rad_tries = 0;
	sess_state(s, S_RADIUS);
	rad_send(s);
}

struct cand {			/* one tunnel from a reply */
	int set, type, medium;
	uint32_t pref;
	char ep[64], pw[128], cid[64];
};

/* Tunnel-Password (RFC 2868 3.5): tag, salt[2], encrypted (length byte +
 * password + padding) */
static void rad_tunnel_pw(const uint8_t *v, int vlen, const uint8_t reqauth[16], char *out, int cap)
{
	uint8_t pt[256], b[16];
	const uint8_t *c = v + 3;
	int clen = vlen - 3, i, j;
	MD5_CTX m;

	*out = 0;
	if (clen < 16 || clen % 16 || clen > (int)sizeof(pt))
		return;
	for (i = 0; i < clen; i += 16) {
		MD5Init(&m);
		MD5Update(&m, (const uint8_t *)g_rad_secret, strlen(g_rad_secret));
		if (i == 0) {
			MD5Update(&m, reqauth, 16);
			MD5Update(&m, v + 1, 2);	/* salt */
		} else {
			MD5Update(&m, c + i - 16, 16);
		}
		MD5Final(b, &m);
		for (j = 0; j < 16; j++)
			pt[i + j] = c[i + j] ^ b[j];
	}
	if (pt[0] < clen && pt[0] < cap)
		snprintf(out, cap, "%.*s", pt[0], pt + 1);
}

/* "a.b.c.d" or "a.b.c.d:port" (the port form is ours, for tests) -> tunnel */
static struct tunnel *rad_tunnel(const char *ep, const char *pw, const char *cid)
{
	char ip[64], name[32];
	struct in_addr a;
	int port = 1701, i, k;
	const char *colon = strchr(ep, ':');

	snprintf(ip, sizeof(ip), "%.*s", colon ? (int)(colon - ep) : (int)strlen(ep), ep);
	if (colon)
		port = atoi(colon + 1);
	if (inet_pton(AF_INET, ip, &a) != 1 || port <= 0 || port > 65535) {
		logm(LOG_WARNING, "radius: tunnel endpoint '%s' is not an IPv4 address", ep);
		return NULL;
	}
	for (i = 0; i < MAXT; i++) {		/* same LNS + secret: share the tunnel */
		struct tunnel *t = &g_t[i];

		if (t->used && !t->close_at && t->peer.sin_addr.s_addr == a.s_addr &&
		    ntohs(t->peer.sin_port) == port && !strcmp(t->secret, pw))
			return t;
	}
	for (k = 0; k < 100; k++) {
		snprintf(name, sizeof(name), k ? "r-%.15s-%d" : "r-%.15s", ip, k);
		if (!tunnel_find(name))
			break;
	}
	for (i = 0; i < MAXT; i++)		/* full: reclaim an idle dynamic one */
		if (g_t[i].used && g_t[i].dynamic && !tunnel_users(&g_t[i]) &&
		    g_t[i].st == T_DOWN)
			g_t[i].used = 0;
	{
		struct tunnel *t = tunnel_add(name, ip, port);

		if (!t)
			return NULL;
		snprintf(t->secret, sizeof(t->secret), "%s", pw);
		if (cid && *cid)
			snprintf(t->host, sizeof(t->host), "%s", cid);
		t->dynamic = 1;
		return t;
	}
}

static void rad_rx(void)
{
	uint8_t b[4096], chk[16];
	struct cand c[32];
	char cav_type[16] = "", cav_ips[128] = "", cav_pw[128] = "";
	struct sess *s = NULL;
	int len, rlen, off, i, best = -1;
	MD5_CTX m;

	len = recv(g_radfd, b, sizeof(b), 0);
	if (len < 20)
		return;
	for (i = 0; i < g_max && !s; i++)
		if (g_s[i].st == S_RADIUS && g_s[i].rad_id == b[1])
			s = &g_s[i];
	rlen = get16(b + 2);
	if (!s || rlen < 20 || rlen > len)
		return;
	MD5Init(&m);					/* Response Authenticator */
	MD5Update(&m, b, 4);
	MD5Update(&m, s->rad_auth, 16);
	MD5Update(&m, b + 20, rlen - 20);
	MD5Update(&m, (const uint8_t *)g_rad_secret, strlen(g_rad_secret));
	MD5Final(chk, &m);
	if (memcmp(chk, b + 4, 16)) {
		logm(LOG_WARNING, "radius: reply for session %u fails the authenticator (secret?)", s->psid);
		return;
	}
	if (b[0] != 2) {				/* Reject (3), Challenge (11) */
		if (g_rad_mode == RAD_DOMAIN)
			rad_fallback(s, "RADIUS: no VPDN for the domain");
		else
			sess_reject(s, "RADIUS reject");
		return;
	}
	memset(c, 0, sizeof(c));
	for (off = 20; off + 2 <= rlen;) {
		int ty = b[off], l = b[off + 1], vl = l - 2, tag = 0;
		const uint8_t *v = b + off + 2;

		if (l < 2 || off + l > rlen)
			break;
		switch (ty) {
		case 64: case 65: case 83:		/* tag + 24-bit integer */
			if (vl == 4) {
				tag = v[0] & 31;
				if (ty == 64) c[tag].type = get32(v) & 0xffffff;
				if (ty == 65) c[tag].medium = get32(v) & 0xffffff;
				if (ty == 83) c[tag].pref = get32(v) & 0xffffff;
				c[tag].set = 1;
			}
			break;
		case 67: case 90:			/* [tag] string */
			if (vl > 0 && v[0] >= 1 && v[0] <= 0x1f) { tag = v[0]; v++; vl--; }
			snprintf(ty == 67 ? c[tag].ep : c[tag].cid, 64, "%.*s", vl, v);
			c[tag].set = 1;
			break;
		case 69:				/* Tunnel-Password */
			if (vl >= 3) {
				tag = v[0] & 31;
				rad_tunnel_pw(v, vl, s->rad_auth, c[tag].pw, sizeof(c[tag].pw));
				c[tag].set = 1;
			}
			break;
		case 26:				/* Cisco: vendor 9, type 1 "vpdn:..." */
			if (vl > 6 && get32(v) == 9 && v[4] == 1 && v[5] >= 2 && v[5] <= vl - 4) {
				char av[256], *eq;

				snprintf(av, sizeof(av), "%.*s", v[5] - 2, v + 6);
				eq = strchr(av, '=');
				if (strncmp(av, "vpdn:", 5) || !eq)
					break;
				*eq++ = 0;
				if (!strcmp(av + 5, "tunnel-type"))
					snprintf(cav_type, sizeof(cav_type), "%s", eq);
				else if (!strcmp(av + 5, "ip-addresses"))
					snprintf(cav_ips, sizeof(cav_ips), "%s", eq);
				else if (!strcmp(av + 5, "l2tp-tunnel-password"))
					snprintf(cav_pw, sizeof(cav_pw), "%s", eq);
			}
			break;
		}
		off += l;
	}
	/* RFC 2868: L2TP over IPv4 with an endpoint, lowest preference first */
	for (i = 0; i < 32; i++)
		if (c[i].set && *c[i].ep && (c[i].type == 3 || !c[i].type) &&
		    (c[i].medium == 1 || !c[i].medium) &&
		    (best < 0 || c[i].pref < c[best].pref))
			best = i;
	if (best >= 0) {
		struct tunnel *t = rad_tunnel(c[best].ep, c[best].pw, c[best].cid);

		if (t)
			sess_dial_to(s, t, "RADIUS");
		else
			rad_fallback(s, "RADIUS tunnel unusable");
		return;
	}
	/* Cisco AV-pairs: first address of the first priority group */
	if (*cav_ips && (!*cav_type || !strcasecmp(cav_type, "l2tp"))) {
		char first[64];
		struct tunnel *t;

		snprintf(first, sizeof(first), "%.*s", (int)strcspn(cav_ips, " ,/"), cav_ips);
		t = rad_tunnel(first, cav_pw, NULL);
		if (t)
			sess_dial_to(s, t, "RADIUS vpdn");
		else
			rad_fallback(s, "RADIUS vpdn tunnel unusable");
		return;
	}
	rad_fallback(s, "RADIUS accept without tunnel attributes");
}

static void sess_authed(struct sess *s)
{
	struct tunnel *t;

	if (g_rad_on) {
		rad_request(s);
		return;
	}
	t = steer(s->user);
	if (!t) {
		sess_reject(s, "no LNS for this user");
		return;
	}
	sess_dial_to(s, t, steer_rule(s->user) ? "domain" : "default");
}

static void lcp_rx(struct sess *s, uint8_t code, uint8_t id, const uint8_t *d, int dlen)
{
	switch (code) {
	case CONFREQ: {
		uint8_t ack[OPTMAX], nak[OPTMAX], rej[OPTMAX];
		int na = 0, nn = 0, nr = 0, off;

		if (!s->have_init && dlen <= OPTMAX) {	/* RFC 2661: proxy LCP */
			memcpy(s->init_rx, d, dlen);
			s->init_rx_len = dlen;
			s->have_init = 1;
		}
		for (off = 0; off + 2 <= dlen;) {
			uint8_t ty = d[off], l = d[off + 1];

			if (l < 2 || off + l > dlen)
				break;
			switch (ty) {
			case 1:					/* MRU */
				if (l == 4 && get16(d + off + 2) > 1492) {
					nak[nn++] = 1; nak[nn++] = 4; put16(nak + nn, 1492); nn += 2;
					break;
				}
				/* fall through */
			case 2:					/* ACCM: harmless */
			case 5:					/* magic */
				if (na + l <= OPTMAX) { memcpy(ack + na, d + off, l); na += l; }
				break;
			default:	/* auth us, PFC, ACFC, multilink, callback, ...: no */
				if (nr + l <= OPTMAX) { memcpy(rej + nr, d + off, l); nr += l; }
				break;
			}
			off += l;
		}
		if (nr)
			ppp_send(s, PPP_LCP, CONFREJ, id, rej, nr);
		else if (nn)
			ppp_send(s, PPP_LCP, CONFNAK, id, nak, nn);
		else {
			ppp_send(s, PPP_LCP, CONFACK, id, d, dlen);
			if (dlen <= OPTMAX) {
				memcpy(s->last_rx, d, dlen);
				s->last_rx_len = dlen;
			}
			s->peer_acked = 1;
			if (s->our_acked && s->st == S_LCP)
				lcp_opened(s);
		}
		break;
	}
	case CONFACK:
		if (id != s->lcp_id)
			break;
		s->our_acked = 1;
		if (s->peer_acked && s->st == S_LCP)
			lcp_opened(s);
		break;
	case CONFNAK:
	case CONFREJ: {
		int off;

		if (id != s->lcp_id)
			break;
		for (off = 0; off + 2 <= dlen;) {
			uint8_t ty = d[off], l = d[off + 1];

			if (l < 2 || off + l > dlen)
				break;
			if (ty == 3) {			/* the peer won't do our auth */
				/* CHAP-MD5 refused or something else proposed (often
				 * MS-CHAPv2, which can't be proxied): try PAP once */
				if (s->auth == AUTH_CHAP && !g_chap_only) {
					logm(LOG_DEBUG, "session %u: client won't do CHAP-MD5, trying PAP", s->psid);
					s->auth = AUTH_PAP;
				} else {
					logm(LOG_NOTICE, "session %u: client refuses %s",
					     s->psid, s->auth == AUTH_CHAP ? "CHAP" : "PAP");
					ppp_send(s, PPP_LCP, TERMREQ, ++s->lcp_id, NULL, 0);
					sess_free(s, 1, 0);
					return;
				}
			} else if (ty == 1 && code == CONFNAK && l == 4 && get16(d + off + 2) < s->mru) {
				s->mru = get16(d + off + 2);
			}
			off += l;
		}
		s->tx_tries = 0;
		lcp_confreq(s);
		break;
	}
	case TERMREQ:
		ppp_send(s, PPP_LCP, TERMACK, id, d, dlen);
		logm(LOG_INFO, "session %u: LCP terminate from client", s->psid);
		sess_free(s, 1, 0);
		break;
	case ECHOREQ: {
		uint8_t r[4];

		put32(r, s->magic);
		ppp_send(s, PPP_LCP, ECHOREP, id, r, 4);
		break;
	}
	default:
		break;
	}
}

static void ppp_rx(struct sess *s)
{
	uint8_t f[1600];
	int len = read(s->cha, f, sizeof(f)), dlen;
	uint16_t proto;

	if (len < 6)
		return;
	proto = get16(f);
	dlen = get16(f + 4) - 4;
	if (dlen < 0 || 6 + dlen > len)
		return;
	switch (proto) {
	case PPP_LCP:
		lcp_rx(s, f[2], f[3], f + 6, dlen);
		break;
	case PPP_CHAP:		/* Response: value-size, value, name */
		if (s->st != S_AUTH || s->auth != AUTH_CHAP || f[2] != 2 || f[3] != s->chap_id ||
		    dlen < 1 || 1 + f[6] > dlen || f[6] > (int)sizeof(s->resp))
			break;
		s->resp_len = f[6];
		memcpy(s->resp, f + 7, s->resp_len);
		snprintf(s->user, sizeof(s->user), "%.*s", dlen - 1 - f[6], f + 7 + f[6]);
		sess_authed(s);
		break;
	case PPP_PAP:		/* Authenticate-Request: id-len, id, pw-len, pw */
		if (s->st != S_AUTH || s->auth != AUTH_PAP || f[2] != 1 || dlen < 2 ||
		    2 + f[6] > dlen || 2 + f[6] + f[7 + f[6]] > dlen ||
		    f[7 + f[6]] > (int)sizeof(s->resp))
			break;
		s->auth_id = f[3];
		snprintf(s->user, sizeof(s->user), "%.*s", f[6], f + 7);
		s->resp_len = f[7 + f[6]];
		memcpy(s->resp, f + 8 + f[6], s->resp_len);
		sess_authed(s);
		break;
	default:		/* nothing else before the LNS takes over */
		break;
	}
}

/* ------------------------------------------------------- L2TP receive */

static void ack_upto(struct tunnel *t, uint16_t nr)
{
	if ((uint16_t)(nr - t->una) > (uint16_t)(t->ns - t->una))
		return;				/* acks something never sent */
	t->una = nr;
	ctl_flush(t);
}

static void ctl_process(struct tunnel *t, uint8_t *b, int len);

/* receive a control message; out-of-sequence messages within the window are
 * held and processed in Ns order (RFC 2661 5.8) */
static void l2tp_rx(struct tunnel *t)
{
	uint8_t b[RXMAX];
	int len;
	uint16_t flags, ns, nr, d;

	len = recv(t->ufd, b, sizeof(b), 0);
	if (len < 12)
		return;
	flags = get16(b);
	if (!(flags & 0x8000) || (flags & 0xf) != 2)
		return;					/* data or not v2 */
	ns = get16(b + 8);
	nr = get16(b + 10);
	t->last_rx = now();
	ack_upto(t, nr);
	if (len == 12)
		return;					/* ZLB ack */
	d = ns - t->nr;
	if (d >= RXQ) {				/* duplicate (or far ahead): re-ack */
		send_zlb(t);
		return;
	}
	if (d) {				/* ahead of a gap: hold it */
		struct rxq *r = &t->rq[ns % RXQ];

		memcpy(r->buf, b, len);
		r->len = len;
		send_zlb(t);
		return;
	}
	t->nr++;
	ctl_process(t, b, len);
	/* drain held messages that are now in sequence */
	while (t->st != T_DOWN) {
		struct rxq *r = &t->rq[t->nr % RXQ];

		if (!r->len || get16(r->buf + 8) != t->nr)
			break;
		len = r->len;
		r->len = 0;
		t->nr++;
		ctl_process(t, r->buf, len);
	}
	if (t->st != T_DOWN)
		send_zlb(t);			/* ack everything processed */
}

static void ctl_process(struct tunnel *t, uint8_t *b, int len)
{
	int off, mt = -1, i;
	uint16_t sid = get16(b + 6), ns = get16(b + 8), nr = get16(b + 10);
	uint16_t a_tid = 0, a_sid = 0, rc = 0, rwin = 4;
	uint8_t chal[64], resp[16]; int clen = 0, rlen = 0;

	for (off = 12; off + 6 <= len;) {
		uint16_t h = get16(b + off), alen = h & 0x3ff, vend = get16(b + off + 2),
			 type = get16(b + off + 4);
		const uint8_t *v = b + off + 6;
		int vlen = alen - 6;

		if (alen < 6 || off + alen > len)
			break;
		if (h & 0x4000) {
			logm(LOG_WARNING, "l2tp %s: hidden AVP %u not supported", t->name, type);
		} else if (vend == 0) {
			switch (type) {
			case 0: if (vlen >= 2) mt = get16(v); break;
			case 1: if (vlen >= 2) rc = get16(v); break;
			case 9: if (vlen >= 2) a_tid = get16(v); break;
			case 10: if (vlen >= 2) rwin = get16(v); break;
			case 11: clen = vlen > 64 ? 64 : vlen; memcpy(chal, v, clen); break;
			case 13: rlen = vlen > 16 ? 16 : vlen; memcpy(resp, v, rlen); break;
			case 14: if (vlen >= 2) a_sid = get16(v); break;
			}
		}
		off += alen;
	}
	logm(LOG_DEBUG, "l2tp %s rx mt=%d ns=%u nr=%u sid=%u", t->name, mt, ns, nr, sid);

	switch (mt) {
	case MT_SCCRP: {
		uint8_t o[TXMAX];
		int n;

		if (t->st != T_WAIT_SCCRP)
			break;
		if (*t->secret) {
			uint8_t want[16];

			chal_resp(t, MT_SCCRP, t->chal, 16, want);
			if (rlen != 16 || memcmp(want, resp, 16)) {
				logm(LOG_ERR, "l2tp %s: LNS failed tunnel authentication", t->name);
				tunnel_reset(t, "auth");
				return;
			}
		}
		t->ptid = a_tid;
		t->pwin = rwin ? (rwin > QN ? QN : rwin) : 4;
		n = ctl_start(o, MT_SCCCN);
		if (clen && *t->secret) {
			uint8_t r[16];

			chal_resp(t, MT_SCCCN, chal, clen, r);
			n = avp(o, n, 13, r, 16);
		}
		ctl_send(t, o, n, 0);
		if (tunnel_kernel(t) < 0) {
			tunnel_reset(t, "kernel");
			return;
		}
		t->st = T_UP;
		t->t_state = now(); g_dirty = 1;
		logm(LOG_INFO, "l2tp %s: tunnel up (local %u, peer %u)", t->name, t->ltid, t->ptid);
		for (i = 0; i < g_max; i++)
			if (g_s[i].st == S_WAIT_TUNNEL && g_s[i].t == t)
				send_icrq(&g_s[i]);
		return;
	}
	case MT_STOPCCN:
		send_zlb(t);
		tunnel_reset(t, "StopCCN from LNS");
		return;
	case MT_ICRP: {
		struct sess *s = sess_by_lsid(sid);
		uint8_t o[128];
		int n;

		if (!s || s->st != S_WAIT_ICRP || s->t != t) {
			/* call we already gave up on: clear it at the LNS */
			uint8_t rc2[2] = { 0, 3 };	/* admin disconnect */

			n = ctl_start(o, MT_CDN);
			n = avp(o, n, 1, rc2, 2);
			n = avp16(o, n, 14, sid);
			ctl_send(t, o, n, a_sid);
			return;
		}
		s->psid_l2tp = a_sid;
		send_iccn(s);
		if (sess_bridge(s) < 0) {
			sess_free(s, 1, 1);
			return;
		}
		sess_state(s, S_UP);
		if (!g_steer)
			send_pads(s);		/* transparent: PADS once the call is up */
		logm(LOG_INFO, "session %u up: " MACFMT "%s%s <-> l2tp %s %u/%u", s->psid,
		     MACARG(s->mac), *s->user ? " " : "", s->user, t->name, s->lsid, s->psid_l2tp);
		return;
	}
	case MT_CDN: {
		struct sess *s = sess_by_lsid(sid);

		if (s && s->t == t) {
			logm(LOG_INFO, "session %u: CDN from LNS %s (result %u)", s->psid, t->name, rc);
			sess_free(s, 1, 0);
		}
		return;
	}
	default:
		break;
	}
}

/* ------------------------------------------------------- PPPoE receive */

static struct sess *sess_by_psid(uint16_t psid, const uint8_t *mac)
{
	int i;

	for (i = 0; i < g_max; i++)
		if (g_s[i].st != S_FREE && g_s[i].psid == psid &&
		    (!mac || !memcmp(g_s[i].mac, mac, 6)))
			return &g_s[i];
	return NULL;
}

static void disc_rx(void)
{
	uint8_t f[1600], t[512];
	const uint8_t *sn = NULL, *hu = NULL, *ck = NULL, *rs = NULL;
	int len, off, tl, snl = 0, hul = 0, ckl = 0, rsl = 0, n = 0;
	uint8_t code;
	uint16_t sid;

	len = recv(g_disc, f, sizeof(f), 0);
	if (len < 20 || get16(f + 12) != ETH_P_PPP_DISC || f[14] != 0x11)
		return;
	code = f[15];
	sid = get16(f + 16);
	tl = get16(f + 18);
	if (20 + tl > len)
		return;
	for (off = 20; off + 4 <= 20 + tl;) {
		uint16_t ty = get16(f + off), l = get16(f + off + 2);

		if (off + 4 + l > 20 + tl)
			break;
		switch (ty) {
		case TAG_SN: sn = f + off + 4; snl = l; break;
		case TAG_HU: hu = f + off + 4; hul = l; break;
		case TAG_CK: ck = f + off + 4; ckl = l; break;
		case TAG_RS: rs = f + off + 4; rsl = l; break;
		}
		if (ty == TAG_END)
			break;
		off += 4 + l;
	}

	switch (code) {
	case PADI: {
		uint8_t c[16];

		cookie(f + 6, c);
		n = tag_add(t, n, TAG_AC, g_acname, strlen(g_acname));
		n = tag_add(t, n, TAG_SN, sn ? sn : (const uint8_t *)"", snl);
		n = tag_add(t, n, TAG_CK, c, 16);
		if (hu)
			n = tag_add(t, n, TAG_HU, hu, hul);
		if (rs)
			n = tag_add(t, n, TAG_RS, rs, rsl);
		disc_send(f + 6, PADO, 0, t, n);
		logm(LOG_DEBUG, "PADI from " MACFMT " -> PADO", MACARG(f + 6));
		break;
	}
	case PADR: {
		uint8_t c[16];
		struct sess *s = NULL;
		int i;

		cookie(f + 6, c);
		if (!ck || ckl != 16 || memcmp(ck, c, 16))
			break;					/* not our offer */
		for (i = 0; i < g_max; i++)
			if (g_s[i].st != S_FREE && !memcmp(g_s[i].mac, f + 6, 6) &&
			    g_s[i].st != S_UP)
				return;				/* PADR retry in flight */
		for (i = 0; i < g_max && !s; i++)
			if (g_s[i].st == S_FREE)
				s = &g_s[i];
		if (!s) {
			n = tag_add(t, n, TAG_GE, "no free sessions", 16);
			disc_send(f + 6, PADS, 0, t, n);
			break;
		}
		memset(s, 0, sizeof(*s));
		s->pfd = s->lfd = s->cha = s->chb = -1;
		memcpy(s->mac, f + 6, 6);
		s->hulen = hul > 64 ? 64 : hul;
		memcpy(s->hu, hu ? hu : (const uint8_t *)"", s->hulen);
		s->snlen = snl > 64 ? 64 : snl;
		memcpy(s->sn, sn ? sn : (const uint8_t *)"", s->snlen);
		s->st = S_WAIT_TUNNEL;		/* claim the slot before picking ids */
		do {
			rnd(&s->psid, 2);
		} while (!s->psid || s->psid == 0xffff || sess_by_psid(s->psid, NULL) != s);
		do {
			rnd(&s->lsid, 2);
		} while (!s->lsid || sess_by_lsid(s->lsid) != s);
		s->t0 = now();
		logm(LOG_INFO, "PADR from " MACFMT ": session %u", MACARG(s->mac), s->psid);
		if (!g_steer) {
			s->t = g_default;
			sess_dial(s);
			break;
		}
		/* steering: PPPoE session now, then our own LCP and auth */
		if (sess_pppoe(s) < 0) {
			logm(LOG_ERR, "session %u: pppoe socket: %s", s->psid, strerror(errno));
			sess_free(s, 0, 0);
			n = tag_add(t, 0, TAG_GE, "internal error", 14);
			disc_send(f + 6, PADS, 0, t, n);
			break;
		}
		send_pads(s);
		rnd(&s->magic, 4);
		rnd(&s->lcp_id, 1);
		s->mru = 1492;
		s->auth = g_auth == AUTH_PAP ? AUTH_PAP : AUTH_CHAP;
		sess_state(s, S_LCP);
		lcp_confreq(s);
		break;
	}
	case PADT: {
		struct sess *s = sess_by_psid(sid, f + 6);

		if (s) {
			logm(LOG_INFO, "session %u: PADT from client", s->psid);
			sess_free(s, 0, 1);
		}
		break;
	}
	}
}

/* -------------------------------------------------------------- status */

/* /var/run/lacd.status for LuCI and scripts, rewritten every 5 s and on
 * state changes (g_dirty):
 *   tunnel <name> <ip>:<port> down|connecting|up <since epoch> <local id> <peer id>
 *   sessions <active> <max>
 *   session <pppoe id> <mac> lcp|auth|setup|up <since epoch> <l2tp local>/<peer> <tunnel> [user]
 */

static long epoch_of(double mono)
{
	return (long)(time(NULL) - (now() - mono));
}

static void status_write(void)
{
	static const char *tst[] = { "down", "connecting", "up" };
	static const char *sst[] = { "free", "lcp", "auth", "radius", "setup", "setup", "up" };
	static double last;
	char tmp[64], addr[INET_ADDRSTRLEN];
	double t = now();
	FILE *f;
	int i, n = 0;

	if (!g_dirty && t - last < 5)
		return;
	g_dirty = 0;
	last = t;
	snprintf(tmp, sizeof(tmp), "%s.tmp", g_status);
	f = fopen(tmp, "w");
	if (!f)
		return;
	for (i = 0; i < MAXT; i++) {
		struct tunnel *x = &g_t[i];

		if (!x->used)
			continue;
		inet_ntop(AF_INET, &x->peer.sin_addr, addr, sizeof(addr));
		fprintf(f, "tunnel %s %s:%d %s %ld %u %u\n", x->name, addr, ntohs(x->peer.sin_port),
			tst[x->st], x->t_state ? epoch_of(x->t_state) : 0L, x->ltid, x->ptid);
	}
	for (i = 0; i < g_max; i++)
		if (g_s[i].st != S_FREE)
			n++;
	fprintf(f, "sessions %d %d\n", n, g_max);
	for (i = 0; i < g_max; i++) {
		struct sess *x = &g_s[i];

		if (x->st == S_FREE)
			continue;
		fprintf(f, "session %u " MACFMT " %s %ld %u/%u %s %s\n", x->psid, MACARG(x->mac),
			sst[x->st], epoch_of(x->t0), x->lsid, x->psid_l2tp, tname(x->t), x->user);
	}
	if (fclose(f) == 0)
		rename(tmp, g_status);
	else
		unlink(tmp);
}

/* -------------------------------------------------------------- timers */

static void tunnel_timers(struct tunnel *t, double now_)
{
	uint16_t ns;

	for (ns = t->una; t->st != T_DOWN && ns != t->ns; ns++) {
		struct txq *q = &t->q[ns % QN];

		if (!q->next || now_ < q->next)
			continue;
		if (++q->tries > 5) {
			tunnel_reset(t, "no response from LNS");
			return;
		}
		put16(q->buf + 10, t->nr);		/* refresh Nr */
		send(t->ufd, q->buf, q->len, 0);
		q->next = now_ + (q->tries < 3 ? 1 << q->tries : 8);	/* 2,4,8,8,8 s (RFC 2661 5.8 cap) */
		logm(LOG_DEBUG, "l2tp %s retransmit ns=%u try %d", t->name, ns, q->tries);
	}
	/* keepalive: HELLO after 60 s without hearing from the LNS */
	if (t->st == T_UP && now_ - t->last_rx > 60 && now_ - t->last_tx > 60 && t->una == t->ns) {
		uint8_t b[32];

		ctl_send(t, b, ctl_start(b, MT_HELLO), 0);
	}
	/* tunnels from RADIUS replies: close after 5 idle minutes */
	if (t->dynamic) {
		if (t->close_at) {
			if (now_ >= t->close_at) {
				if (t->mfd >= 0) close(t->mfd);
				if (t->ufd >= 0) close(t->ufd);
				logm(LOG_INFO, "l2tp %s: idle tunnel closed", t->name);
				t->used = 0;
				g_dirty = 1;
			}
		} else if (tunnel_users(t)) {
			t->idle_since = 0;
		} else if (!t->idle_since) {
			t->idle_since = now_;
		} else if (now_ - t->idle_since > 300) {
			tunnel_stop(t);
			t->close_at = now_ + 2;
		}
	}
}

static void timers(void)
{
	double t = now();
	int i;

	for (i = 0; i < MAXT; i++)
		if (g_t[i].used)
			tunnel_timers(&g_t[i], t);
	for (i = 0; i < g_max; i++) {
		struct sess *s = &g_s[i];

		switch (s->st) {
		case S_LCP:
		case S_AUTH:
			if (t - s->t_phase > 30) {
				logm(LOG_WARNING, "session %u: %s timed out", s->psid,
				     s->st == S_LCP ? "LCP" : "authentication");
				if (s->st == S_LCP)
					sess_free(s, 1, 0);
				else
					sess_reject(s, "authentication timed out");
			} else if (s->tx_next && t >= s->tx_next) {
				if (++s->tx_tries > 10) {
					sess_free(s, 1, 0);
				} else if (s->st == S_LCP && !s->our_acked) {
					lcp_confreq(s);
				} else if (s->st == S_AUTH && s->auth == AUTH_CHAP) {
					chap_challenge(s);
				} else {
					s->tx_next = 0;
				}
			}
			break;
		case S_RADIUS:
			if (t >= s->rad_next) {
				if (++s->rad_tries >= 3)
					rad_fallback(s, "no answer from RADIUS");
				else
					rad_send(s);
			}
			break;
		case S_WAIT_TUNNEL:
		case S_WAIT_ICRP:
			if (t - s->t_phase > 15) {
				logm(LOG_WARNING, "session %u: L2TP call setup timed out", s->psid);
				sess_free(s, 1, 1);
			} else if (s->st == S_WAIT_TUNNEL && s->t && s->t->st == T_DOWN) {
				tunnel_open(s->t);
			}
			break;
		default:
			break;
		}
	}
}

/* ---------------------------------------------------------------- config */

static char *read_secret(const char *path)
{
	static char buf[128];
	FILE *f = fopen(path, "r");
	size_t n;

	if (!f)
		return NULL;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = 0;
	return buf;
}

static struct tunnel *tunnel_find(const char *name)
{
	int i;

	for (i = 0; i < MAXT; i++)
		if (g_t[i].used && !strcmp(g_t[i].name, name))
			return &g_t[i];
	return NULL;
}

static struct tunnel *tunnel_add(const char *name, const char *addr, int port)
{
	struct tunnel *t = NULL;
	int i;

	if (tunnel_find(name)) {
		fprintf(stderr, "lacd: lns %s defined twice\n", name);
		return NULL;
	}
	for (i = 0; i < MAXT && !t; i++)
		if (!g_t[i].used)
			t = &g_t[i];
	if (!t) {
		fprintf(stderr, "lacd: more than %d LNSes\n", MAXT);
		return NULL;
	}
	memset(t, 0, sizeof(*t));
	t->ufd = t->mfd = -1;
	snprintf(t->name, sizeof(t->name), "%s", name);
	t->peer.sin_family = AF_INET;
	t->peer.sin_port = htons(port ? port : 1701);
	if (inet_pton(AF_INET, addr, &t->peer.sin_addr) != 1) {
		fprintf(stderr, "lacd: lns %s: bad address %s\n", name, addr);
		return NULL;
	}
	t->used = 1;
	return t;
}

/*
 * Config file (generated by /etc/init.d/lacd from /etc/config/lacd):
 *   interface IFACE | hostname NAME | ac_name NAME | max_sessions N
 *   auth chap | chap-only | pap | transparent
 *                                   (chap: PAP if the client refuses CHAP)
 *   lns NAME ADDRESS [PORT]
 *   secret NAME rest-of-line
 *   domain NAME DOMAIN              user@DOMAIN -> lns NAME
 *   default NAME | reject           unmatched users
 *   radius_server ADDRESS [PORT]    ask RADIUS first (tunnel attributes:
 *   radius_secret rest-of-line        RFC 2868 or Cisco vpdn:*)
 *   radius_mode user | domain       user: the subscriber's credentials;
 *   radius_password rest-of-line      domain: realm + this password ("cisco")
 *   radius_nas_id NAME              NAS-Identifier (default: hostname)
 */
static int conf_load(const char *path)
{
	static char sbuf[16][128];	/* strings that outlive the parse */
	int ns = 0, ln = 0;
	char line[512];
	FILE *f = fopen(path, "r");

	if (!f) {
		fprintf(stderr, "lacd: %s: %s\n", path, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		char *k, *a, *b, *c, *rest;
		const char *why = NULL;

		ln++;
		line[strcspn(line, "\r\n")] = 0;
		k = strtok(line, " \t");
		if (!k || *k == '#')
			continue;
		rest = strtok(NULL, "");
		while (rest && (*rest == ' ' || *rest == '\t'))
			rest++;
		a = rest ? strdup(rest) : NULL;		/* copy for value-with-spaces keys */
		b = rest ? strtok(rest, " \t") : NULL;
		c = b ? strtok(NULL, " \t") : NULL;
#define KEEP(s) (ns < 16 ? (snprintf(sbuf[ns], 128, "%s", s), sbuf[ns++]) : "")
		if (!strcmp(k, "interface") && b) {
			g_ifname = KEEP(b);
		} else if (!strcmp(k, "hostname") && b) {
			g_host = KEEP(b);
		} else if (!strcmp(k, "ac_name") && b) {
			g_acname = KEEP(b);
		} else if (!strcmp(k, "max_sessions") && b) {
			g_max = atoi(b);
		} else if (!strcmp(k, "auth") && b) {
			if (!strcmp(b, "auto"))
				g_auth = -1;
			else if (!strcmp(b, "transparent"))
				g_auth = AUTH_NONE;
			else if (!strcmp(b, "chap") || !strcmp(b, "chap-only"))
				g_auth = AUTH_CHAP;
			else if (!strcmp(b, "pap"))
				g_auth = AUTH_PAP;
			else {
				why = "auth is auto, chap, chap-only, pap or transparent";
				goto bad;
			}
			g_chap_only = !strcmp(b, "chap-only");
		} else if (!strcmp(k, "lns") && b && c) {
			char *p = strtok(NULL, " \t");

			if (!tunnel_add(b, c, p ? atoi(p) : 1701))
				goto bad;
		} else if (!strcmp(k, "secret") && b) {
			struct tunnel *t = tunnel_find(b);
			const char *v = a + strlen(b);

			while (*v == ' ' || *v == '\t')
				v++;
			if (!t)
				goto bad;
			snprintf(t->secret, sizeof(t->secret), "%s", v);
		} else if (!strcmp(k, "domain") && b && c) {
			struct tunnel *t = tunnel_find(b);

			if (!t || g_nrule >= MAXR)
				goto bad;
			snprintf(g_rule[g_nrule].domain, sizeof(g_rule[g_nrule].domain), "%s", c);
			g_rule[g_nrule++].t = t;
		} else if (!strcmp(k, "radius_server") && b) {
			memset(&g_rad, 0, sizeof(g_rad));
			g_rad.sin_family = AF_INET;
			g_rad.sin_port = htons(c ? atoi(c) : 1812);
			if (inet_pton(AF_INET, b, &g_rad.sin_addr) != 1)
				goto bad;
			g_rad_on = 1;
		} else if (!strcmp(k, "radius_secret") && b) {
			snprintf(g_rad_secret, sizeof(g_rad_secret), "%s", a);
		} else if (!strcmp(k, "radius_mode") && b) {
			if (!strcmp(b, "user"))
				g_rad_mode = RAD_USER;
			else if (!strcmp(b, "domain"))
				g_rad_mode = RAD_DOMAIN;
			else {
				why = "radius_mode is user or domain";
				goto bad;
			}
		} else if (!strcmp(k, "radius_password") && b) {
			snprintf(g_rad_pw, sizeof(g_rad_pw), "%s", a);
		} else if (!strcmp(k, "radius_nas_id") && b) {
			snprintf(g_rad_nasid, sizeof(g_rad_nasid), "%s", b);
		} else if (!strcmp(k, "default") && b) {
			if (!strcmp(b, "reject"))
				g_default = NULL;
			else if (!(g_default = tunnel_find(b)))
				goto bad;
		} else {
			goto bad;
		}
		free(a);
		continue;
bad:
		fprintf(stderr, "lacd: %s:%d: %s\n", path, ln, why ? why : "bad line");
		free(a);
		fclose(f);
		return -1;
#undef KEEP
	}
	fclose(f);
	return 0;
}

/* ---------------------------------------------------------------- main */

static void on_sig(int s) { (void)s; g_stop = 1; }

static int open_disc(void)
{
	struct ifreq ifr;
	struct sockaddr_ll ll;

	g_disc = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_PPP_DISC));
	if (g_disc < 0)
		return -1;
	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, g_ifname, IFNAMSIZ - 1);
	if (ioctl(g_disc, SIOCGIFINDEX, &ifr) < 0)
		return -1;
	g_ifindex = ifr.ifr_ifindex;
	if (ioctl(g_disc, SIOCGIFHWADDR, &ifr) < 0)
		return -1;
	memcpy(g_ifmac, ifr.ifr_hwaddr.sa_data, 6);
	memset(&ll, 0, sizeof(ll));
	ll.sll_family = AF_PACKET;
	ll.sll_protocol = htons(ETH_P_PPP_DISC);
	ll.sll_ifindex = g_ifindex;
	return bind(g_disc, (struct sockaddr *)&ll, sizeof(ll));
}

int main(int argc, char **argv)
{
	const char *lns = NULL, *secret = NULL, *conf = NULL;
	int c, i, port = 1701, ntun = 0, def_set = 0, check = 0;
	char mode[160];

	while ((c = getopt(argc, argv, "i:l:p:s:S:H:a:n:c:fdt")) != -1) {
		switch (c) {
		case 'i': g_ifname = optarg; break;
		case 'l': lns = optarg; break;
		case 'p': port = atoi(optarg); break;
		case 's': secret = optarg; break;
		case 'S':
			if (!(secret = read_secret(optarg))) {
				fprintf(stderr, "lacd: %s: %s\n", optarg, strerror(errno));
				return 1;
			}
			break;
		case 'H': g_host = optarg; break;
		case 'a': g_acname = optarg; break;
		case 'n': g_max = atoi(optarg); break;
		case 'c': conf = optarg; break;
		case 'f': g_fg = 1; break;
		case 'd': g_debug = 1; break;
		case 't': check = 1; break;
		default: goto usage;
		}
	}
	if (conf && conf_load(conf) < 0)
		return 2;
	if (lns) {				/* -l: one LNS, the default */
		struct tunnel *t = tunnel_add("lns", lns, port);

		if (!t)
			return 2;
		if (secret)
			snprintf(t->secret, sizeof(t->secret), "%s", secret);
		g_default = t;
		def_set = 1;
	}
	for (i = 0; i < MAXT; i++)
		if (g_t[i].used)
			ntun++;
	if (!g_ifname || (!ntun && !g_rad_on) || g_max < 1 || g_max > 4096) {
usage:
		fprintf(stderr, "usage: lacd -i IFACE (-c CONFFILE | -l LNS_IP [-p port] "
			"[-s secret | -S secretfile]) [-H hostname] [-a ac-name] [-n max] [-f] [-d] [-t]\n"
			"  -t: check the configuration, print the mode and exit\n");
		return 2;
	}
	if (!def_set && !g_default && ntun == 1 && !g_nrule)
		for (i = 0; i < MAXT; i++)
			if (g_t[i].used)
				g_default = &g_t[i];	/* a single LNS is the default */
	/* steering = local LCP/auth: when asked for, or when the LNS depends
	 * on the user (rules, several LNSes, reject-by-default) */
	if (g_auth == AUTH_NONE)
		g_steer = 0;
	else
		g_steer = g_auth > 0 || g_nrule || ntun > 1 || !g_default || g_rad_on;
	if (!g_steer && !g_default) {
		fprintf(stderr, "lacd: transparent mode needs a default LNS\n");
		return 2;
	}
	if (g_rad_on && !g_steer) {
		fprintf(stderr, "lacd: RADIUS steering needs local authentication (auth != transparent)\n");
		return 2;
	}
	if (g_rad_on && !*g_rad_secret) {
		fprintf(stderr, "lacd: radius_server without radius_secret\n");
		return 2;
	}
	snprintf(mode, sizeof(mode), "%d LNS, %d domain rule(s), default %s%s, %s",
		 ntun, g_nrule, g_default ? g_default->name : "reject",
		 g_rad_on ? (g_rad_mode == RAD_DOMAIN ? ", RADIUS (domain lookup)" : ", RADIUS (per user)") : "",
		 g_steer ? (g_auth == AUTH_PAP ? "steering (PAP)" :
			    g_chap_only ? "steering (CHAP only)" : "steering (CHAP)") : "transparent");
	if (check) {
		printf("lacd: configuration OK: %s\n", mode);
		return 0;
	}
	if (g_rad_on) {
		g_radfd = socket(AF_INET, SOCK_DGRAM, 0);
		if (g_radfd < 0 || connect(g_radfd, (struct sockaddr *)&g_rad, sizeof(g_rad)) < 0) {
			fprintf(stderr, "lacd: radius socket: %s\n", strerror(errno));
			return 1;
		}
	}

	openlog("lacd", LOG_PID, LOG_DAEMON);
	g_s = calloc(g_max, sizeof(*g_s));
	if (!g_s)
		return 1;
	for (i = 0; i < g_max; i++)
		g_s[i].pfd = g_s[i].lfd = g_s[i].cha = g_s[i].chb = -1;
	rnd(g_cookie_key, 16);
	rnd(&g_callserial, 4);
	if (open_disc() < 0) {
		logm(LOG_ERR, "pppoe discovery on %s: %s", g_ifname, strerror(errno));
		return 1;
	}
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGPIPE, SIG_IGN);
	logm(LOG_INFO, "lacd on %s, %s, max %d sessions", g_ifname, mode, g_max);

	while (!g_stop) {
		struct pollfd p[2 + MAXT + 4096];
		void *who[2 + MAXT + 4096];
		int np = 0;

		p[np].fd = g_disc; p[np].events = POLLIN; who[np++] = NULL;
		p[np].fd = g_radfd; p[np].events = POLLIN; who[np++] = NULL;	/* -1 = ignored */
		for (i = 0; i < MAXT; i++)
			if (g_t[i].used && g_t[i].ufd >= 0) {
				p[np].fd = g_t[i].ufd; p[np].events = POLLIN; who[np++] = &g_t[i];
			}
		for (i = 0; i < g_max; i++)
			if ((g_s[i].st == S_LCP || g_s[i].st == S_AUTH) && g_s[i].cha >= 0) {
				p[np].fd = g_s[i].cha; p[np].events = POLLIN; who[np++] = &g_s[i];
			}
		if (poll(p, np, 500) > 0) {
			int ntunnel_end = 2;

			for (i = 0; i < MAXT; i++)
				if (g_t[i].used && g_t[i].ufd >= 0)
					ntunnel_end++;
			if (p[0].revents & POLLIN)
				disc_rx();
			if (g_radfd >= 0 && (p[1].revents & POLLIN))
				rad_rx();
			for (i = 2; i < np; i++) {
				if (!(p[i].revents & POLLIN))
					continue;
				if (i < ntunnel_end) {
					struct tunnel *t = who[i];

					if (t->ufd == p[i].fd)
						l2tp_rx(t);
				} else {
					struct sess *s = who[i];

					/* still the same session, still talking PPP to us */
					if (s->cha == p[i].fd && (s->st == S_LCP || s->st == S_AUTH))
						ppp_rx(s);
				}
			}
		}
		timers();
		status_write();
	}
	for (i = 0; i < g_max; i++)
		if (g_s[i].st != S_FREE)
			sess_free(&g_s[i], 1, 1);
	for (i = 0; i < MAXT; i++)
		if (g_t[i].used)
			tunnel_stop(&g_t[i]);
	usleep(200000);
	unlink(g_status);
	logm(LOG_INFO, "lacd exiting");
	(void)get32;
	return 0;
}
