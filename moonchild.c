#include <assert.h>
#include <fcntl.h>
#include <libinput.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/libinput.h>
#include <wlr/backend/session.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_ext_workspace_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <wlr/util/transform.h>
#include <xkbcommon/xkbcommon.h>

#define LENGTH(X)        (sizeof X / sizeof X[0])
#define MAX(A, B)        ((A) > (B) ? (A) : (B))
#define MIN(A, B)        ((A) < (B) ? (A) : (B))
#define CLEANMASK(mask)  ((mask) & ~WLR_MODIFIER_CAPS & ~WLR_MODIFIER_MOD2)
#define LISTEN(E, L, H)  wl_signal_add((E), ((L)->notify = (H), (L)))
#define LISTEN_STATIC(E, H) do { assert(nstatics < (int)LENGTH(statics)); \
	LISTEN((E), &statics[nstatics], (H)); nstatics++; } while (0)

enum { LyrBg, LyrBottom, LyrTile, LyrTop, LyrFS, LyrDialog, LyrOverlay, LyrSwitcher,
	LyrDrag, LyrLock, NLayers };

typedef union {
	int i;
	const void *v;
} Arg;

typedef struct {
	uint32_t mod;
	xkb_keysym_t keysym;
	void (*func)(const Arg *);
	const Arg arg;
} Key;
#define LOCKED (1u << 31) /* in a Key's mod: also works while locked */
#define REPEAT (1u << 30) /* in a Key's mod: repeats while held */

typedef struct {
	const char *name;
	float scale;
} MonitorRule;

typedef struct Monitor Monitor;

typedef struct Client Client;
struct Client {
	struct wl_list link;  /* strip order, or dialogs newest first */
	struct wl_list flink; /* MRU order, not for dialogs */
	struct wlr_xdg_toplevel *xdg;
	struct wlr_xdg_toplevel_decoration_v1 *deco;
	struct wlr_scene_tree *scene;
	Monitor *mon;   /* NULL while unmapped or with no outputs; a dialog's is root(c)->mon */
	Client *parent; /* set for a dialog: floats over its parent */
	int ws;
	struct wlr_foreign_toplevel_handle_v1 *ftl; /* while mapped */
	struct wl_listener map, unmap, commit, configure, destroy, fullscreen_req,
		maximize_req, appid, title, deco_mode, deco_destroy,
		ftl_activate, ftl_close, ftl_fullscreen, ftl_rect;
};

typedef struct {
	struct wl_list link;
	struct wlr_layer_surface_v1 *ls;
	struct wlr_scene_layer_surface_v1 *scene;
	struct wlr_scene_tree *popups;
	Monitor *mon;
	struct wl_listener map, unmap, commit, destroy;
} LayerSurface;

typedef struct {
	struct wlr_xdg_popup *p;
	struct wlr_scene_tree *parent;
	struct wl_listener commit, reposition, destroy;
} Popup;

typedef struct {
	struct wlr_keyboard *kb;
	struct wl_listener modifiers, key, destroy;
} Keyboard;

/* function declarations */
static void cycle(const Arg *arg);
static void displays(const Arg *arg);
static void focusorspawn(const Arg *arg);
static void focusstep(const Arg *arg);
static void killclient(const Arg *arg);
static void menu(const Arg *arg);
static void movestep(const Arg *arg);
static void spawn(const Arg *arg);
static void launch(const Arg *arg);
static void tag(const Arg *arg);
static void tagstep(const Arg *arg);
static void togglefullscreen(const Arg *arg);
static void resizesplit(const Arg *arg);
static void togglesplit(const Arg *arg);
static void view(const Arg *arg);
static void wsstep(const Arg *arg);

#include "config.h"

#define NWS ((int)LENGTH(wsnames))

struct Monitor {
	struct wl_list link;
	struct wlr_output *output; /* NULL while parked */
	char name[64];
	struct wlr_box m, w; /* whole monitor, window area (logical) */
	int ws, prevws;
	Client *cur[NWS]; /* visible client per workspace */
	int split[NWS];   /* also show a neighbour of cur: 1 beside, 2 below */
	int after[NWS];   /* the one after cur, rather than before, if it has both */
	int ratio[NWS];   /* the first half's share, in per mille off 500 */
	struct wlr_ext_workspace_group_handle_v1 *wsgroup;
	struct wlr_ext_workspace_handle_v1 *wsh[NWS];
	struct wlr_session_lock_surface_v1 *locksurf;
	struct wlr_scene_tree *locktree;
	int lockwait; /* no frame here shows the lock yet */
	struct wl_listener frame, request_state, destroy, locksurf_destroy;
};

/* variables */
static struct wl_display *dpy;
static struct wl_event_loop *loop;
static struct wl_event_source *drawsrc, *repeatsrc;
static const Key *held;     /* a REPEAT binding, while its key is down */
static struct wlr_scene_rect *border; /* around the focused half of a split */
static Monitor *resizing;   /* whose split divider is being dragged */
static Client *warped;      /* focused when the pointer was last brought along */
static double edgex, edgey; /* pointer pushed past the layout's edges */
static uint32_t edgetime;   /* when it last moved */
static const int sigs[] = { SIGINT, SIGTERM, SIGHUP };
static struct wl_event_source *srcs[LENGTH(sigs) + 1]; /* sigs, then ctl; removed at exit */
static char ctlpath[PATH_MAX]; /* $MOONCHILD */
static struct wlr_backend *backend;
static struct wlr_session *session;
static struct wlr_renderer *drw;
static struct wlr_allocator *alloc;
static struct wlr_compositor *compositor;
static struct wl_listener gpulost;
static struct wlr_scene *scene;
static struct wlr_scene_tree *layers[NLayers];
static struct wlr_scene_output_layout *scene_layout;
static struct wlr_output_layout *output_layout;
static struct wlr_pointer_gestures_v1 *gestures;
static struct wlr_cursor *cursor;
static struct wlr_xcursor_manager *cursor_mgr;
static struct wlr_seat *seat;
static struct wl_list clients; /* Client.link */
static struct wl_list mons;    /* Monitor.link */
static struct wl_list fstack;  /* Client.flink */
static struct wl_list dialogs; /* Client.link */
static struct wlr_scene_tree *switcher;
static struct wlr_foreign_toplevel_manager_v1 *toplevelmgr;
static struct wlr_ext_workspace_manager_v1 *wsmgr;
static struct wl_list layersurfs; /* LayerSurface.link */
static LayerSurface *focuslayer;  /* layer surface wanting the keyboard */
static Client *activec;           /* toplevel told it is activated */
static struct wlr_session_lock_v1 *curlock;
static struct wlr_scene_rect *lockbg;
static struct wl_listener lock_newsurf, lock_unlock, lock_destroy;
static int locked;
static int quitting; /* quit on purpose, unlocked: the only exit that's 0 */
static Monitor *selmon;
static int nkeyboards;
static struct xkb_keymap *keymap; /* shared: the seat resends it whenever the pointer changes */
static int swiping;             /* 0 not ours, 1 ours, 2 ours but it woke the displays */
static uint32_t swallowed;      /* buttons whose release is dropped, by code & 31 */
static int cycling, cycleidx; /* window switcher */
static Client *previewc;      /* a taskbar's hovered window, shown beside previewr */
static struct wlr_box previewr;
static int cyclemode;         /* 1 this workspace, 2 cycleid's windows, 3 all */
static char cycleid[128];
static int asleep;
static int lockpending;         /* locked not yet sent */
static struct wlr_idle_notifier_v1 *idle;
static struct wlr_idle_inhibit_manager_v1 *inhibitmgr;
static struct wl_list parked; /* monitors gone with the session to another VT, windows and all */
static struct wl_listener statics[32]; /* removed at exit: wlroots asserts on leftovers */
static int nstatics;
static uint32_t cyclemods, keymods;
static double swipedx, swipedy;
static double grabx, graby; /* layout origin of the pointer focus */

static void
die(const char *msg)
{
	fprintf(stderr, "moonchild: %s\n", msg);
	exit(1);
}

static void *
ecalloc(size_t n, size_t size)
{
	void *p = calloc(n, size);
	if (!p)
		die("out of memory");
	return p;
}

static void
rgba(uint32_t c, float f[4])
{
	f[0] = (c >> 24) / 255.0f;
	f[1] = (c >> 16 & 0xff) / 255.0f;
	f[2] = (c >> 8 & 0xff) / 255.0f;
	f[3] = (c & 0xff) / 255.0f;
}

/* clients */
static Client *
adjacent(Client *c, int dir)
{
	struct wl_list *l = &c->link;
	Client *n;
	while ((l = dir > 0 ? l->next : l->prev) != &clients) {
		n = wl_container_of(l, n, link);
		if (n->mon == c->mon && n->ws == c->ws)
			return n;
	}
	return NULL;
}

/* the last of c's workspace's windows going dir */
static Client *
farthest(Client *c, int dir)
{
	Client *n = adjacent(c, dir);
	return n ? farthest(n, dir) : c;
}

static Client *
neighbour(Client *c)
{
	Client *n = adjacent(c, +1);
	return n ? n : adjacent(c, -1);
}

static Client *
selclient(void)
{
	return selmon ? selmon->cur[selmon->ws] : NULL;
}

static Client *
clientfromtoplevel(struct wlr_xdg_toplevel *t)
{
	struct wlr_scene_tree *tree = t ? t->base->data : NULL;
	return tree ? tree->node.data : NULL;
}

static Client *
clientfromsurface(struct wlr_surface *s)
{
	return clientfromtoplevel(s ? wlr_xdg_toplevel_try_from_wlr_surface(s) : NULL);
}

static Client *
root(Client *c)
{
	return c->parent ? root(c->parent) : c;
}

/* what gets the keyboard: the newest dialog anywhere under c */
static Client *
top(Client *c)
{
	Client *d;
	wl_list_for_each(d, &dialogs, link)
		if (root(d) == c)
			return d;
	return c;
}

/* a split workspace shows cur and a neighbour not fullscreen: 1 for the left one, 2 for the right, else 0 */
static int
half(Client *c)
{
	Monitor *m = c->mon;
	Client *cur = m->cur[c->ws], *o;
	int a = m->after[c->ws];

	if (!m->split[c->ws] || !cur || cur->xdg->scheduled.fullscreen)
		return 0;
	if (!(o = adjacent(cur, a ? +1 : -1)) || o->xdg->scheduled.fullscreen)
		o = adjacent(cur, (a = !a) ? +1 : -1);
	if (!o || o->xdg->scheduled.fullscreen || (c != cur && c != o))
		return 0;
	return (c == cur) == a ? 1 : 2;
}

static int
visible(Client *c)
{
	Client *r = root(c);
	return r->ws == r->mon->ws && (r == r->mon->cur[r->ws] || half(r));
}

static struct wlr_box
halfbox(Monitor *m, int ws, int h)
{
	struct wlr_box b = m->w;
	int *pos = m->split[ws] == 2 ? &b.y : &b.x, first;
	int *len = m->split[ws] == 2 ? &b.height : &b.width;

	if (!h)
		return b;
	first = *len * (500 + m->ratio[ws]) / 1000;
	*pos += h == 1 ? 0 : first;
	*len = h == 1 ? first : *len - first;
	return (struct wlr_box){ b.x + borderpx, b.y + borderpx,
		b.width - 2 * borderpx, b.height - 2 * borderpx };
}

static struct wlr_box
clientbox(Client *c)
{
	Client *r = root(c);

	return r->xdg->scheduled.fullscreen ? r->mon->m : halfbox(r->mon, r->ws, half(r));
}

