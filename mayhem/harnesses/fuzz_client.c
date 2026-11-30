/* spectrwm as the window manager of untrusted X clients: the input is an op stream a client
 * performs on its own X connection (create/map/unmap/configure/destroy windows, set ICCCM/EWMH
 * properties with fuzzed contents, send root ClientMessages). spectrwm then handles the
 * resulting MapRequest/ConfigureRequest/PropertyNotify/ClientMessage/... events through its
 * own event_handle() (manage_window, get_wm_hints/normal_hints/transient_for, EWMH state,
 * strut, desktop names, quirks, stacking).
 *
 * Each input's result depends only on that input. Every input ends by destroying its windows
 * and letting the WM unmanage them, then reset_wm() puts the WM back into the state
 * LLVMFuzzerInitialize left: each region shows its initial workspace again (a
 * _NET_CURRENT_DESKTOP message calls switch_workspace()), workspaces created by the input are
 * removed (get_workspace() creates them on demand), region/workspace history (ws_prior, old_r)
 * and the focused region are restored, the pointer is warped back, and the four root
 * properties an input can set are restored to their initial value (or deleted). The client
 * connection is re-opened if the WM killed it (_NET_CLOSE_WINDOW -> xcb_kill_client). */
#include "swm_harness.h"

#define MAXW 8

static xcb_connection_t *cl;
static xcb_window_t croot;
static xcb_window_t wins[MAXW];
static int nwins;

static const char *prop_names[] = {
	"WM_NAME", "WM_CLASS", "WM_HINTS", "WM_NORMAL_HINTS", "WM_TRANSIENT_FOR",
	"WM_PROTOCOLS", "WM_ICON_NAME", "_NET_WM_NAME", "_NET_WM_ICON_NAME",
	"_NET_WM_WINDOW_TYPE", "_NET_WM_STATE", "_NET_WM_STRUT", "_NET_WM_STRUT_PARTIAL",
	"_NET_WM_PID", "_NET_WM_DESKTOP", "_SWM_WS", "_NET_WM_WINDOW_OPACITY", "WM_STATE",
	"_NET_WM_USER_TIME", "_NET_WM_ALLOWED_ACTIONS",
};
static const char *root_prop_names[] = { "_NET_DESKTOP_NAMES", "_NET_CURRENT_DESKTOP",
	"_NET_NUMBER_OF_DESKTOPS", "_NET_ACTIVE_WINDOW" };
static const char *type_names[] = { "STRING", "UTF8_STRING", "ATOM", "CARDINAL", "WINDOW",
	"WM_HINTS", "WM_SIZE_HINTS" };
static const char *msg_names[] = { "_NET_WM_STATE", "_NET_ACTIVE_WINDOW", "_NET_CLOSE_WINDOW",
	"_NET_MOVERESIZE_WINDOW", "_NET_RESTACK_WINDOW", "_NET_CURRENT_DESKTOP", "_NET_WM_DESKTOP",
	"WM_CHANGE_STATE", "_NET_REQUEST_FRAME_EXTENTS", "_NET_WM_MOVERESIZE",
	"_NET_NUMBER_OF_DESKTOPS", "_SWM_WS" };
static const char *val_names[] = { "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ",
	"_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_ABOVE", "_NET_WM_STATE_BELOW",
	"_NET_WM_STATE_HIDDEN", "_NET_WM_STATE_STICKY", "_NET_WM_STATE_SKIP_TASKBAR",
	"_NET_WM_STATE_SKIP_PAGER", "_NET_WM_STATE_DEMANDS_ATTENTION",
	"_NET_WM_WINDOW_TYPE_DIALOG", "_NET_WM_WINDOW_TYPE_DOCK", "_NET_WM_WINDOW_TYPE_TOOLBAR",
	"_NET_WM_WINDOW_TYPE_UTILITY", "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_NORMAL",
	"_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_NOTIFICATION", "WM_DELETE_WINDOW",
	"WM_TAKE_FOCUS", "_NET_WM_STATE_MAXIMIZED_VERT" };
#define N(a) (sizeof(a) / sizeof((a)[0]))
static xcb_atom_t prop_a[N(prop_names)], root_a[N(root_prop_names)], type_a[N(type_names)],
    msg_a[N(msg_names)], val_a[N(val_names)];

static void intern(const char **names, xcb_atom_t *out, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(cl,
		    xcb_intern_atom(cl, 0, strlen(names[i]), names[i]), NULL);
		out[i] = r ? r->atom : XCB_ATOM_NONE;
		free(r);
	}
}

static void client_connect(void)
{
	if (cl)
		xcb_disconnect(cl);
	cl = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(cl))
		abort();
	croot = xcb_setup_roots_iterator(xcb_get_setup(cl)).data->root;
	intern(prop_names, prop_a, N(prop_names));
	intern(root_prop_names, root_a, N(root_prop_names));
	intern(type_names, type_a, N(type_names));
	intern(msg_names, msg_a, N(msg_names));
	intern(val_names, val_a, N(val_names));
}

/* The WM state an input can change, as LLVMFuzzerInitialize left it. */
#define MAXS 4
#define MAXR 16
static struct {
	int nr;
	int ws_idx[MAXR], prior_idx[MAXR];		/* per region in s->rl; -2 = NULL */
	struct swm_region *r_focus;
	bool ws_exists[SWM_WS_MAX + 1];			/* index idx + 1 (root ws is -1) */
	struct swm_region *old_r[SWM_WS_MAX + 1];
	int16_t px, py;
	struct { xcb_atom_t type; uint8_t format; int len; void *val; } prop[N(root_prop_names)];
} snap[MAXS];
static int nscreens;

static void snapshot_wm(void)
{
	struct swm_region *r;
	struct workspace *ws;

	nscreens = get_screen_count();
	if (nscreens > MAXS)
		abort();
	for (int i = 0; i < nscreens; i++) {
		struct swm_screen *s = &screens[i];
		snap[i].nr = 0;
		TAILQ_FOREACH(r, &s->rl, entry) {
			if (snap[i].nr >= MAXR)
				abort();
			snap[i].ws_idx[snap[i].nr] = r->ws ? r->ws->idx : -2;
			snap[i].prior_idx[snap[i].nr] = r->ws_prior ? r->ws_prior->idx : -2;
			snap[i].nr++;
		}
		snap[i].r_focus = s->r_focus;
		RB_FOREACH(ws, workspace_tree, &s->workspaces) {
			snap[i].ws_exists[ws->idx + 1] = true;
			snap[i].old_r[ws->idx + 1] = ws->old_r;
		}
		xcb_query_pointer_reply_t *qp = xcb_query_pointer_reply(conn,
		    xcb_query_pointer(conn, s->root), NULL);
		if (qp == NULL)
			abort();
		snap[i].px = qp->root_x; snap[i].py = qp->root_y;
		free(qp);
		for (size_t k = 0; k < N(root_prop_names); k++) {
			xcb_get_property_reply_t *gp = xcb_get_property_reply(conn,
			    xcb_get_property(conn, 0, s->root, root_a[k], XCB_GET_PROPERTY_TYPE_ANY,
			    0, UINT32_MAX), NULL);
			if (gp == NULL)
				abort();
			snap[i].prop[k].type = gp->type;
			snap[i].prop[k].format = gp->format;
			snap[i].prop[k].len = xcb_get_property_value_length(gp);
			if (gp->type != XCB_ATOM_NONE) {
				snap[i].prop[k].val = malloc(snap[i].prop[k].len + 1);
				if (snap[i].prop[k].val == NULL)
					abort();
				memcpy(snap[i].prop[k].val, xcb_get_property_value(gp),
				    snap[i].prop[k].len);
			}
			free(gp);
		}
	}
}

static struct workspace *ws_or_null(struct swm_screen *s, int idx)
{
	return idx == -2 ? NULL : get_workspace(s, idx);
}