/* each of these sends a configure, so only call them on a change */
static void
tile(Client *c)
{
	wlr_xdg_toplevel_set_wm_capabilities(c->xdg,
		WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN
		| WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE);
	wlr_xdg_toplevel_set_tiled(c->xdg, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
	wlr_xdg_toplevel_set_maximized(c->xdg, true);
}

static void
floating(Client *c)
{
	wlr_xdg_toplevel_set_wm_capabilities(c->xdg, 0);
	wlr_xdg_toplevel_set_tiled(c->xdg, 0);
	wlr_xdg_toplevel_set_maximized(c->xdg, false);
	wlr_xdg_toplevel_set_fullscreen(c->xdg, false);
	wlr_xdg_toplevel_set_size(c->xdg, 0, 0);
}

static void
framedone(struct wlr_surface *s, int sx, int sy, void *data)
{
	wlr_surface_send_frame_done(s, data);
}

/* hidden windows get no frames: one after each configure lets them draw it, for the switcher */
static void
hiddenframe(void *data)
{
	Client *c = data;
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_surface_for_each_surface(c->xdg->base->surface, framedone, &now);
}

static void
configurenotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, configure);
	if (!c->scene->node.enabled && c->xdg->base->surface->mapped) /* idle: once the configure is sent */
		wl_event_loop_add_idle(loop, hiddenframe, c);
}

static void
setsize(Client *c, struct wlr_box *b)
{
	if (c->xdg->scheduled.width != b->width || c->xdg->scheduled.height != b->height)
		wlr_xdg_toplevel_set_size(c->xdg, b->width, b->height);
}

/* a dialog's size: capped to max, freed again when it shrinks by itself */
static int
fit(int want, int sched, int max)
{
	return want > max ? max : want < sched ? 0 : sched;
}

static void
place(Client *c, struct wlr_box b)
{
	struct wlr_box *g = &c->xdg->base->geometry;
	int x = b.x, y = b.y;

	if (c->parent) {
		setsize(c, &(struct wlr_box){
			.width = fit(g->width, c->xdg->scheduled.width, b.width),
			.height = fit(g->height, c->xdg->scheduled.height, b.height) });
		x += (b.width - g->width) / 2;
		y += (b.height - g->height) / 2;
	}
	wlr_scene_node_set_position(&c->scene->node, x, y);
}

static void
setactive(Client *c, int on)
{
	if (c && c->xdg->scheduled.activated != on)
		wlr_xdg_toplevel_set_activated(c->xdg, on);
	if (c)
		wlr_foreign_toplevel_handle_v1_set_activated(c->ftl, on);
}

/* taskbars list the windows on the workspace an output shows */
static void
ftlshow(Client *c, struct wlr_output *o)
{
	Monitor *m;

	wlr_foreign_toplevel_handle_v1_set_fullscreen(c->ftl, c->xdg->scheduled.fullscreen);
	wl_list_for_each(m, &mons, link)
		if (m->output != o)
			wlr_foreign_toplevel_handle_v1_output_leave(c->ftl, m->output);
	if (o)
		wlr_foreign_toplevel_handle_v1_output_enter(c->ftl, o);
}

static void drawswitcher(void);
static void checkidle(void);
static void motionnotify(uint32_t time);

static void
drawnow(void *data)
{
	drawsrc = NULL;
	drawswitcher();
	checkidle();
}

static void
redraw(void)
{
	if (!drawsrc)
		drawsrc = wl_event_loop_add_idle(loop, drawnow, NULL);
}

static void
arrange(Monitor *m)
{
	struct wlr_box b;
	struct wlr_scene_node *st;
	Client *c;
	int v, h, i;

	if (!m || !m->output)
		return;
	for (i = 0; i < NWS; i++)
		wlr_ext_workspace_handle_v1_set_active(m->wsh[i], i == m->ws);
	wl_list_for_each(c, &clients, link) {
		if (c->mon != m)
			continue;
		ftlshow(c, c->ws == m->ws ? m->output : NULL);
		h = half(c);
		wlr_scene_node_set_enabled(&c->scene->node, (v = c->ws == m->ws && (c == m->cur[c->ws] || h)));
		wlr_scene_node_reparent(&c->scene->node,
			layers[c->xdg->scheduled.fullscreen ? LyrFS : LyrTile]);
		/* hidden on a split one: a half's size, as the switcher shows */
		b = c->xdg->scheduled.fullscreen ? m->m : halfbox(m, c->ws, v ? h : !!m->split[c->ws]);
		if (v || !resizing)
			setsize(c, &b);
		st = wl_container_of(c->scene->children.next, st, link); /* its surfaces, not popups */
		wlr_scene_subsurface_tree_set_clip(st, m->split[c->ws] ? &(struct wlr_box){
			c->xdg->base->geometry.x, c->xdg->base->geometry.y, b.width, b.height } : NULL);
		place(c, b);
	}
	wl_list_for_each(c, &dialogs, link) {
		if (root(c)->mon != m)
			continue;
		ftlshow(c, root(c)->ws == m->ws ? m->output : NULL);
		wlr_scene_node_set_enabled(&c->scene->node, visible(c));
		place(c, clientbox(c));
	}
	if (m == selmon) {
		if ((h = (c = selclient()) ? half(c) : 0)) {
			b = halfbox(m, m->ws, h);
			wlr_scene_node_set_position(&border->node, b.x - borderpx, b.y - borderpx);
			wlr_scene_rect_set_size(border, b.width + 2 * borderpx, b.height + 2 * borderpx);
			/* focus moved by keyboard or swipe: bring the pointer along, off the other half */
			if (c != warped && !locked && !resizing
					&& wlr_box_contains_point(&m->w, cursor->x, cursor->y)
					&& !wlr_box_contains_point(&(struct wlr_box){ b.x - 2 * borderpx,
					b.y - 2 * borderpx, b.width + 4 * borderpx, b.height + 4 * borderpx },
					cursor->x, cursor->y))
				wlr_cursor_warp_closest(cursor, NULL, b.x + b.width / 2, b.y + b.height / 2);
		}
		wlr_scene_node_set_enabled(&border->node, h);
		warped = c;
	}
	motionnotify(0);
	redraw();
}

static void
refocus(void)
{
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(seat);
	struct wlr_surface *s = NULL;
	Client *c = selclient();
	Monitor *m;

	if (locked) {
		wl_list_for_each(m, &mons, link) /* selmon's, else the first */
			if (m->locksurf && (!s || m == selmon))
				s = m->locksurf->surface;
	} else if (focuslayer) {
		s = focuslayer->ls->surface;
	} else if (c) {
		s = top(c)->xdg->base->surface;
	}
	if (locked || (s != seat->keyboard_state.focused_surface && !seat->drag))
		wlr_seat_keyboard_end_grab(seat); /* a menu's grab would keep the keyboard */
	if (!s)
		wlr_seat_keyboard_notify_clear_focus(seat);
	else
		wlr_seat_keyboard_notify_enter(seat, s, kb ? kb->keycodes : NULL,
			kb ? kb->num_keycodes : 0, kb ? &kb->modifiers : NULL);
}

static int
exclusive(LayerSurface *l)
{
	return l->ls->current.keyboard_interactive
		== ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
}

static int
ondemand(LayerSurface *l)
{
	return l->ls->current.keyboard_interactive
		== ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND;
}

static void
focus(Client *c)
{
	Client *t, *o;

	if (focuslayer && !exclusive(focuslayer))
		focuslayer = NULL;
	if (c && !(c = root(c))->mon->output) /* parked till its monitor's back */
		return;
	if (c) {
		if (c->ws != c->mon->ws) {
			c->mon->prevws = c->mon->ws;
			c->mon->ws = c->ws;
		}
		selmon = c->mon;
		if ((o = c->mon->cur[c->ws]) && (adjacent(c, +1) == o || adjacent(c, -1) == o))
			c->mon->after[c->ws] = adjacent(c, +1) == o; /* a split keeps the one it came from */
		c->mon->cur[c->ws] = c;
		wl_list_remove(&c->flink);
		wl_list_insert(&fstack, &c->flink);
	}
	t = c ? top(c) : NULL;
	if (activec != t)
		setactive(activec, 0);
	setactive(t, 1);
	activec = t;
	refocus();
	arrange(selmon);
}

static void
setfullscreen(Client *c, int on)
{
	wlr_xdg_toplevel_set_fullscreen(c->xdg, on);
	if (c->mon)
		arrange(c->mon);
	else if (selmon) /* not mapped yet */
		setsize(c, on ? &selmon->m : &selmon->w);
}

static void
ftlactivate(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, ftl_activate);
	if (!locked && root(c)->mon)
		focus(c);
}

static void
ftlclose(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, ftl_close);
	wlr_xdg_toplevel_send_close(top(c)->xdg);
}

static void
ftlfullscreen(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, ftl_fullscreen);
	struct wlr_foreign_toplevel_handle_v1_fullscreen_event *ev = data;
	if (!c->parent && c->mon)
		setfullscreen(c, ev->fullscreen);
}

/* a taskbar's icon for c, under the pointer: preview c beside it, till the pointer
 * leaves it or the rectangle is emptied */
static void
ftlrect(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, ftl_rect);
	struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *ev = data;
	struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(ev->surface);
	struct wlr_box b = { 0 };
	int x, y;

	if (ls && ls->data && ls->surface->mapped
			&& wlr_scene_node_coords(&((LayerSurface *)ls->data)->scene->tree->node, &x, &y))
		b = (struct wlr_box){ x + ev->x, y + ev->y, ev->width, ev->height };
	if (wlr_box_contains_point(&b, cursor->x, cursor->y)) { /* other taskbars set every icon's */
		previewc = c;
		previewr = b;
	} else if (previewc == c) {
		previewc = NULL;
	}
	redraw();
}

static void
ftlcreate(Client *c)
{
	c->ftl = wlr_foreign_toplevel_handle_v1_create(toplevelmgr);
	wlr_foreign_toplevel_handle_v1_set_title(c->ftl, c->xdg->title ? c->xdg->title : "");
	wlr_foreign_toplevel_handle_v1_set_app_id(c->ftl, c->xdg->app_id ? c->xdg->app_id : "");
	if (c->parent)
		wlr_foreign_toplevel_handle_v1_set_parent(c->ftl, c->parent->ftl);
	LISTEN(&c->ftl->events.request_activate, &c->ftl_activate, ftlactivate);
	LISTEN(&c->ftl->events.request_close, &c->ftl_close, ftlclose);
	LISTEN(&c->ftl->events.request_fullscreen, &c->ftl_fullscreen, ftlfullscreen);
	LISTEN(&c->ftl->events.set_rectangle, &c->ftl_rect, ftlrect);
}

static void
ftldestroy(Client *c)
{
	if (!c->ftl)
		return;
	wl_list_remove(&c->ftl_activate.link);
	wl_list_remove(&c->ftl_close.link);
	wl_list_remove(&c->ftl_fullscreen.link);
	wl_list_remove(&c->ftl_rect.link);
	wlr_foreign_toplevel_handle_v1_destroy(c->ftl);
	c->ftl = NULL;
}

/* taskbars list windows in the order they were announced: so theirs is the
 * strip's, announce the windows from this one on again */
static void
ftlreannounce(struct wl_list *from)
{
	Client *c;

	for (; from != &clients; from = from->next) {
		c = wl_container_of(from, c, link);
		ftldestroy(c);
		ftlcreate(c);
		wlr_foreign_toplevel_handle_v1_set_activated(c->ftl, c == activec);
		ftlshow(c, c->mon && c->ws == c->mon->ws ? c->mon->output : NULL);
	}
	wl_list_for_each(c, &dialogs, link) /* their parents' went */
		wlr_foreign_toplevel_handle_v1_set_parent(c->ftl, c->parent->ftl);
}