/* After the input's windows are unmanaged: put the WM back into the snapshot's state. */
static void reset_wm(void)
{
	struct swm_region *r;
	struct workspace *ws, *nws;
	int k;

	for (int i = 0; i < nscreens; i++) {
		struct swm_screen *s = &screens[i];
		k = 0;
		TAILQ_FOREACH(r, &s->rl, entry) {
			ws = ws_or_null(s, snap[i].ws_idx[k++]);
			if (ws && r->ws != ws)
				switch_workspace(r, ws, true, false);
		}
	}
	swm_settle();

	for (int i = 0; i < nscreens; i++) {
		struct swm_screen *s = &screens[i];
		if (snap[i].r_focus && s->r_focus != snap[i].r_focus)
			focus_region(snap[i].r_focus);
		k = 0;
		TAILQ_FOREACH(r, &s->rl, entry) {
			r->ws_prior = ws_or_null(s, snap[i].prior_idx[k]);
			k++;
		}
		RB_FOREACH_SAFE(ws, workspace_tree, &s->workspaces, nws) {
			if (snap[i].ws_exists[ws->idx + 1]) {
				ws->old_r = snap[i].old_r[ws->idx + 1];
				continue;
			}
			/* Created by this input; nothing may still use it. */
			if (!TAILQ_EMPTY(&ws->winlist) || ws->r)
				abort();
			workspace_remove(ws);
		}
		xcb_warp_pointer(conn, XCB_NONE, s->root, 0, 0, 0, 0, snap[i].px, snap[i].py);
		for (size_t p = 0; p < N(root_prop_names); p++) {
			if (snap[i].prop[p].type == XCB_ATOM_NONE)
				xcb_delete_property(conn, s->root, root_a[p]);
			else
				xcb_change_property(conn, XCB_PROP_MODE_REPLACE, s->root,
				    root_a[p], snap[i].prop[p].type, snap[i].prop[p].format,
				    snap[i].prop[p].len / (snap[i].prop[p].format / 8),
				    snap[i].prop[p].val);
		}
	}
	swm_settle();
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
	(void)argc; (void)argv;
	swm_harness_init(NULL);
	client_connect();
	swm_settle();
	snapshot_wm();
	return 0;
}

/* Sync the client, then let the WM process everything that resulted. */
static void settle_all(void)
{
	xcb_generic_event_t *e;
	if (!xcb_connection_has_error(cl)) {
		free(xcb_get_input_focus_reply(cl, xcb_get_input_focus(cl), NULL));
		while ((e = xcb_poll_for_event(cl)))
			free(e);
	}
	swm_settle();
}

struct rd { const uint8_t *p; size_t n; };
static uint8_t u8(struct rd *r) { if (!r->n) return 0; r->n--; return *r->p++; }
static uint16_t u16(struct rd *r) { uint16_t v = u8(r); return v | (uint16_t)u8(r) << 8; }
static uint32_t u32(struct rd *r) { uint32_t v = u16(r); return v | (uint32_t)u16(r) << 16; }
static xcb_window_t pickw(struct rd *r) { return nwins ? wins[u8(r) % nwins] : croot; }