/* c's dialogs go to np, or into the strip after c when it has no parent */
static void
orphan(Client *c, Client *np)
{
	Client *d, *tmp;
	int moved = 0;

	wl_list_for_each_safe(d, tmp, &dialogs, link) {
		if (d->parent != c)
			continue;
		wlr_foreign_toplevel_handle_v1_set_parent(d->ftl, np ? np->ftl : NULL);
		if ((d->parent = np))
			continue;
		wl_list_remove(&d->link);
		wl_list_insert(&c->link, &d->link);
		wl_list_insert(fstack.prev, &d->flink);
		d->mon = c->mon;
		d->ws = c->ws;
		tile(d);
		moved = 1;
	}
	if (moved)
		ftlreannounce(c->link.next);
}

static void
mapnotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, map);
	Client *p = clientfromtoplevel(c->xdg->parent), *s = selclient();

	if (p && root(p)->mon) {
		c->parent = p;
		ftlcreate(c);
		if (c->xdg->scheduled.maximized) /* parent set after the first commit */
			floating(c);
		wl_list_insert(&dialogs, &c->link);
		wlr_scene_node_reparent(&c->scene->node, layers[LyrDialog]);
		if (root(p) == s)
			focus(p);
		else
			arrange(root(p)->mon);
		return;
	}
	if (c->xdg->parent)
		tile(c);
	c->mon = selmon;
	c->ws = selmon ? selmon->ws : 0;
	wl_list_insert(s ? &s->link : clients.prev, &c->link);
	ftlreannounce(&c->link); /* its taskbar entry too */
	wl_list_insert(fstack.prev, &c->flink);
	if (c->mon)
		focus(c);
}

static void
unmapnotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, unmap);
	Client *p = c->parent, *n;
	Monitor *m = root(c)->mon;

	ftldestroy(c);
	orphan(c, p);
	n = p ? NULL : neighbour(c);
	wl_list_remove(&c->link);
	wl_list_init(&c->link);
	wl_list_remove(&c->flink);
	wl_list_init(&c->flink);
	c->parent = NULL;
	c->mon = NULL;
	if (activec == c)
		activec = NULL;
	if (previewc == c)
		previewc = NULL;
	if (p) {
		if (root(p) == selclient())
			focus(p);
		else
			arrange(m);
		return;
	}
	if (m && m->cur[c->ws] == c) {
		m->cur[c->ws] = n;
		if (m == selmon && c->ws == m->ws) {
			focus(n);
			return;
		}
	}
	arrange(m);
}

static void
decomode(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, deco_mode);
	if (c->xdg->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(c->deco,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

static void
commitnotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, commit);

	if (c->xdg->base->initial_commit) {
		if (c->xdg->parent) {
			floating(c);
		} else {
			tile(c);
			setfullscreen(c, c->xdg->requested.fullscreen);
			if (!selmon)
				wlr_xdg_toplevel_set_size(c->xdg, 0, 0);
		}
		if (c->deco)
			decomode(&c->deco_mode, NULL);
		return;
	}
	if (c->parent && root(c)->mon) /* a tiled window's place does not follow its commits */
		place(c, clientbox(c));
}

static void
fullscreennotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, fullscreen_req);
	if (!c->xdg->base->initialized)
		return;
	if (c->parent || (!c->xdg->base->surface->mapped && c->xdg->parent))
		wlr_xdg_surface_schedule_configure(c->xdg->base);
	else
		setfullscreen(c, c->xdg->requested.fullscreen);
}

static void
maximizenotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, maximize_req);
	if (c->xdg->base->initialized)
		wlr_xdg_surface_schedule_configure(c->xdg->base);
}

static void
appidnotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, appid);
	if (c->ftl)
		wlr_foreign_toplevel_handle_v1_set_app_id(c->ftl, c->xdg->app_id ? c->xdg->app_id : "");
	redraw();
}

static void
titlenotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, title);
	const char *t = c->xdg->title ? c->xdg->title : "";
	if (c->ftl && (!c->ftl->title || strcmp(c->ftl->title, t))) /* clients repeat them */
		wlr_foreign_toplevel_handle_v1_set_title(c->ftl, t);
}

static void
decodestroy(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, deco_destroy);
	wl_list_remove(&c->deco_mode.link);
	wl_list_remove(&c->deco_destroy.link);
	c->deco = NULL;
}

static void
destroynotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, destroy);
	wl_list_remove(&c->map.link);
	wl_list_remove(&c->unmap.link);
	wl_list_remove(&c->commit.link);
	wl_list_remove(&c->configure.link);
	wl_list_remove(&c->destroy.link);
	wl_list_remove(&c->fullscreen_req.link);
	wl_list_remove(&c->maximize_req.link);
	wl_list_remove(&c->appid.link);
	wl_list_remove(&c->title.link);
	wl_list_remove(&c->link);
	wl_list_remove(&c->flink);
	if (c->deco) /* a crashed client's toplevel can go first */
		decodestroy(&c->deco_destroy, NULL);
	c->xdg->base->data = NULL;
	wlr_scene_node_destroy(&c->scene->node);
	free(c);
}

static void
createtoplevel(struct wl_listener *l, void *data)
{
	struct wlr_xdg_toplevel *t = data;
	Client *c = ecalloc(1, sizeof(*c));

	c->xdg = t;
	c->scene = wlr_scene_xdg_surface_create(layers[LyrTile], t->base);
	c->scene->node.data = c;
	wlr_scene_node_set_enabled(&c->scene->node, false);
	t->base->data = c->scene;
	wl_list_init(&c->link);
	wl_list_init(&c->flink);
	LISTEN(&t->base->surface->events.map, &c->map, mapnotify);
	LISTEN(&t->base->surface->events.unmap, &c->unmap, unmapnotify);
	LISTEN(&t->base->surface->events.commit, &c->commit, commitnotify);
	LISTEN(&t->base->events.configure, &c->configure, configurenotify);
	LISTEN(&t->events.destroy, &c->destroy, destroynotify);
	LISTEN(&t->events.request_fullscreen, &c->fullscreen_req, fullscreennotify);
	LISTEN(&t->events.request_maximize, &c->maximize_req, maximizenotify);
	LISTEN(&t->events.set_app_id, &c->appid, appidnotify);
	LISTEN(&t->events.set_title, &c->title, titlenotify);
}

static Monitor *
monat(double x, double y)
{
	struct wlr_output *o = wlr_output_layout_output_at(output_layout, x, y);
	return o ? o->data : NULL;
}

/* the box is in the coordinates of the popup's root: a client or a layer's popups */
static void
unconstrain(Popup *pp)
{
	struct wlr_scene_tree *t = pp->parent;
	struct wlr_box box = { 0 };
	Monitor *m;
	Client *c;
	int lx, ly;

	while (t->node.parent->node.parent != &scene->tree)
		t = t->node.parent;
	wlr_scene_node_coords(&t->node, &lx, &ly);
	if ((c = t->node.data)) {
		if (root(c)->mon)
			box = clientbox(c);
		lx -= c->xdg->base->geometry.x;
		ly -= c->xdg->base->geometry.y;
	} else if ((m = monat(lx, ly))) {
		box = m->m;
	}
	if (!wlr_box_empty(&box)) {
		box.x -= lx;
		box.y -= ly;
		wlr_xdg_popup_unconstrain_from_box(pp->p, &box);
	}
	wlr_xdg_surface_schedule_configure(pp->p->base);
}

static void
popupcommitnotify(struct wl_listener *l, void *data)
{
	Popup *pp = wl_container_of(l, pp, commit);
	struct wlr_xdg_popup *p = pp->p;
	struct wlr_xdg_surface *xp;
	struct wlr_layer_surface_v1 *lp;

	if (!p->base->initial_commit)
		return;
	/* layer-shell popups get their parent after creation, so look it up now */
	xp = wlr_xdg_surface_try_from_wlr_surface(p->parent);
	lp = wlr_layer_surface_v1_try_from_wlr_surface(p->parent);
	if (!(pp->parent = xp ? xp->data : lp && lp->data ? ((LayerSurface *)lp->data)->popups : NULL))
		return;
	if (!p->base->data)
		p->base->data = wlr_scene_xdg_surface_create(pp->parent, p->base);
	unconstrain(pp);
}

static void
popupreposition(struct wl_listener *l, void *data)
{
	Popup *pp = wl_container_of(l, pp, reposition);
	if (pp->parent)
		unconstrain(pp);
}

static void
popupdestroy(struct wl_listener *l, void *data)
{
	Popup *pp = wl_container_of(l, pp, destroy);
	pp->p->base->data = NULL; /* the tree may go with its parent's */
	wl_list_remove(&pp->commit.link);
	wl_list_remove(&pp->reposition.link);
	wl_list_remove(&pp->destroy.link);
	free(pp);
}

static void
createpopup(struct wl_listener *l, void *data)
{
	struct wlr_xdg_popup *p = data;
	Popup *pp = ecalloc(1, sizeof(*pp));

	pp->p = p;
	LISTEN(&p->base->surface->events.commit, &pp->commit, popupcommitnotify);
	LISTEN(&p->events.reposition, &pp->reposition, popupreposition);
	LISTEN(&p->events.destroy, &pp->destroy, popupdestroy);
}

static void
createdeco(struct wl_listener *l, void *data)
{
	struct wlr_xdg_toplevel_decoration_v1 *d = data;
	Client *c = clientfromtoplevel(d->toplevel);

	c->deco = d;
	LISTEN(&d->events.request_mode, &c->deco_mode, decomode);
	LISTEN(&d->events.destroy, &c->deco_destroy, decodestroy);
	decomode(&c->deco_mode, NULL);
}

static void
activate(struct wl_listener *l, void *data)
{
	struct wlr_xdg_activation_v1_request_activate_event *ev = data;
	Client *c = clientfromsurface(ev->surface);
	if (c && root(c)->mon && ev->token->seat && !locked) /* no focus stealing */
		focus(c);
}

/* layer shell */
static const int lyrmap[] = { LyrBg, LyrBottom, LyrTop, LyrOverlay };

static void
arrangelayers(Monitor *m)
{
	struct wlr_box full, usable;
	LayerSurface *l, *kl = NULL;
	int i, pass;

	if (!m)
		return;
	usable = full = m->m;
	for (pass = 0; pass < 2; pass++) /* those taking space first, so the rest fit beside them */
	for (i = LENGTH(lyrmap) - 1; i >= 0; i--)
		wl_list_for_each(l, &layersurfs, link) {
			if (l->mon != m || (int)l->ls->current.layer != i || !l->ls->initialized
					|| (l->ls->configured && !l->ls->surface->mapped)
					|| (l->ls->current.exclusive_zone > 0) == pass)
				continue;
			wlr_scene_layer_surface_v1_configure(l->scene, &full, &usable);
			wlr_scene_node_set_position(&l->popups->node,
				l->scene->tree->node.x, l->scene->tree->node.y);
			if (!kl && i >= ZWLR_LAYER_SHELL_V1_LAYER_TOP && l->ls->surface->mapped
					&& exclusive(l))
				kl = l;
		}
	m->w = usable;
	if (kl)
		focuslayer = kl;
	else if (focuslayer && focuslayer->mon == m
			&& !(focuslayer->ls->surface->mapped && ondemand(focuslayer)))
		focuslayer = NULL;
	refocus();
	arrange(m);
}

static void
layermapnotify(struct wl_listener *lst, void *data)
{
	LayerSurface *l = wl_container_of(lst, l, map);
	arrangelayers(l->mon);
}

static void
layerunmapnotify(struct wl_listener *lst, void *data)
{
	LayerSurface *l = wl_container_of(lst, l, unmap);
	arrangelayers(l->mon); /* it clears focuslayer: the surface is already unmapped */
}

static void
layercommitnotify(struct wl_listener *lst, void *data)
{
	LayerSurface *l = wl_container_of(lst, l, commit);

	if (!l->ls->initial_commit && !l->ls->current.committed)
		return;
	wlr_scene_node_reparent(&l->scene->tree->node, layers[lyrmap[l->ls->current.layer]]);
	arrangelayers(l->mon);
}

static void
layerdestroynotify(struct wl_listener *lst, void *data)
{
	LayerSurface *l = wl_container_of(lst, l, destroy);
	wl_list_remove(&l->map.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->commit.link);
	wl_list_remove(&l->destroy.link);
	wl_list_remove(&l->link);
	if (focuslayer == l)
		focuslayer = NULL;
	wlr_scene_node_destroy(&l->popups->node);
	arrangelayers(l->mon);
	free(l);
}

static void
createlayer(struct wl_listener *lst, void *data)
{
	struct wlr_layer_surface_v1 *ls = data;
	LayerSurface *l;

	if (!ls->output && selmon)
		ls->output = selmon->output;
	if (!ls->output || !ls->output->data) {
		wlr_layer_surface_v1_destroy(ls);
		return;
	}
	l = ecalloc(1, sizeof(*l));
	l->ls = ls;
	l->mon = ls->output->data;
	ls->data = l;
	l->scene = wlr_scene_layer_surface_v1_create(layers[lyrmap[ls->pending.layer]], ls);
	l->popups = wlr_scene_tree_create(layers[LyrOverlay]);
	wl_list_insert(&layersurfs, &l->link);
	LISTEN(&ls->surface->events.map, &l->map, layermapnotify);
	LISTEN(&ls->surface->events.unmap, &l->unmap, layerunmapnotify);
	LISTEN(&ls->surface->events.commit, &l->commit, layercommitnotify);
	LISTEN(&ls->events.destroy, &l->destroy, layerdestroynotify);
}

/* session lock */
static void
placelock(Monitor *m)
{
	if (!m->locksurf)
		return;
	wlr_scene_node_set_position(&m->locktree->node, m->m.x, m->m.y);
	wlr_session_lock_surface_v1_configure(m->locksurf, m->m.width, m->m.height);
}

/* locked is sent once every lit output has shown the lock; on another VT none is */
static void
checklocked(void)
{
	Monitor *m;

	if (!lockpending)
		return;
	if (!session || session->active)
		wl_list_for_each(m, &mons, link)
			if (m->lockwait && m->output->enabled)
				return;
	lockpending = 0;
	wlr_session_lock_v1_send_locked(curlock);
}

/* also the lock's destroy listener: destroyed without unlock, it stays locked */
static void
endlock(struct wl_listener *l, void *data)
{
	wl_list_remove(&lock_newsurf.link);
	wl_list_remove(&lock_unlock.link);
	wl_list_remove(&lock_destroy.link);
	curlock = NULL;
	lockpending = 0;
}

static void
unlocknotify(struct wl_listener *l, void *data)
{
	endlock(NULL, NULL);
	locked = 0;
	wlr_scene_node_set_enabled(&lockbg->node, false);
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
	focus(selclient());
}

static void
locksurfdestroy(struct wl_listener *l, void *data)
{
	Monitor *m = wl_container_of(l, m, locksurf_destroy);
	wl_list_remove(&m->locksurf_destroy.link);
	m->locksurf = NULL;
	refocus();
}

static void
newlocksurface(struct wl_listener *l, void *data)
{
	struct wlr_session_lock_surface_v1 *ls = data;
	Monitor *m = ls->output->data;

	if (!m)
		return;
	m->locksurf = ls;
	m->locktree = wlr_scene_subsurface_tree_create(layers[LyrLock], ls->surface);
	placelock(m);
	LISTEN(&ls->events.destroy, &m->locksurf_destroy, locksurfdestroy);
	refocus();
}