/* A 32-bit value that is often meaningful: one of our windows, an interesting atom, or raw. */
static uint32_t val32(struct rd *r)
{
	uint8_t k = u8(r);
	switch (k & 3) {
	case 0: return nwins ? wins[(k >> 2) % nwins] : 0;
	case 1: return val_a[(k >> 2) % N(val_a)];
	case 2: return k >> 2;
	default: return u32(r);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct rd r = { data, size };
	int ops = 0;

	if (xcb_connection_has_error(cl))
		client_connect();
	nwins = 0;

	while (r.n && ops++ < 64) {
		uint8_t op = u8(&r) % 9;
		switch (op) {
		case 0: { /* create */
			if (nwins >= MAXW)
				break;
			xcb_window_t w = xcb_generate_id(cl);
			uint32_t mask = XCB_CW_EVENT_MASK, ev = XCB_EVENT_MASK_PROPERTY_CHANGE |
			    XCB_EVENT_MASK_STRUCTURE_NOTIFY;
			int16_t x = (int16_t)u16(&r), y = (int16_t)u16(&r);
			uint16_t w_ = u16(&r) % 2000 + 1, h_ = u16(&r) % 2000 + 1;
			xcb_window_t parent = (u8(&r) & 7) == 0 && nwins ? wins[0] : croot;
			xcb_create_window(cl, XCB_COPY_FROM_PARENT, w, parent, x, y, w_, h_,
			    u8(&r) % 4, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, mask, &ev);
			wins[nwins++] = w;
			break;
		}
		case 1: case 2: { /* property on a window / on root */
			xcb_window_t w;
			xcb_atom_t prop, type;
			uint8_t sel = u8(&r), fmtb = u8(&r), len = u8(&r) % 64;
			uint32_t buf[64];
			if (op == 1) { w = pickw(&r); prop = prop_a[sel % N(prop_a)]; }
			else { w = croot; prop = root_a[sel % N(root_a)]; }
			type = type_a[(sel >> 5) % N(type_a)];
			if (fmtb & 1) {
				for (int i = 0; i < len; i++)
					buf[i] = val32(&r);
				xcb_change_property(cl, XCB_PROP_MODE_REPLACE, w, prop, type, 32, len, buf);
			} else {
				uint8_t *b = (uint8_t *)buf;
				int l = len * 4 < (int)r.n ? len * 4 : (int)r.n;
				memcpy(b, r.p, l); r.p += l; r.n -= l;
				xcb_change_property(cl, (fmtb >> 1) & 1 ? XCB_PROP_MODE_APPEND :
				    XCB_PROP_MODE_REPLACE, w, prop, type, 8, l, b);
			}
			break;
		}
		case 3: if (nwins) xcb_map_window(cl, pickw(&r)); break;
		case 4: if (nwins) xcb_unmap_window(cl, pickw(&r)); break;
		case 5: { /* configure */
			if (!nwins)
				break;
			xcb_window_t w = pickw(&r);
			uint16_t mask = u8(&r) & 0x7f;
			uint32_t v[7]; int n = 0;
			for (int b = 0; b < 7; b++)
				if (mask & (1 << b)) {
					uint32_t x = u16(&r);
					if (b == 5) x = nwins ? wins[x % nwins] : 0;
					if (b == 5 && x == w) x = croot;
					if (b == 6) x %= 5;
					v[n++] = x;
				}
			if ((mask & XCB_CONFIG_WINDOW_SIBLING) && !(mask & XCB_CONFIG_WINDOW_STACK_MODE))
				mask &= ~XCB_CONFIG_WINDOW_SIBLING, n = 0;
			if (n == 0 && mask) break;
			xcb_configure_window(cl, w, mask, v);
			break;
		}
		case 6: { /* root client message, as EWMH clients send them */
			xcb_client_message_event_t ev;
			memset(&ev, 0, sizeof ev);
			ev.response_type = XCB_CLIENT_MESSAGE;
			ev.format = 32;
			ev.type = msg_a[u8(&r) % N(msg_a)];
			ev.window = pickw(&r);
			for (int i = 0; i < 5; i++)
				ev.data.data32[i] = val32(&r);
			xcb_send_event(cl, 0, croot, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT |
			    XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char *)&ev);
			break;
		}
		case 7: { /* destroy */
			if (!nwins)
				break;
			int i = u8(&r) % nwins;
			xcb_destroy_window(cl, wins[i]);
			wins[i] = wins[--nwins];
			break;
		}
		case 8: settle_all(); break;
		}
		if (xcb_connection_has_error(cl))
			break;
	}
	settle_all();

	/* Tear down: this input's windows go away and the WM unmanages them; then the WM's
	 * workspace, focus and root-property state is reset to the snapshot. */
	if (!xcb_connection_has_error(cl))
		for (int i = 0; i < nwins; i++)
			xcb_destroy_window(cl, wins[i]);
	else
		client_connect();	/* closing the broken connection destroys its windows */
	nwins = 0;
	settle_all();
	reset_wm();
	return 0;
}