static void
newlock(struct wl_listener *l, void *data)
{
	struct wlr_session_lock_v1 *lock = data;
	Monitor *m;

	if (curlock) {
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	curlock = lock;
	locked = 1;
	lockpending = 1;
	wl_list_for_each(m, &mons, link) {
		m->lockwait = 1;
		if (m->output->enabled) /* a relock may damage nothing */
			wlr_output_schedule_frame(m->output);
	}
	redraw();
	resizing = NULL; /* no drag carries on unseen */
	cycling = 0;
	wlr_scene_node_set_enabled(&lockbg->node, true);
	wlr_seat_pointer_end_grab(seat);
	wlr_seat_pointer_clear_focus(seat);
	wlr_cursor_unset_image(cursor);
	refocus();
	LISTEN(&lock->events.new_surface, &lock_newsurf, newlocksurface);
	LISTEN(&lock->events.unlock, &lock_unlock, unlocknotify);
	LISTEN(&lock->events.destroy, &lock_destroy, endlock);
	checklocked();
}

/* window switcher: thumbnails of the windows cyclemode picks, most recent first */
static int
cyclable(Client *c)
{
	return c->mon && (cyclemode == 3 || (cyclemode == 2
		? c->xdg->app_id && !strcmp(c->xdg->app_id, cycleid)
		: c->mon == selmon && c->ws == selmon->ws));
}

static Client *
candidate(int i)
{
	Client *c;
	wl_list_for_each(c, &fstack, flink)
		if (cyclable(c) && i-- == 0)
			return c;
	return NULL;
}

static int
ncandidates(void)
{
	Client *c;
	int n = 0;

	wl_list_for_each(c, &fstack, flink)
		n += cyclable(c);
	return n;
}

static void
switcherrect(uint32_t col, int x, int y, int w, int h)
{
	float f[4];
	rgba(col, f);
	wlr_scene_node_set_position(&wlr_scene_rect_create(switcher, w, h, f)->node, x, y);
}

struct thumb { int x, y; double k; struct wlr_box g; };

/* one surface of a window, e.g. firefox draws into a subsurface, clipped to its
 * geometry as the scene clips one, through its viewport and transform */
static void
thumbsurface(struct wlr_surface *s, int sx, int sy, void *data)
{
	struct thumb *t = data;
	struct wlr_scene_buffer *sb;
	struct wlr_surface_state *st = &s->current;
	struct wlr_fbox src;
	struct wlr_box b;
	int bw = st->buffer_width, bh = st->buffer_height;

	if (!s->buffer || !wlr_box_intersection(&b, &t->g, &(struct wlr_box){ sx, sy, st->width, st->height }))
		return;
	wlr_surface_get_buffer_source_box(s, &src);
	wlr_fbox_transform(&src, &src, st->transform, bw, bh);
	wlr_output_transform_coords(st->transform, &bw, &bh);
	src.x += (b.x - sx) * src.width / st->width;
	src.y += (b.y - sy) * src.height / st->height;
	src.width *= (double)b.width / st->width;
	src.height *= (double)b.height / st->height;
	wlr_fbox_transform(&src, &src, wlr_output_transform_invert(st->transform), bw, bh);
	sb = wlr_scene_buffer_create(switcher, &s->buffer->base);
	wlr_scene_buffer_set_source_box(sb, &src);
	wlr_scene_buffer_set_transform(sb, st->transform);
	wlr_scene_buffer_set_dest_size(sb, MAX(1, (int)(b.width * t->k)), MAX(1, (int)(b.height * t->k)));
	wlr_scene_node_set_position(&sb->node, t->x + (int)((b.x - t->g.x) * t->k), t->y + (int)((b.y - t->g.y) * t->k));
}

/* a snapshot of c's window, without its shadows, fitted into w x h at x, y */
static void
thumbnail(Client *c, int x, int y, int w, int h)
{
	struct wlr_box *g = &c->xdg->base->geometry;
	double k;

	if (g->width <= 0 || g->height <= 0)
		return;
	k = MIN((double)w / g->width, (double)h / g->height);
	wlr_surface_for_each_surface(c->xdg->base->surface, thumbsurface, &(struct thumb){
		x + (w - (int)(g->width * k)) / 2, y + (h - (int)(g->height * k)) / 2, k, *g });
}

/* the switcher, or else a taskbar's preview */
static void
drawswitcher(void)
{
	Monitor *m = cycling ? selmon : previewc ? monat(previewr.x, previewr.y) : NULL;
	int n = 0, cols = 0, rows = 0, first = 0, tw, th, w, h, x0, y0, x, y, i, pad = switcherpad;
	struct wlr_box *g;
	Client *c;

	if (!m && wl_list_empty(&switcher->children))
		return;
	wlr_scene_node_destroy(&switcher->node);
	switcher = wlr_scene_tree_create(layers[LyrSwitcher]);
	if (!m || (cycling && !(n = ncandidates())))
		return;
	tw = MIN(thumbwidth, m->w.width - 4 * pad);
	if (!cycling) { /* beside the icon, as tall as the window's shape makes it */
		g = &previewc->xdg->base->geometry;
		th = MIN(tw * g->height / MAX(1, g->width), m->w.height - 4 * pad);
		w = tw + 2 * pad;
		h = th + 2 * pad;
		x0 = previewr.x + previewr.width + w + 2 * borderpx <= m->m.x + m->m.width
			? previewr.x + previewr.width + borderpx /* else left, on screen */
			: MAX(previewr.x - w - borderpx, m->m.x + borderpx);
		y0 = MAX(m->w.y + borderpx, MIN(previewr.y + (previewr.height - h) / 2,
			m->w.y + m->w.height - h - borderpx));
	} else {
		th = tw * m->m.height / MAX(1, m->m.width);
		cols = MAX(1, MIN(n, (m->w.width - 3 * pad) / (tw + pad)));
		rows = MAX(1, MIN((n + cols - 1) / cols, (m->w.height - 3 * pad) / (th + pad)));
		first = cycleidx / cols < rows ? 0 : (cycleidx / cols - rows + 1) * cols;
		w = MIN(n, cols) * (tw + pad) + pad;
		h = rows * (th + pad) + pad;
		x0 = m->w.x + (m->w.width - w) / 2;
		y0 = m->w.y + (m->w.height - h) / 2;
	}
	switcherrect(selbg, x0 - borderpx, y0 - borderpx, w + 2 * borderpx, h + 2 * borderpx);
	switcherrect(switcherbg, x0, y0, w, h);
	if (!cycling)
		thumbnail(previewc, x0 + pad, y0 + pad, tw, th);
	for (i = first; i < first + cols * rows && (c = candidate(i)); i++) {
		x = x0 + pad + (i - first) % cols * (tw + pad);
		y = y0 + pad + (i - first) / cols * (th + pad);
		if (i == cycleidx)
			switcherrect(selbg, x - pad / 2, y - pad / 2, tw + pad, th + pad);
		thumbnail(c, x, y, tw, th);
	}
}

static void
cycleend(void)
{
	Client *c = candidate(cycleidx);

	cycling = 0;
	/* leave+enter so the app forgets the modifier press it saw */
	wlr_seat_keyboard_notify_clear_focus(seat);
	focus(c ? c : selclient());
}

static void
sendto(Client *c, int ws, int follow)
{
	if (!c || ws == c->ws || ws < 0 || ws >= NWS)
		return;
	if (selmon->cur[c->ws] == c)
		selmon->cur[c->ws] = neighbour(c);
	c->ws = ws;
	selmon->cur[ws] = c;
	if (follow)
		view(&(Arg){ .i = ws });
	else
		focus(selmon->cur[selmon->ws]);
}

/* taskbars activate workspaces */
static void
wscommit(struct wl_listener *l, void *data)
{
	struct wlr_ext_workspace_v1_commit_event *ev = data;
	struct wlr_ext_workspace_v1_request *r;
	Monitor *m;
	int i;

	wl_list_for_each(r, ev->requests, link) {
		if (r->type != WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE || !r->activate.workspace || locked)
			continue;
		m = r->activate.workspace->data;
		i = *(uint32_t *)r->activate.workspace->coordinates.data;
		if (i != m->ws) {
			selmon = m;
			view(&(Arg){ .i = i });
		}
	}
}

/* commands */
static void
cycle(const Arg *arg)
{
	Client *c = selclient();
	int n;

	if (!cycling) { /* the size of arg->i picks the windows */
		cyclemode = abs(arg->i);
		snprintf(cycleid, sizeof(cycleid), "%s", c && c->xdg->app_id ? c->xdg->app_id : "");
		cycleidx = 0;
		cyclemods = keymods & ~WLR_MODIFIER_SHIFT; /* released = commit */
	}
	if (!(n = ncandidates()))
		return;
	cycling = 1;
	cycleidx = ((cycleidx + (arg->i > 0 ? 1 : -1)) % n + n) % n;
	if (cyclemods)
		redraw();
	else
		cycleend();
}

/* .i 1 turns the displays on, 0 off */
static void
displays(const Arg *arg)
{
	struct wlr_output_state st;
	Monitor *m;

	wlr_output_state_init(&st);
	wlr_output_state_set_enabled(&st, arg->i);
	wl_list_for_each(m, &mons, link)
		wlr_output_commit_state(m->output, &st);
	wlr_output_state_finish(&st);
	asleep = !arg->i;
	checklocked();
	redraw();
}

static void
active(void)
{
	static time_t last;
	time_t now = time(NULL);

	if (now != last) { /* at most once a second: each call rearms the idle timers */
		last = now;
		wlr_idle_notifier_v1_notify_activity(idle, seat);
	}
}

/* returns 1 if the displays were off: the waking input does nothing else */
static int
wake(void)
{
	active();
	if (!asleep)
		return 0;
	displays(&(Arg){ .i = 1 });
	return 1;
}

/* the window or layer surface below a surface's popups and subsurfaces */
static struct wlr_surface *
mainsurface(struct wlr_surface *s)
{
	struct wlr_xdg_popup *p;

	s = wlr_surface_get_root_surface(s);
	while ((p = wlr_xdg_popup_try_from_wlr_surface(s)) && p->parent)
		s = wlr_surface_get_root_surface(p->parent);
	return s;
}

/* idle timers stop for an inhibitor on a bar or the like (caffeine), locked or not,
 * or on a window while it can be seen */
static void
checkidle(void)
{
	struct wlr_idle_inhibitor_v1 *in;
	Client *c;
	int on = 0;

	wl_list_for_each(in, &inhibitmgr->inhibitors, link) {
		c = clientfromsurface(mainsurface(in->surface));
		on |= !c || (!locked && !asleep && root(c)->mon && visible(c));
	}
	wlr_idle_notifier_v1_set_inhibited(idle, on);
}

static void
inhibitordestroy(struct wl_listener *l, void *data)
{
	wl_list_remove(&l->link);
	free(l);
	redraw(); /* the inhibitor is unlisted by then */
}

static void
createinhibitor(struct wl_listener *l, void *data)
{
	struct wlr_idle_inhibitor_v1 *in = data;
	struct wl_listener *dl = ecalloc(1, sizeof(*dl));
	LISTEN(&in->events.destroy, dl, inhibitordestroy);
	redraw();
}

static void
focusorspawn(const Arg *arg)
{
	const char *const *cmd = arg->v;
	Client *c, *sel = selclient(), *first = NULL;
	int after = 0;

	wl_list_for_each(c, &clients, link) { /* the next after the focused one, else the first */
		if (!c->mon || !c->xdg->app_id || strcmp(c->xdg->app_id, cmd[0]))
			continue;
		if (!first || after)
			first = c;
		if (after)
			break;
		after = c == sel;
	}
	if (first)
		focus(first);
	else
		launch(&(Arg){ .v = cmd + 1 });
}

static void
focusstep(const Arg *arg)
{
	Client *c = selclient(), *n;

	if (c && (n = adjacent(c, arg->i) ? adjacent(c, arg->i) : farthest(c, -arg->i)) != c) /* else wrap */
		focus(n);
}

static void
killclient(const Arg *arg)
{
	Client *c = selclient();
	if (c)
		wlr_xdg_toplevel_send_close(top(c)->xdg);
}

/* MENUCOLS and MENULINES tell a menu how much fits on the screen */
static void
menu(const Arg *arg)
{
	char v[16];

	if (!selmon)
		return;
	snprintf(v, sizeof(v), "%d", MAX(1, selmon->w.width / menucell[0] - 4));
	setenv("MENUCOLS", v, 1);
	snprintf(v, sizeof(v), "%d", MAX(1, selmon->w.height / menucell[1] - 3));
	setenv("MENULINES", v, 1);
	spawn(arg); /* the menu scopes what it starts */
	unsetenv("MENUCOLS");
	unsetenv("MENULINES");
}

/* the window at place p, from 1, on m's workspace */
static Client *
atplace(Monitor *m, int p)
{
	Client *c;
	wl_list_for_each(c, &clients, link)
		if (c->mon == m && c->ws == m->ws && !--p)
			return c;
	return NULL;
}

/* c takes n's place, the windows between shifting over */
static void
moveto(Client *c, Client *n, int later)
{
	struct wl_list *from = later ? c->link.next : &c->link; /* the first to move */
	wl_list_remove(&c->link);
	wl_list_insert(later ? &n->link : n->link.prev, &c->link);
	if (c == c->mon->cur[c->ws]) { /* a split shows it beside the one it passed, the pointer following */
		c->mon->after[c->ws] = !later;
		warped = NULL;
	}
	ftlreannounce(from);
	arrange(c->mon);
}

static void
movestep(const Arg *arg)
{
	Client *c = selclient(), *n;
	int d = arg->i;

	if (c && ((n = adjacent(c, d)) || (n = farthest(c, d = -d)) != c)) /* else wrap to the far end */
		moveto(c, n, d > 0);
}

/* only a quit exits 0: a login shell can then hand itself back only to the user who quit */
static void
quit(const Arg *arg)
{
	if (locked)
		return;
	quitting = 1;
	wl_display_terminate(dpy);
}

static void
spawn(const Arg *arg)
{
	char *const *argv = (char *const *)arg->v;
	sigset_t set;
	int fd;

	if (fork() == 0) {
		setsid();
		/* on a console the output is invisible, then garbles it on exit */
		if (isatty(STDERR_FILENO) && (fd = open("/dev/null", O_RDWR)) >= 0) {
			dup2(fd, STDIN_FILENO);
			dup2(fd, STDOUT_FILENO);
			dup2(fd, STDERR_FILENO);
			if (fd > STDERR_FILENO)
				close(fd);
		}
		signal(SIGCHLD, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		sigemptyset(&set); /* the event loop's signalfd blocked these */
		sigprocmask(SIG_SETMASK, &set, NULL);
		execvp(argv[0], argv);
		fprintf(stderr, "moonchild: execvp %s failed\n", argv[0]);
		_exit(127);
	}
}

/* an app gets a scope of its own in the user manager's app.slice, as on
 * other desktops, so systemd-oomd can kill the app eating memory and never
 * the session. without a user manager it's spawned as is */
static void
launch(const Arg *arg)
{
	const char *const *cmd = arg->v;
	const char *argv[64] = { "systemd-run", "--user", "--scope", "--slice=app.slice",
		"--collect", "--quiet", "--" };
	char path[PATH_MAX];
	size_t n = 7;

	snprintf(path, sizeof(path), "%s/systemd/private", getenv("XDG_RUNTIME_DIR")); /* main checked it */
	if (access(path, F_OK)) {
		spawn(arg);
		return;
	}
	while (*cmd && n < LENGTH(argv) - 1)
		argv[n++] = *cmd++;
	argv[n] = NULL;
	spawn(&(Arg){ .v = argv });
}

/* a line written to $MOONCHILD, as moonchild(1) describes */
static void
ctl(char *s)
{
	static const char *cmds[] = { "off", "quit", "follow", "send", "beside", "below",
		"earlier", "later", "move" };
	Client *c, *n;
	Monitor *m;
	char w[16];
	int i, a = 0, b = 0;

	if (sscanf(s, "%15s %d %d", w, &a, &b) < 1)
		return;
	for (i = 0; i < (int)LENGTH(cmds) && strcmp(w, cmds[i]); i++)
		;
	if (i < 2)
		(i ? quit : displays)(&(Arg){ 0 });
	if (i < 2 || i == (int)LENGTH(cmds) || locked)
		return;
	if ((m = monat(cursor->x, cursor->y)) && m != selmon) /* whose bar was clicked */
		focus((selmon = m)->cur[m->ws]);
	if (i < 4)
		sendto(b && selmon ? atplace(selmon, b) : selclient(), a - 1, i == 2);
	else if (i < 8)
		(i < 6 ? togglesplit : movestep)(&(Arg){ .i = i < 6 ? i - 3 : i == 6 ? -1 : +1 });
	else if (selmon && (c = atplace(selmon, a)) && (n = atplace(selmon, b)) && c != n)
		moveto(c, n, a < b);
}

/* each line arrives whole: echo writes it at once */
static int
onctl(int fd, uint32_t mask, void *data)
{
	char buf[PIPE_BUF + 1], *l, *p;
	ssize_t r;

	while ((r = read(fd, buf, PIPE_BUF)) > 0)
		for (buf[r] = '\0', l = strtok_r(buf, "\n", &p); l; l = strtok_r(NULL, "\n", &p))
			ctl(l);
	return 0;
}

/* SIGINT, SIGTERM and SIGHUP quit with an error */
static int
onsignal(int sig, void *data)
{
	wl_display_terminate(dpy);
	return 0;
}

static void
tag(const Arg *arg)
{
	sendto(selclient(), arg->i, 1);
}

static void
tagstep(const Arg *arg)
{
	if (selmon)
		sendto(selclient(), (selmon->ws + arg->i + NWS) % NWS, 1);
}

static void
togglefullscreen(const Arg *arg)
{
	Client *c = selclient();
	if (c)
		setfullscreen(c, !c->xdg->scheduled.fullscreen);
}

static void
togglesplit(const Arg *arg)
{
	if (!selmon)
		return;
	selmon->split[selmon->ws] = selmon->split[selmon->ws] == arg->i ? 0 : arg->i;
	arrange(selmon);
}

static void
setratio(Monitor *m, int r)
{
	if (m->ratio[m->ws] == (r = MIN(400, MAX(-400, r))))
		return;
	m->ratio[m->ws] = r;
	arrange(m);
}

static void
resizesplit(const Arg *arg)
{
	if (selmon && selmon->split[selmon->ws])
		setratio(selmon, selmon->ratio[selmon->ws] + arg->i);
}

static void
view(const Arg *arg)
{
	int ws = arg->i;
	if (!selmon || ws < 0 || ws >= NWS)
		return;
	if (ws == selmon->ws)
		ws = selmon->prevws;
	selmon->prevws = selmon->ws;
	selmon->ws = ws;
	focus(selmon->cur[ws]);
}

static void
wsstep(const Arg *arg)
{
	if (selmon) /* 0 is the previous workspace */
		view(&(Arg){ .i = (selmon->ws + arg->i + NWS) % NWS });
}

/* input */
static uint32_t
modmask(xkb_keysym_t sym)
{
	switch (sym) {
	case XKB_KEY_Alt_L: case XKB_KEY_Alt_R: case XKB_KEY_Meta_L: case XKB_KEY_Meta_R:
		return WLR_MODIFIER_ALT;
	case XKB_KEY_Super_L: case XKB_KEY_Super_R:
		return WLR_MODIFIER_LOGO;
	case XKB_KEY_Control_L: case XKB_KEY_Control_R:
		return WLR_MODIFIER_CTRL;
	default:
		return 0;
	}
}

static int
keyrepeat(void *data)
{
	if (held && repeat_rate > 0 && (!locked || held->mod & LOCKED)) {
		wl_event_source_timer_update(repeatsrc, 1000 / repeat_rate);
		held->func(&held->arg);
	}
	return 0;
}

static void
keypress(struct wl_listener *l, void *data)
{
	Keyboard *k = wl_container_of(l, k, key);
	struct wlr_keyboard_key_event *ev = data;
	xkb_keycode_t code = ev->keycode + 8;
	int pressed = ev->state == WL_KEYBOARD_KEY_STATE_PRESSED;
	const xkb_keysym_t *syms;
	int n, i, handled;
	size_t j;

	held = NULL; /* its timer, if set, then does nothing */
	keymods = CLEANMASK(wlr_keyboard_get_modifiers(k->kb));
	if (pressed ? wake() : (active(), 0)) /* the waking key is not typed */
		return;
	n = xkb_state_key_get_syms(k->kb->xkb_state, code, &syms);
	for (i = 0; pressed && i < n; i++) {
		if (session && syms[i] >= XKB_KEY_XF86Switch_VT_1 && syms[i] <= XKB_KEY_XF86Switch_VT_12) {
			wlr_session_change_vt(session, syms[i] - XKB_KEY_XF86Switch_VT_1 + 1);
			return;
		}
		if (syms[i] == XKB_KEY_Terminate_Server && !locked) {
			quit(NULL);
			return;
		}
	}
	/* bindings match the unshifted keysym, so MOD|SHIFT+1 is XKB_KEY_1 */
	n = xkb_keymap_key_get_syms_by_level(k->kb->keymap, code,
		xkb_state_key_get_layout(k->kb->xkb_state, code), 0, &syms);

	/* cycling: only cycle runs, presses are swallowed; locked: only LOCKED bindings */
	handled = cycling && pressed;
	for (i = 0; i < n; i++) {
		if (cycling && !pressed && (modmask(syms[i]) & cyclemods)) {
			cycleend(); /* swallowed: the app never sees a lone modifier */
			return;
		}
		for (j = 0; pressed && j < LENGTH(keys); j++)
			if (syms[i] == keys[j].keysym && keymods == (keys[j].mod & ~(LOCKED | REPEAT))
					&& (cycling ? keys[j].func == cycle : !locked || keys[j].mod & LOCKED)) {
				keys[j].func(&keys[j].arg);
				handled = 1;
				if (keys[j].mod & REPEAT) {
					held = &keys[j];
					wl_event_source_timer_update(repeatsrc, repeat_delay);
				}
			}
	}
	if (!handled) {
		wlr_seat_set_keyboard(seat, k->kb);
		wlr_seat_keyboard_notify_key(seat, ev->time_msec, ev->keycode, ev->state);
	}
}

static void
keymodifiers(struct wl_listener *l, void *data)
{
	Keyboard *k = wl_container_of(l, k, modifiers);
	uint32_t mods = CLEANMASK(wlr_keyboard_get_modifiers(k->kb));
	if (cycling && (mods & cyclemods) != cyclemods)
		cycleend(); /* fallback if the release wasn't a known modifier key */
	wlr_seat_set_keyboard(seat, k->kb);
	wlr_seat_keyboard_notify_modifiers(seat, &k->kb->modifiers);
}

static void
setcaps(void)
{
	wlr_seat_set_capabilities(seat, WL_SEAT_CAPABILITY_POINTER
		| (nkeyboards ? WL_SEAT_CAPABILITY_KEYBOARD : 0));
}

static void
keyboarddestroy(struct wl_listener *l, void *data)
{
	Keyboard *k = wl_container_of(l, k, destroy);
	wl_list_remove(&k->modifiers.link);
	wl_list_remove(&k->key.link);
	wl_list_remove(&k->destroy.link);
	nkeyboards--;
	free(k);
	setcaps();
}

static void
createkeyboard(struct wlr_input_device *dev)
{
	struct wlr_keyboard *kb = wlr_keyboard_from_input_device(dev);
	Keyboard *k = ecalloc(1, sizeof(*k));

	k->kb = kb;
	wlr_keyboard_set_keymap(kb, keymap);
	wlr_keyboard_set_repeat_info(kb, repeat_rate, repeat_delay);
	LISTEN(&kb->events.modifiers, &k->modifiers, keymodifiers);
	LISTEN(&kb->events.key, &k->key, keypress);
	LISTEN(&dev->events.destroy, &k->destroy, keyboarddestroy);
	wlr_seat_set_keyboard(seat, kb);
	nkeyboards++;
}

static void
createpointer(struct wlr_input_device *dev)
{
	struct libinput_device *d;

	/* only touchpads can tap: mice and trackpoints keep libinput's defaults */
	if (wlr_input_device_is_libinput(dev) && (d = wlr_libinput_get_device_handle(dev))
			&& libinput_device_config_tap_get_finger_count(d)) {
		libinput_device_config_tap_set_enabled(d, tap_to_click);
		libinput_device_config_dwt_set_enabled(d, disable_while_typing);
		libinput_device_config_scroll_set_natural_scroll_enabled(d, natural_scrolling);
		libinput_device_config_accel_set_speed(d, accel_speed);
	}
	wlr_cursor_attach_input_device(cursor, dev);
}

static void
inputdevice(struct wl_listener *l, void *data)
{
	struct wlr_input_device *dev = data;

	if (dev->type == WLR_INPUT_DEVICE_KEYBOARD)
		createkeyboard(dev);
	else if (dev->type == WLR_INPUT_DEVICE_POINTER)
		createpointer(dev);
	setcaps();
}

static struct wlr_surface *
surfaceat(double x, double y, double *sx, double *sy)
{
	struct wlr_scene_node *node = wlr_scene_node_at(&scene->tree.node, x, y, sx, sy);
	struct wlr_scene_surface *ss;

	if (node && node->type == WLR_SCENE_NODE_BUFFER
			&& (ss = wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node))))
		return ss->surface;
	return NULL;
}

static void
clickfocus(struct wlr_surface *s)
{
	struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(s);
	Client *c = clientfromsurface(s);

	if (focuslayer && exclusive(focuslayer))
		return;
	if (ls && ls->data && ondemand(ls->data)) {
		focuslayer = ls->data;
		refocus();
	} else if (c && root(c)->mon && (root(c) != selclient() || focuslayer)) {
		focus(c);
	}
}

static void
motionnotify(uint32_t time)
{
	struct wlr_surface *surface;
	double sx, sy;
	int moved = time != 0; /* not a re-check after a layout change */
	Client *c;

	if (!time) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		time = now.tv_sec * 1000 + now.tv_nsec / 1000000;
	}
	if (previewc && !wlr_box_contains_point(&previewr, cursor->x, cursor->y)) {
		previewc = NULL;
		redraw();
	}
	if (seat->drag)
		wlr_scene_node_set_position(&layers[LyrDrag]->node, (int)cursor->x, (int)cursor->y);
	if (resizing && moved)
		setratio(resizing, (resizing->split[resizing->ws] == 2
			? (cursor->y - resizing->w.y) / resizing->w.height
			: (cursor->x - resizing->w.x) / resizing->w.width) * 1000 - 500);
	if (resizing) /* the drag owns the pointer and its cursor */
		return;
	if (seat->pointer_state.button_count && seat->pointer_state.focused_surface && !seat->drag) {
		/* over it still, its origin afresh: it may have moved since the press */
		if (surfaceat(cursor->x, cursor->y, &sx, &sy) == seat->pointer_state.focused_surface)
			grabx = cursor->x - sx, graby = cursor->y - sy;
		wlr_seat_pointer_notify_motion(seat, time, cursor->x - grabx, cursor->y - graby);
		return; /* a press and its release go to the same surface */
	}
	if (!(surface = surfaceat(cursor->x, cursor->y, &sx, &sy))) {
		if (!locked)
			wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
		wlr_seat_pointer_notify_clear_focus(seat);
		return;
	}
	grabx = cursor->x - sx;
	graby = cursor->y - sy;
	wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
	wlr_seat_pointer_notify_motion(seat, time, sx, sy);
	/* a split's halves follow the pointer, unless switching or in a menu */
	if (moved && !focuslayer && !cycling
			&& seat->keyboard_state.grab == seat->keyboard_state.default_grab
			&& (c = clientfromsurface(wlr_surface_get_root_surface(surface)))
			&& (c = root(c))->mon && c != selclient() && half(c))
		focus(c);
}

static void
motionrelative(struct wl_listener *l, void *data)
{
	struct wlr_pointer_motion_event *ev = data;
	double x = cursor->x + ev->delta_x, y = cursor->y + ev->delta_y;
	struct wlr_box b;
	Monitor *m;
	Client *c;
	int h, d, ws;

	wake();
	wlr_cursor_move(cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
	/* pushing on past an edge steps through apps (sideways) or workspaces; a pause forgets it */
	if (ev->time_msec - edgetime > 250)
		edgex = edgey = 0;
	edgetime = ev->time_msec;
	edgex = x != cursor->x ? edgex + x - cursor->x : 0;
	edgey = y != cursor->y ? edgey + y - cursor->y : 0;
	if (MAX(fabs(edgex), fabs(edgey)) >= edgeresist && !locked && !resizing
			&& !cycling && !seat->pointer_state.button_count
			&& (m = monat(cursor->x, cursor->y))) {
		if (m != selmon) /* act on the monitor pushed against */
			focus((selmon = m)->cur[m->ws]);
		h = fabs(edgex) > fabs(edgey);
		d = (h ? edgex : edgey) > 0 ? +1 : -1;
		c = selclient();
		ws = selmon->ws;
		(h ? focusstep : wsstep)(&(Arg){ .i = d });
		edgex = edgey = 0;
		/* come in from the opposite edge of what is now focused, if anything changed */
		if (c != selclient() || ws != selmon->ws) {
			b = (c = selclient()) ? clientbox(c) : selmon->w;
			wlr_cursor_warp_closest(cursor, NULL,
				h ? (d > 0 ? b.x : b.x + b.width - 1) : cursor->x,
				h ? cursor->y : (d > 0 ? b.y : b.y + b.height - 1));
		}
	}
	motionnotify(ev->time_msec);
}

static void
motionabsolute(struct wl_listener *l, void *data)
{
	struct wlr_pointer_motion_absolute_event *ev = data;
	wake();
	wlr_cursor_warp_absolute(cursor, &ev->pointer->base, ev->x, ev->y);
	motionnotify(ev->time_msec);
}

/* the monitor whose split divider is under the cursor, with nothing drawn over it */
static Monitor *
ondivider(void)
{
	Monitor *m = monat(cursor->x, cursor->y);
	struct wlr_scene_node *n;

	if (!m || !m->cur[m->ws] || !half(m->cur[m->ws])
			|| abs((m->split[m->ws] == 2 ? halfbox(m, m->ws, 2).y - (int)cursor->y
			: halfbox(m, m->ws, 2).x - (int)cursor->x) - borderpx) > 2 * borderpx)
		return NULL;
	/* only a wallpaper may show through the gap */
	if ((n = wlr_scene_node_at(&scene->tree.node, cursor->x, cursor->y, NULL, NULL)) && n != &border->node) {
		while (n->parent != &scene->tree)
			n = &n->parent->node;
		if (n != &layers[LyrBg]->node && n != &layers[LyrBottom]->node)
			return NULL;
	}
	return m;
}

static void
buttonpress(struct wl_listener *l, void *data)
{
	struct wlr_pointer_button_event *ev = data;
	uint32_t bit = 1u << (ev->button & 31);
	int woke = wake();
	struct wlr_surface *s;

	if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (swallowed & bit) {
			swallowed &= ~bit;
			if (resizing) { /* re-enter, so the surface below sets its cursor again */
				arrange(resizing); /* the hidden halves too */
				resizing = NULL;
				wlr_seat_pointer_notify_clear_focus(seat);
				motionnotify(0);
			}
			return;
		}
	} else if (woke) {
		swallowed |= bit;
		return;
	} else if (focuslayer && exclusive(focuslayer) && (!(s = surfaceat(cursor->x, cursor->y, NULL, NULL))
			|| mainsurface(s) != focuslayer->ls->surface)) {
		swallowed |= bit; /* a click outside a menu closes it and does nothing else */
		wlr_layer_surface_v1_destroy(focuslayer->ls);
		return;
	} else if ((resizing = ondivider())) {
		swallowed |= bit;
		wlr_cursor_set_xcursor(cursor, cursor_mgr,
			resizing->split[resizing->ws] == 2 ? "row-resize" : "col-resize");
		return;
	} else if ((s = surfaceat(cursor->x, cursor->y, NULL, NULL))) {
		clickfocus(wlr_surface_get_root_surface(s));
	}
	wlr_seat_pointer_notify_button(seat, ev->time_msec, ev->button, ev->state);
}

static void
axisnotify(struct wl_listener *l, void *data)
{
	struct wlr_pointer_axis_event *ev = data;

	if (wake())
		return;
	wlr_seat_pointer_notify_axis(seat, ev->time_msec, ev->orientation, ev->delta,
		ev->delta_discrete, ev->source, ev->relative_direction);
}

static void
cursorframe(struct wl_listener *l, void *data)
{
	wlr_seat_pointer_notify_frame(seat);
}

static void
swipebegin(struct wl_listener *l, void *data)
{
	struct wlr_pointer_swipe_begin_event *ev = data;
	swipedx = swipedy = 0;
	if ((swiping = wake() ? 2 : ev->fingers == swipefingers))
		return;
	wlr_pointer_gestures_v1_send_swipe_begin(gestures, seat, ev->time_msec, ev->fingers);
}

static void
swipeupdate(struct wl_listener *l, void *data)
{
	struct wlr_pointer_swipe_update_event *ev = data;
	double d;
	int h;

	if (!swiping) {
		wlr_pointer_gestures_v1_send_swipe_update(gestures, seat, ev->time_msec, ev->dx, ev->dy);
		return;
	}
	if (locked || swiping == 2)
		return;
	swipedx += ev->dx;
	swipedy += ev->dy;
	h = fabs(swipedx) > fabs(swipedy);
	if (fabs(d = h ? swipedx : swipedy) < swipethresh[h] || fabs(swipedx) == fabs(swipedy))
		return;
	(h ? focusstep : wsstep)(&(Arg){ .i = (d < 0) == !!swipenatural ? +1 : -1 });
	swipedx = swipedy = 0;
}

static void
swipeend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_swipe_end_event *ev = data;
	if (!swiping)
		wlr_pointer_gestures_v1_send_swipe_end(gestures, seat, ev->time_msec, ev->cancelled);
	swiping = 0;
}

static void
pinchbegin(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_begin_event *ev = data;
	if ((swiping = wake()))
		return;
	wlr_pointer_gestures_v1_send_pinch_begin(gestures, seat, ev->time_msec, ev->fingers);
}

static void
pinchupdate(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_update_event *ev = data;
	if (swiping)
		return;
	wlr_pointer_gestures_v1_send_pinch_update(gestures, seat, ev->time_msec,
		ev->dx, ev->dy, ev->scale, ev->rotation);
}

static void
pinchend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_end_event *ev = data;
	if (!swiping)
		wlr_pointer_gestures_v1_send_pinch_end(gestures, seat, ev->time_msec, ev->cancelled);
	swiping = 0;
}

static void
holdbegin(struct wl_listener *l, void *data)
{
	struct wlr_pointer_hold_begin_event *ev = data;
	if ((swiping = wake()))
		return;
	wlr_pointer_gestures_v1_send_hold_begin(gestures, seat, ev->time_msec, ev->fingers);
}

static void
holdend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_hold_end_event *ev = data;
	if (!swiping)
		wlr_pointer_gestures_v1_send_hold_end(gestures, seat, ev->time_msec, ev->cancelled);
	swiping = 0;
}

static void
setcursor(struct wl_listener *l, void *data)
{
	struct wlr_seat_pointer_request_set_cursor_event *ev = data;
	if (!locked && ev->seat_client == seat->pointer_state.focused_client)
		wlr_cursor_set_surface(cursor, ev->surface, ev->hotspot_x, ev->hotspot_y);
}

static void
setcursorshape(struct wl_listener *l, void *data)
{
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *ev = data;
	if (!locked && ev->seat_client == seat->pointer_state.focused_client)
		wlr_cursor_set_xcursor(cursor, cursor_mgr, wlr_cursor_shape_v1_name(ev->shape));
}

static void
requestdrag(struct wl_listener *l, void *data)
{
	struct wlr_seat_request_start_drag_event *ev = data;
	if (wlr_seat_validate_pointer_grab_serial(seat, ev->origin, ev->serial))
		wlr_seat_start_pointer_drag(seat, ev->drag, ev->serial);
	else
		wlr_data_source_destroy(ev->drag->source);
}

static void
startdrag(struct wl_listener *l, void *data)
{
	struct wlr_drag *drag = data;
	wlr_scene_node_set_position(&layers[LyrDrag]->node, (int)cursor->x, (int)cursor->y);
	if (drag->icon)
		wlr_scene_drag_icon_create(layers[LyrDrag], drag->icon);
}

static void
setselection(struct wl_listener *l, void *data)
{
	struct wlr_seat_request_set_selection_event *ev = data;
	wlr_seat_set_selection(seat, ev->source, ev->serial);
}

static void
setprimary(struct wl_listener *l, void *data)
{
	struct wlr_seat_request_set_primary_selection_event *ev = data;
	wlr_seat_set_primary_selection(seat, ev->source, ev->serial);
}

/* outputs */
static float
monscale(struct wlr_output *o)
{
	struct wlr_output_mode *mode = wlr_output_preferred_mode(o);
	double dpi;
	size_t i;

	for (i = 0; i < LENGTH(monrules); i++)
		if (!monrules[i].name || !strcmp(monrules[i].name, o->name)) {
			if (monrules[i].scale > 0)
				return monrules[i].scale;
			break;
		}
	/* some TVs and projectors give an aspect ratio, not a size */
	if (!mode || o->phys_width <= 0 || ((o->phys_width == 16 || o->phys_width == 160
			|| o->phys_width == 1600) && (o->phys_height * 16 == o->phys_width * 9
			|| o->phys_height * 16 == o->phys_width * 10)))
		return 1;
	/* 120dpi per unit of scale, rounded to a quarter: 220dpi laptop -> 1.75 */
	dpi = mode->width / (o->phys_width / 25.4);
	return MIN(3, MAX(1, round(dpi / 120 * 4) / 4));
}

static void
updatemons(struct wl_listener *l, void *data)
{
	struct wlr_box all, old;
	Monitor *m;

	wlr_output_layout_get_box(output_layout, NULL, &all);
	wlr_scene_node_set_position(&lockbg->node, all.x, all.y);
	wlr_scene_rect_set_size(lockbg, all.width, all.height);
	wl_list_for_each(m, &mons, link) {
		old = m->m;
		wlr_output_layout_get_box(output_layout, m->output, &m->m);
		if (!wlr_box_equal(&old, &m->m))
			placelock(m);
		arrangelayers(m);
	}
}

static void
outputframe(struct wl_listener *l, void *data)
{
	Monitor *m = wl_container_of(l, m, frame);
	struct wlr_scene_output *so = wlr_scene_get_scene_output(scene, m->output);
	struct timespec now;

	if (wlr_scene_output_commit(so, NULL) && m->lockwait) {
		m->lockwait = 0;
		checklocked();
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(so, &now);
}

static void
outputrequeststate(struct wl_listener *l, void *data)
{
	Monitor *m = wl_container_of(l, m, request_state);
	const struct wlr_output_event_request_state *ev = data;
	wlr_output_commit_state(m->output, ev->state);
}

/* to adopts from's windows, from NULL meaning none; each one can show a workspace */
static void
movemon(Monitor *from, Monitor *to)
{
	Client *c;
	wl_list_for_each(c, &clients, link)
		if (c->mon == from) {
			c->mon = to;
			if (to && !to->cur[c->ws])
				to->cur[c->ws] = c;
		}
}

static void
outputdestroy(struct wl_listener *l, void *data)
{
	Monitor *m = wl_container_of(l, m, destroy), *other = NULL;
	LayerSurface *ls, *tmp;
	int i;

	wl_list_for_each_safe(ls, tmp, &layersurfs, link)
		if (ls->mon == m) {
			ls->mon = NULL;
			wlr_layer_surface_v1_destroy(ls->ls);
		}
	if (m->locksurf) {
		wl_list_remove(&m->locksurf_destroy.link);
		wlr_scene_node_destroy(&m->locktree->node);
	}
	if (resizing == m)
		resizing = NULL;
	wl_list_remove(&m->frame.link);
	wl_list_remove(&m->request_state.link);
	wl_list_remove(&m->destroy.link);
	wl_list_remove(&m->link);
	for (i = 0; i < NWS; i++)
		wlr_ext_workspace_handle_v1_destroy(m->wsh[i]);
	wlr_ext_workspace_group_handle_v1_destroy(m->wsgroup);
	if (!wl_list_empty(&mons))
		other = wl_container_of(mons.next, other, link);
	if (selmon == m)
		selmon = other;
	if (session && !session->active) { /* wlroots drops outputs for another VT, then makes them anew */
		m->output = NULL;
		m->locksurf = NULL;
		wl_list_insert(&parked, &m->link);
	} else {
		movemon(m, other);
		free(m);
	}
	arrange(other);
	focus(selclient());
	checklocked();
}

static void
createmon(struct wl_listener *l, void *data)
{
	struct wlr_output *o = data;
	struct wlr_output_mode *mode;
	struct wlr_output_state state;
	struct wlr_output_layout_output *lo;
	char id[64];
	Monitor *m;
	int i;

	if (!wlr_output_init_render(o, alloc, drw))
		return;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	if ((mode = wlr_output_preferred_mode(o)))
		wlr_output_state_set_mode(&state, mode);
	wlr_output_state_set_scale(&state, monscale(o));
	if (!wlr_output_commit_state(o, &state))
		wl_list_for_each(mode, &o->modes, link) {
			wlr_output_state_set_mode(&state, mode);
			if (wlr_output_commit_state(o, &state))
				break;
		}
	wlr_output_state_finish(&state);

	wl_list_for_each(m, &parked, link)
		if (!strcmp(m->name, o->name))
			break;
	if (&m->link == &parked) {
		m = ecalloc(1, sizeof(*m));
		snprintf(m->name, sizeof(m->name), "%s", o->name);
	} else {
		wl_list_remove(&m->link);
	}
	m->output = o;
	o->data = m;
	m->lockwait = lockpending;
	m->wsgroup = wlr_ext_workspace_group_handle_v1_create(wsmgr, 0);
	wlr_ext_workspace_group_handle_v1_output_enter(m->wsgroup, o);
	for (i = 0; i < NWS; i++) {
		snprintf(id, sizeof(id), "%s-%d", o->name, i + 1);
		m->wsh[i] = wlr_ext_workspace_handle_v1_create(wsmgr, id,
			EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE);
		m->wsh[i]->data = m;
		wlr_ext_workspace_handle_v1_set_group(m->wsh[i], m->wsgroup);
		wlr_ext_workspace_handle_v1_set_name(m->wsh[i], wsnames[i]);
		wlr_ext_workspace_handle_v1_set_coordinates(m->wsh[i], &(uint32_t){ i }, 1);
	}
	LISTEN(&o->events.frame, &m->frame, outputframe);
	LISTEN(&o->events.request_state, &m->request_state, outputrequeststate);
	LISTEN(&o->events.destroy, &m->destroy, outputdestroy);
	wl_list_insert(mons.prev, &m->link);
	if (!selmon)
		selmon = m;
	movemon(NULL, m);
	lo = wlr_output_layout_add_auto(output_layout, o);
	wlr_scene_output_layout_add_output(scene_layout, lo, wlr_scene_output_create(scene, o));
	wake(); /* lit, as are the rest */
	focus(selclient());
}

static void
sessionactive(struct wl_listener *l, void *data)
{
	Monitor *m, *tmp;

	if (!session->active) /* back: wlroots has made the outputs there are now */
		return;
	wl_list_for_each_safe(m, tmp, &parked, link) { /* gone while away */
		wl_list_remove(&m->link);
		movemon(m, selmon);
		free(m);
	}
	focus(selclient());
}

/* setup and main */
/* after a GPU reset the old renderer is dead: swap in a new one */
static void
gpureset(struct wl_listener *l, void *data)
{
	struct wlr_renderer *odrw = drw;
	struct wlr_allocator *oalloc = alloc;
	Monitor *m;

	if (!(drw = wlr_renderer_autocreate(backend))
			|| !(alloc = wlr_allocator_autocreate(backend, drw)))
		die("cannot recreate renderer");
	wl_list_remove(&gpulost.link);
	LISTEN(&drw->events.lost, &gpulost, gpureset);
	wlr_compositor_set_renderer(compositor, drw);
	wl_list_for_each(m, &mons, link)
		wlr_output_init_render(m->output, alloc, drw);
	wlr_allocator_destroy(oalloc);
	wlr_renderer_destroy(odrw);
}

static void
setup(void)
{
	struct wlr_xdg_shell *xdg_shell;
	struct xkb_context *ctx;
	float col[4];
	int i;

	if (!(dpy = wl_display_create()))
		die("cannot create display");
	loop = wl_display_get_event_loop(dpy);
	repeatsrc = wl_event_loop_add_timer(loop, keyrepeat, NULL);
	for (i = 0; i < (int)LENGTH(sigs); i++)
		if (!(srcs[i] = wl_event_loop_add_signal(loop, sigs[i], onsignal, NULL)))
			die("cannot handle signals");
	if (!(backend = wlr_backend_autocreate(loop, &session)))
		die("cannot create backend");
	if (!(drw = wlr_renderer_autocreate(backend)))
		die("cannot create renderer");
	wlr_renderer_init_wl_display(drw, dpy);
	if (!(alloc = wlr_allocator_autocreate(backend, drw)))
		die("cannot create allocator");
	LISTEN(&drw->events.lost, &gpulost, gpureset);

	scene = wlr_scene_create();
	for (i = 0; i < NLayers; i++)
		layers[i] = wlr_scene_tree_create(&scene->tree);
	switcher = wlr_scene_tree_create(layers[LyrSwitcher]);
	lockbg = wlr_scene_rect_create(layers[LyrLock], 1, 1, (float[4]){ 0, 0, 0, 1 });
	rgba(selbg | 0xff, col);
	border = wlr_scene_rect_create(layers[LyrTile], 1, 1, col);
	wlr_scene_node_set_enabled(&lockbg->node, false);
	output_layout = wlr_output_layout_create(dpy);
	scene_layout = wlr_scene_attach_output_layout(scene, output_layout);
	wl_list_init(&mons);
	wl_list_init(&parked);
	wl_list_init(&clients);
	wl_list_init(&fstack);
	wl_list_init(&dialogs);
	wl_list_init(&layersurfs);
	toplevelmgr = wlr_foreign_toplevel_manager_v1_create(dpy);
	wsmgr = wlr_ext_workspace_manager_v1_create(dpy, 1);
	LISTEN_STATIC(&wsmgr->events.commit, wscommit);
	LISTEN_STATIC(&backend->events.new_output, createmon);
	if (session) /* after the backend's own, which makes the outputs again */
		LISTEN_STATIC(&session->events.active, sessionactive);
	LISTEN_STATIC(&output_layout->events.change, updatemons);

	compositor = wlr_compositor_create(dpy, 6, drw);
	wlr_subcompositor_create(dpy);
	wlr_data_device_manager_create(dpy);
	wlr_primary_selection_v1_device_manager_create(dpy);
	wlr_data_control_manager_v1_create(dpy);
	wlr_viewporter_create(dpy);
	wlr_fractional_scale_manager_v1_create(dpy, 1);
	wlr_single_pixel_buffer_manager_v1_create(dpy);
	wlr_presentation_create(dpy, backend, 2);
	wlr_screencopy_manager_v1_create(dpy);
	wlr_xdg_output_manager_v1_create(dpy, output_layout);

	xdg_shell = wlr_xdg_shell_create(dpy, 6);
	LISTEN_STATIC(&xdg_shell->events.new_toplevel, createtoplevel);
	LISTEN_STATIC(&xdg_shell->events.new_popup, createpopup);
	/* no client-side decorations: xdg-decoration for most apps, the older
	 * KDE protocol for GTK3 (which ignores xdg-decoration) */
	wlr_server_decoration_manager_set_default_mode(
		wlr_server_decoration_manager_create(dpy),
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
	LISTEN_STATIC(&wlr_xdg_decoration_manager_v1_create(dpy)->events.new_toplevel_decoration,
		createdeco);
	LISTEN_STATIC(&wlr_layer_shell_v1_create(dpy, 4)->events.new_surface, createlayer);
	LISTEN_STATIC(&wlr_session_lock_manager_v1_create(dpy)->events.new_lock, newlock);
	LISTEN_STATIC(&wlr_xdg_activation_v1_create(dpy)->events.request_activate, activate);
	inhibitmgr = wlr_idle_inhibit_v1_create(dpy);
	LISTEN_STATIC(&inhibitmgr->events.new_inhibitor, createinhibitor);
	idle = wlr_idle_notifier_v1_create(dpy);
	wlr_scene_set_gamma_control_manager_v1(scene, wlr_gamma_control_manager_v1_create(dpy));

	cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(cursor, output_layout);
	cursor_mgr = wlr_xcursor_manager_create(getenv("XCURSOR_THEME"),
		getenv("XCURSOR_SIZE") ? atoi(getenv("XCURSOR_SIZE")) : 24);
	gestures = wlr_pointer_gestures_v1_create(dpy);
	LISTEN_STATIC(&cursor->events.motion, motionrelative);
	LISTEN_STATIC(&cursor->events.motion_absolute, motionabsolute);
	LISTEN_STATIC(&cursor->events.button, buttonpress);
	LISTEN_STATIC(&cursor->events.axis, axisnotify);
	LISTEN_STATIC(&cursor->events.frame, cursorframe);
	LISTEN_STATIC(&cursor->events.swipe_begin, swipebegin);
	LISTEN_STATIC(&cursor->events.swipe_update, swipeupdate);
	LISTEN_STATIC(&cursor->events.swipe_end, swipeend);
	LISTEN_STATIC(&cursor->events.pinch_begin, pinchbegin);
	LISTEN_STATIC(&cursor->events.pinch_update, pinchupdate);
	LISTEN_STATIC(&cursor->events.pinch_end, pinchend);
	LISTEN_STATIC(&cursor->events.hold_begin, holdbegin);
	LISTEN_STATIC(&cursor->events.hold_end, holdend);

	seat = wlr_seat_create(dpy, "seat0");
	if (!(ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS))
			|| (!(keymap = xkb_keymap_new_from_names(ctx, &xkb_rules, XKB_KEYMAP_COMPILE_NO_FLAGS))
			&& !(keymap = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS))))
		die("cannot compile keymap");
	xkb_context_unref(ctx);
	LISTEN_STATIC(&backend->events.new_input, inputdevice);
	LISTEN_STATIC(&seat->events.request_set_cursor, setcursor);
	LISTEN_STATIC(&wlr_cursor_shape_manager_v1_create(dpy, 1)->events.request_set_shape,
		setcursorshape);
	LISTEN_STATIC(&seat->events.request_set_selection, setselection);
	LISTEN_STATIC(&seat->events.request_set_primary_selection, setprimary);
	LISTEN_STATIC(&seat->events.request_start_drag, requestdrag);
	LISTEN_STATIC(&seat->events.start_drag, startdrag);
}

int
main(int argc, char *argv[])
{
	const char *sock, *startcmd = NULL;
	size_t i;
	int c;

	while ((c = getopt(argc, argv, "s:dv")) != -1) {
		if (c == 's')
			startcmd = optarg;
		else if (c == 'd')
			wlr_log_init(WLR_DEBUG, NULL);
		else if (c == 'v')
			return puts("moonchild-" VERSION), 0;
		else
			goto usage;
	}
	if (optind < argc)
		goto usage;
	if (!getenv("XDG_RUNTIME_DIR"))
		die("XDG_RUNTIME_DIR must be set");
	signal(SIGCHLD, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);

	setup();
	if (!(sock = wl_display_add_socket_auto(dpy)))
		die("cannot add wayland socket");
	if (!wlr_backend_start(backend))
		die("cannot start backend");
	setenv("WAYLAND_DISPLAY", sock, 1);
	snprintf(ctlpath, sizeof(ctlpath), "%s/moonchild-%s", getenv("XDG_RUNTIME_DIR"), sock);
	unlink(ctlpath); /* a crashed session's */
	if (mkfifo(ctlpath, 0600) < 0 || (c = open(ctlpath, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0
			|| !(srcs[LENGTH(sigs)] = wl_event_loop_add_fd(loop, c, WL_EVENT_READABLE, onctl, NULL)))
		die("cannot make $MOONCHILD");
	setenv("MOONCHILD", ctlpath, 1);
	setenv("XDG_CURRENT_DESKTOP", "moonchild", 0);
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
	for (i = 0; autostart[i]; i++)
		spawn(&(Arg)SHCMD(autostart[i]));
	if (startcmd)
		spawn(&(Arg)SHCMD(startcmd));

	wl_display_run(dpy);

	wl_display_destroy_clients(dpy);
	while (nstatics--)
		wl_list_remove(&statics[nstatics].link);
	wlr_backend_destroy(backend);
	wlr_scene_node_destroy(&scene->tree.node);
	wlr_cursor_destroy(cursor);
	wlr_xcursor_manager_destroy(cursor_mgr);
	wl_list_remove(&gpulost.link);
	wlr_allocator_destroy(alloc);
	wlr_renderer_destroy(drw);
	for (i = 0; i < LENGTH(srcs); i++)
		wl_event_source_remove(srcs[i]);
	unlink(ctlpath);
	if (drawsrc)
		wl_event_source_remove(drawsrc);
	wl_event_source_remove(repeatsrc);
	wl_display_destroy(dpy);
	return quitting ? EXIT_SUCCESS : EXIT_FAILURE;
usage:
	fputs("usage: moonchild [-dv] [-s startup command]\n", stderr);
	return 1;
}
