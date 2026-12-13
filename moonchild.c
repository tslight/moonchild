#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <libinput.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <drm_fourcc.h>
#include <fcft/fcft.h>
#include <pixman.h>
#include <png.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/libinput.h>
#include <wlr/backend/session.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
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
#include <xkbcommon/xkbcommon.h>

#define LENGTH(X)        (sizeof X / sizeof X[0])
#define MAX(A, B)        ((A) > (B) ? (A) : (B))
#define MIN(A, B)        ((A) < (B) ? (A) : (B))
#define CLEANMASK(mask)  ((mask) & ~WLR_MODIFIER_CAPS & ~WLR_MODIFIER_MOD2)
#define LISTEN(E, L, H)  wl_signal_add((E), ((L)->notify = (H), (L)))
#define LISTEN_STATIC(E, H) do { assert(nstatics < (int)LENGTH(statics)); \
	LISTEN((E), &statics[nstatics], (H)); nstatics++; } while (0)
#define ALLEDGES (WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT)
#define ICONCACHE 32
#define LABELSZ 13 /* 3 UTF-8 characters */

enum { LyrBg, LyrBottom, LyrTile, LyrBar, LyrTop, LyrFS, LyrDialog, LyrOverlay, LyrSwitcher,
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

typedef struct {
	const char *name;
	float scale;
} MonitorRule;

typedef struct {
	int below; /* battery % */
	uint32_t fg, bg;
} BatColor;

typedef struct Monitor Monitor;

typedef struct Client Client;
struct Client {
	struct wl_list link;  /* strip order, or dialogs newest first */
	struct wl_list flink; /* MRU order, not for dialogs */
	struct wlr_xdg_toplevel *xdg;
	struct wlr_xdg_toplevel_decoration_v1 *deco;
	struct wlr_scene_tree *scene;
	Monitor *mon;   /* NULL while unmapped or with no outputs */
	Client *parent; /* set for a dialog: floats over its parent */
	int ws, fullscreen;
	struct wl_listener map, unmap, commit, destroy, fullscreen_req,
		maximize_req, appid, title, deco_mode, deco_destroy;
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

typedef struct {
	int y0, y1, ws;
	Client *c; /* NULL for a workspace, or the clock if ws < 0 */
} Hit;

typedef struct Icon {
	struct Icon *next;
	char *id;
	int size;
	pixman_image_t *img; /* NULL: no icon found */
} Icon;

typedef struct {
	struct wlr_buffer base;
	void *data;
	size_t stride;
} Buf;

/* function declarations */
static void cycle(const Arg *arg);
static void displayoff(const Arg *arg);
static void caffeinate(const Arg *arg);
static void focusorspawn(const Arg *arg);
static void focusstep(const Arg *arg);
static void killclient(const Arg *arg);
static void movestep(const Arg *arg);
static void quit(const Arg *arg);
static void spawn(const Arg *arg);
static void launch(const Arg *arg);
static void tag(const Arg *arg);
static void togglefullscreen(const Arg *arg);
static void togglesplit(const Arg *arg);
static void view(const Arg *arg);
static void wsstep(const Arg *arg);

#include "config.h"

#define NWS ((int)LENGTH(wsnames))

struct Monitor {
	struct wl_list link;
	struct wlr_output *output;
	struct wlr_scene_buffer *bar;
	struct fcft_font *font;
	float fontscale;
	uint64_t barhash;
	struct wlr_box m, w; /* whole monitor, window area (logical) */
	int ws, prevws;
	Client *cur[NWS]; /* visible client per workspace */
	int split[NWS];   /* also show the previously focused one */
	Hit hits[NWS + 64];
	int nhits;
	struct wlr_session_lock_surface_v1 *locksurf;
	struct wlr_scene_tree *locktree;
	int lockwait; /* no frame here shows the lock yet */
	struct wl_listener frame, request_state, destroy, locksurf_destroy;
};

/* variables */
static struct wl_display *dpy;
static struct wl_event_loop *loop;
static struct wl_event_source *drawsrc;
static const int sigs[] = { SIGINT, SIGTERM, SIGHUP, SIGUSR1 };
static struct wl_event_source *srcs[LENGTH(sigs) + 1]; /* signals, clock: removed at exit */
static int tickfd;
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
static struct wlr_scene_buffer *switcher;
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
static int swiping;             /* 0 not ours, 1 ours, 2 ours and done */
static int gesturedrop;         /* this pinch or hold woke the displays */
static uint32_t swallowed;      /* buttons whose release is dropped, by code & 31 */
static int cycling, cycleidx; /* alt-tab switcher */
static int asleep;              /* displays off */
static int caffeine;            /* inhibit idle */
static int lockpending;         /* locked not yet sent */
static struct wlr_idle_notifier_v1 *idle;
static struct wlr_idle_inhibit_manager_v1 *inhibitmgr;
static struct wlr_gamma_control_manager_v1 *gammamgr;
static struct wl_listener statics[32]; /* removed at exit: wlroots asserts on leftovers */
static int nstatics;
static uint32_t cyclemods, keymods;
static double swipedx, swipedy;
static double grabx, graby; /* layout origin of the pointer focus */
static char bat[16]; /* battery, read once a minute */
static const BatColor *batcol; /* NULL: statusfg on barbg */
static Icon *icons;        /* cache, by app_id and pixel size */
static char *datadirs[16]; /* XDG_DATA_HOME, then XDG_DATA_DIRS */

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

/* buffer for the bar: plain malloc'd pixels the scene can read */
static void
bufdestroy(struct wlr_buffer *wb)
{
	Buf *b = wl_container_of(wb, b, base);
	free(b->data);
	free(b);
}

static bool
bufbegin(struct wlr_buffer *wb, uint32_t flags, void **data, uint32_t *fmt, size_t *stride)
{
	Buf *b = wl_container_of(wb, b, base);
	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;
	*data = b->data;
	*fmt = DRM_FORMAT_ARGB8888;
	*stride = b->stride;
	return true;
}

static void
bufend(struct wlr_buffer *wb)
{
}

static const struct wlr_buffer_impl bufimpl = {
	.destroy = bufdestroy,
	.begin_data_ptr_access = bufbegin,
	.end_data_ptr_access = bufend,
};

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
	while (c->parent)
		c = c->parent;
	return c;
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

static Client *
firstonws(Monitor *m, int ws)
{
	Client *c;
	wl_list_for_each(c, &clients, link)
		if (c->mon == m && c->ws == ws)
			return c;
	return NULL;
}

/* a split workspace shows cur and the last focused before it, in strip order:
 * 1 for the left one, 2 for the right, else 0 */
static int
half(Client *c)
{
	Monitor *m = c->mon;
	Client *cur = m->cur[c->ws], *o, *f;

	if (!m->split[c->ws] || !cur || cur->fullscreen)
		return 0;
	wl_list_for_each(o, &fstack, flink)
		if (o != cur && o->mon == m && o->ws == c->ws)
			break;
	if (&o->flink == &fstack || o->fullscreen || (c != cur && c != o))
		return 0;
	wl_list_for_each(f, &clients, link)
		if (f == cur || f == o)
			break;
	return f == c ? 1 : 2;
}

static int
visible(Client *c)
{
	Client *r = root(c);
	return r->ws == r->mon->ws && (r == r->mon->cur[r->ws] || half(r));
}

static struct wlr_box
clientbox(Client *c)
{
	Client *r = root(c);
	struct wlr_box b = c->mon->w;
	int h;

	if (r->fullscreen)
		return c->mon->m;
	if ((h = half(r)) == 1) {
		b.width /= 2;
	} else if (h == 2) {
		b.x += b.width / 2;
		b.width -= b.width / 2;
	}
	return b;
}

static void
tile(Client *c)
{
	wlr_xdg_toplevel_set_wm_capabilities(c->xdg,
		WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN
		| WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE);
	wlr_xdg_toplevel_set_tiled(c->xdg, ALLEDGES);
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
	c->fullscreen = 0;
}

/* each of these sends a configure, so only call them on a change */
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
place(Client *c)
{
	struct wlr_box b = clientbox(c);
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
}

static void drawbars(void);
static void drawswitcher(void);
static void checkidle(void);
static void motionnotify(uint32_t time);

static void
drawnow(void *data)
{
	drawsrc = NULL;
	drawbars();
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
	struct wlr_box b, *g;
	Client *c;
	int v;

	if (!m)
		return;
	wl_list_for_each(c, &clients, link) {
		if (c->mon != m)
			continue;
		wlr_scene_node_set_enabled(&c->scene->node, (v = visible(c)));
		wlr_scene_node_reparent(&c->scene->node,
			layers[c->fullscreen ? LyrFS : LyrTile]);
		b = clientbox(c);
		g = &c->xdg->base->geometry;
		if (v || !m->split[c->ws]) /* hidden halves wait until shown */
			setsize(c, &b);
		wlr_scene_subsurface_tree_set_clip(&c->scene->node, m->split[c->ws]
			? &(struct wlr_box){ g->x, g->y, b.width, b.height } : NULL);
		place(c);
	}
	wl_list_for_each(c, &dialogs, link) {
		if (root(c)->mon != m)
			continue;
		c->mon = m;
		c->ws = root(c)->ws;
		wlr_scene_node_set_enabled(&c->scene->node, visible(c));
		place(c);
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
		if (selmon && selmon->locksurf)
			s = selmon->locksurf->surface;
		else
			wl_list_for_each(m, &mons, link)
				if (m->locksurf && (s = m->locksurf->surface))
					break;
	} else if (focuslayer) {
		s = focuslayer->ls->surface;
	} else if (c) {
		s = top(c)->xdg->base->surface;
	}
	if (locked || (s != seat->keyboard_state.focused_surface && !seat->drag))
		wlr_seat_keyboard_end_grab(seat); /* a menu's grab would keep the keyboard */
	if (!s)
		wlr_seat_keyboard_notify_clear_focus(seat);
	else if (kb)
		wlr_seat_keyboard_notify_enter(seat, s, kb->keycodes, kb->num_keycodes, &kb->modifiers);
	else
		wlr_seat_keyboard_notify_enter(seat, s, NULL, 0, NULL);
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
	Client *t;

	if (focuslayer && !exclusive(focuslayer))
		focuslayer = NULL;
	if (c) {
		c = root(c);
		if (c->ws != c->mon->ws) {
			c->mon->prevws = c->mon->ws;
			c->mon->ws = c->ws;
		}
		selmon = c->mon;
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
	c->fullscreen = on;
	wlr_xdg_toplevel_set_fullscreen(c->xdg, on);
	if (c->mon)
		arrange(c->mon);
	else if (selmon) /* not mapped yet */
		setsize(c, on ? &selmon->m : &selmon->w);
}

/* c's dialogs go to np, or into the strip after c when it has no parent */
static void
orphan(Client *c, Client *np)
{
	Client *d, *tmp;
	wl_list_for_each_safe(d, tmp, &dialogs, link) {
		if (d->parent != c)
			continue;
		if ((d->parent = np))
			continue;
		wl_list_remove(&d->link);
		wl_list_insert(&c->link, &d->link);
		wl_list_insert(fstack.prev, &d->flink);
		tile(d);
	}
}

static void
mapnotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, map);
	Client *p = clientfromtoplevel(c->xdg->parent), *s = selclient();

	if (p && p->mon) {
		c->parent = p;
		c->mon = p->mon;
		c->ws = root(p)->ws;
		if (c->xdg->scheduled.maximized) /* parent set after the first commit */
			floating(c);
		wl_list_insert(&dialogs, &c->link);
		wlr_scene_node_reparent(&c->scene->node, layers[LyrDialog]);
		if (root(p) == s)
			focus(p);
		else
			arrange(c->mon);
		return;
	}
	if (c->xdg->parent)
		tile(c);
	c->mon = selmon;
	c->ws = selmon ? selmon->ws : 0;
	if (s)
		wl_list_insert(&s->link, &c->link);
	else
		wl_list_insert(clients.prev, &c->link);
	wl_list_insert(fstack.prev, &c->flink);
	if (c->mon)
		focus(c);
}

static void
unmapnotify(struct wl_listener *l, void *data)
{
	Client *c = wl_container_of(l, c, unmap);
	Client *p = c->parent, *n;
	Monitor *m = c->mon;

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
	if (c->mon)
		place(c);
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
	redraw();
}

static void
titlenotify(struct wl_listener *l, void *data)
{
	if (cycling)
		redraw();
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
	LISTEN(&t->events.destroy, &c->destroy, destroynotify);
	LISTEN(&t->events.request_fullscreen, &c->fullscreen_req, fullscreennotify);
	LISTEN(&t->events.request_maximize, &c->maximize_req, maximizenotify);
	LISTEN(&t->events.set_app_id, &c->appid, appidnotify);
	LISTEN(&t->events.set_title, &c->title, titlenotify);
}

/* the box is in the coordinates of the popup's root: a client or a layer's popups */
static void
unconstrain(Popup *pp)
{
	struct wlr_scene_tree *root = pp->parent;
	struct wlr_output *o;
	struct wlr_box box;
	Client *c;
	int lx, ly;

	while (root->node.parent->node.parent != &scene->tree)
		root = root->node.parent;
	wlr_scene_node_coords(&root->node, &lx, &ly);
	if ((c = root->node.data)) {
		box = c->mon ? clientbox(c) : (struct wlr_box){ 0 };
		lx -= c->xdg->base->geometry.x;
		ly -= c->xdg->base->geometry.y;
	}
	else if ((o = wlr_output_layout_output_at(output_layout, lx, ly)) && o->data)
		box = ((Monitor *)o->data)->m;
	else
		box = (struct wlr_box){ 0 };
	if (box.width > 0 && box.height > 0) {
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
	if (c && c->mon && ev->token->seat) /* no focus stealing */
		focus(c);
}

/* layer shell */
static const int lyrmap[] = { LyrBg, LyrBottom, LyrTop, LyrOverlay };

static void
arrangelayers(Monitor *m)
{
	struct wlr_box full, usable;
	LayerSurface *l, *kl = NULL;
	int i;

	if (!m)
		return;
	usable = full = m->m;
	usable.x += barwidth;
	usable.width = MAX(1, usable.width - barwidth);
	for (i = LENGTH(lyrmap) - 1; i >= 0; i--)
		wl_list_for_each(l, &layersurfs, link) {
			if (l->mon != m || (int)l->ls->current.layer != i || !l->ls->initialized
					|| (l->ls->configured && !l->ls->surface->mapped))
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
	if (focuslayer == l)
		focuslayer = NULL;
	arrangelayers(l->mon);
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

	if (!curlock || !lockpending)
		return;
	if (!session || session->active)
		wl_list_for_each(m, &mons, link)
			if (m->lockwait && m->output->enabled)
				return;
	lockpending = 0;
	wlr_session_lock_v1_send_locked(curlock);
}

static void
endlock(void)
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
	endlock();
	locked = 0;
	wlr_scene_node_set_enabled(&lockbg->node, false);
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
	focus(selclient());
}

static void
lockdestroynotify(struct wl_listener *l, void *data)
{
	endlock(); /* destroyed without unlock: stay locked */
}

static void
locksurfdestroy(struct wl_listener *l, void *data)
{
	Monitor *m = wl_container_of(l, m, locksurf_destroy);
	wl_list_remove(&m->locksurf_destroy.link);
	m->locksurf = NULL;
	m->locktree = NULL;
	refocus();
}

static void
newlocksurface(struct wl_listener *l, void *data)
{
	struct wlr_session_lock_surface_v1 *ls = data;
	Monitor *m = ls->output->data;
	struct wlr_scene_tree *t;

	if (!m)
		return;
	t = wlr_scene_subsurface_tree_create(layers[LyrLock], ls->surface);
	if (m->locksurf) {
		wl_list_remove(&m->locksurf_destroy.link);
		wlr_scene_node_destroy(&m->locktree->node);
	}
	m->locksurf = ls;
	m->locktree = t;
	placelock(m);
	LISTEN(&ls->events.destroy, &m->locksurf_destroy, locksurfdestroy);
	refocus();
}

static void cycleend(int commit);

static void
newlock(struct wl_listener *l, void *data)
{
	struct wlr_session_lock_v1 *lock = data;
	Monitor *m;

	if (curlock) { /* already locked by a live locker */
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
	if (cycling)
		cycleend(0);
	wlr_scene_node_set_enabled(&lockbg->node, true);
	wlr_seat_pointer_end_grab(seat);
	wlr_seat_pointer_clear_focus(seat);
	wlr_cursor_unset_image(cursor);
	refocus();
	LISTEN(&lock->events.new_surface, &lock_newsurf, newlocksurface);
	LISTEN(&lock->events.unlock, &lock_unlock, unlocknotify);
	LISTEN(&lock->events.destroy, &lock_destroy, lockdestroynotify);
	checklocked();
}

/* bar */
static pixman_color_t
pixcolor(uint32_t c)
{
	return (pixman_color_t){
		.red = ((c >> 24) & 0xff) * 0x101,
		.green = ((c >> 16) & 0xff) * 0x101,
		.blue = ((c >> 8) & 0xff) * 0x101,
		.alpha = (c & 0xff) * 0x101,
	};
}

static void
fillrect(pixman_image_t *img, uint32_t col, int x, int y, int w, int h)
{
	pixman_color_t pc = pixcolor(col);
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &pc, 1,
		&(pixman_rectangle16_t){ x, y, w, h });
}

static uint32_t
utf8next(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	uint32_t cp;
	int n, i;

	if (p[0] < 0x80)
		cp = p[0], n = 1;
	else if ((p[0] & 0xe0) == 0xc0)
		cp = p[0] & 0x1f, n = 2;
	else if ((p[0] & 0xf0) == 0xe0)
		cp = p[0] & 0x0f, n = 3;
	else if ((p[0] & 0xf8) == 0xf0)
		cp = p[0] & 0x07, n = 4;
	else
		return *s += 1, 0xfffd;
	for (i = 1; i < n; i++) {
		if ((p[i] & 0xc0) != 0x80)
			return *s += i, 0xfffd;
		cp = cp << 6 | (p[i] & 0x3f);
	}
	*s += n;
	return cp;
}

/* returns the end x; with no img it only measures */
static int
drawtext(pixman_image_t *img, struct fcft_font *f, int x, int y, int maxx,
	const char *s, uint32_t col)
{
	pixman_color_t pc = pixcolor(col);
	pixman_image_t *fg = pixman_image_create_solid_fill(&pc);
	const struct fcft_glyph *g;

	while (*s) {
		if (!(g = fcft_rasterize_char_utf32(f, utf8next(&s), FCFT_SUBPIXEL_NONE)))
			continue;
		if (x + g->advance.x > maxx)
			break;
		if (img)
			pixman_image_composite32(PIXMAN_OP_OVER, g->is_color_glyph ? g->pix : fg,
				g->is_color_glyph ? NULL : g->pix, img, 0, 0, 0, 0,
				x + g->x, y + f->ascent - g->y, g->width, g->height);
		x += g->advance.x;
	}
	pixman_image_unref(fg);
	return x;
}

static int
drawline(pixman_image_t *img, struct fcft_font *f, int w, int y, const char *s, uint32_t col)
{
	drawtext(img, f, MAX(0, (w - drawtext(NULL, f, 0, 0, INT_MAX, s, 0)) / 2), y, w, s, col);
	return f->height;
}

static Buf *
newbuf(int w, int h, pixman_image_t **img)
{
	Buf *b = ecalloc(1, sizeof(*b));
	b->stride = (size_t)w * 4;
	if (!(b->data = malloc(h * b->stride)))
		die("out of memory");
	wlr_buffer_init(&b->base, &bufimpl, w, h);
	if (!(*img = pixman_image_create_bits_no_clear(PIXMAN_a8r8g8b8, w, h, b->data, b->stride)))
		die("out of memory");
	return b;
}

static void
showbuf(struct wlr_scene_buffer *sb, Buf *b, pixman_image_t *img, int x, int y, int w, int h)
{
	pixman_image_unref(img);
	wlr_scene_buffer_set_buffer(sb, &b->base);
	wlr_buffer_drop(&b->base);
	wlr_scene_buffer_set_dest_size(sb, w, h);
	wlr_scene_node_set_position(&sb->node, x, y);
}

static struct fcft_font *
monfont(Monitor *m)
{
	float s = m->output->scale;
	char attr[32];

	if (m->fontscale == s)
		return m->font;
	fcft_destroy(m->font); /* NULL-safe */
	snprintf(attr, sizeof(attr), "dpi=%d", (int)roundf(96 * s));
	m->font = fcft_from_name(LENGTH(fonts), fonts, attr);
	m->fontscale = s;
	return m->font;
}

/* org.qbittorrent.qBittorrent -> "qBi" */
static const char *
label(Client *c, char *buf)
{
	const char *id = c->xdg->app_id ? c->xdg->app_id : "?", *dot = strrchr(id, '.');
	const char *s = dot && dot[1] ? dot + 1 : id, *e = s;
	int i;

	for (i = 0; i < 3 && *e; i++)
		utf8next(&e);
	snprintf(buf, LABELSZ, "%.*s", (int)(e - s), s);
	return buf;
}

/* icons: app_id -> .desktop Icon= -> PNG */
static void
initdatadirs(void)
{
	static char home[256], dirs[1024];
	const char *e;
	char *d;
	int n = 0;

	if ((e = getenv("XDG_DATA_HOME")) && *e)
		snprintf(home, sizeof(home), "%s", e);
	else
		snprintf(home, sizeof(home), "%s/.local/share", getenv("HOME") ? getenv("HOME") : "");
	datadirs[n++] = home;
	e = getenv("XDG_DATA_DIRS");
	snprintf(dirs, sizeof(dirs), "%s", e && *e ? e : "/usr/local/share:/usr/share");
	for (d = strtok(dirs, ":"); d && n < (int)LENGTH(datadirs) - 1; d = strtok(NULL, ":"))
		datadirs[n++] = d;
}

/* reading a FIFO named like an icon or .desktop file would hang the compositor */
static int
isfile(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* read Icon= from a .desktop file; if wmclass is set, StartupWMClass must match */
static int
desktopicon(const char *path, const char *wmclass, char *icon, size_t n)
{
	FILE *f = isfile(path) ? fopen(path, "r") : NULL;
	char *line = NULL, *v;
	size_t cap = 0;
	int inentry = 0, matched = !wmclass;

	if (!f)
		return 0;
	*icon = '\0';
	while (getline(&line, &cap, f) > 0) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == '[')
			inentry = !strcmp(line, "[Desktop Entry]");
		else if (inentry && (v = strchr(line, '='))) {
			*v++ = '\0';
			if (!strcmp(line, "Icon") && !*icon)
				snprintf(icon, n, "%s", v);
			else if (wmclass && !strcmp(line, "StartupWMClass"))
				matched = !strcasecmp(v, wmclass);
		}
	}
	free(line);
	fclose(f);
	return matched && *icon;
}

static int
iconname(const char *id, char *icon, size_t n)
{
	char path[512];
	struct dirent *e;
	size_t len;
	DIR *d;
	int i, found = 0;

	for (i = 0; datadirs[i]; i++) {
		snprintf(path, sizeof(path), "%s/applications/%s.desktop", datadirs[i], id);
		if (desktopicon(path, NULL, icon, n))
			return 1;
	}
	for (i = 0; datadirs[i] && !found; i++) {
		snprintf(path, sizeof(path), "%s/applications", datadirs[i]);
		if (!(d = opendir(path)))
			continue;
		while (!found && (e = readdir(d))) {
			len = strlen(e->d_name);
			if (len < 9 || strcmp(e->d_name + len - 8, ".desktop"))
				continue;
			snprintf(path, sizeof(path), "%s/applications/%s", datadirs[i], e->d_name);
			found = (len - 8 == strlen(id) && !strncasecmp(e->d_name, id, len - 8))
				? desktopicon(path, NULL, icon, n) : desktopicon(path, id, icon, n);
		}
		closedir(d);
	}
	return found;
}

/* the smallest hicolor PNG at least size px, else the largest, else pixmaps */
static int
iconfile(const char *name, int size, char *out, size_t n)
{
	static const int sizes[] = { 16, 22, 24, 32, 36, 48, 64, 72, 96, 128, 192, 256, 384, 512 };
	char p[768];
	int i, j, found = 0;

	if (name[0] == '/') {
		snprintf(out, n, "%s", name);
		return isfile(out);
	}
	for (j = 0; j < (int)LENGTH(sizes); j++)
		for (i = 0; datadirs[i]; i++) {
			snprintf(p, sizeof(p), "%s/icons/hicolor/%dx%d/apps/%s.png",
				datadirs[i], sizes[j], sizes[j], name);
			if (isfile(p)) {
				snprintf(out, n, "%s", p);
				found = 1;
				if (sizes[j] >= size)
					return 1;
				break;
			}
		}
	if (found)
		return 1;
	snprintf(out, n, "/usr/share/pixmaps/%s.png", name);
	return isfile(out);
}

static pixman_image_t *
loadpng(const char *path, int size)
{
	png_image pi = { .version = PNG_IMAGE_VERSION };
	pixman_image_t *src, *dst;
	pixman_transform_t t;
	pixman_fixed_t *params;
	uint32_t *px, a;
	double scale;
	int nparams, w, h;
	size_t i;

	if (!png_image_begin_read_from_file(&pi, path))
		return NULL;
	/* 0xAARRGGBB words in native byte order */
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	pi.format = PNG_FORMAT_ARGB;
#else
	pi.format = PNG_FORMAT_BGRA;
#endif
	w = pi.width, h = pi.height;
	px = NULL;
	if (w > 1024 || h > 1024 || !(px = malloc(PNG_IMAGE_SIZE(pi)))
			|| !png_image_finish_read(&pi, NULL, px, 0, NULL)) {
		png_image_free(&pi);
		free(px);
		return NULL;
	}
	for (i = 0; i < (size_t)w * h; i++) {
		a = px[i] >> 24;
		px[i] = a << 24 | ((px[i] >> 16 & 0xff) * a / 255) << 16
			| ((px[i] >> 8 & 0xff) * a / 255) << 8 | (px[i] & 0xff) * a / 255;
	}
	if (!(src = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, px, w * 4))
			|| !(dst = pixman_image_create_bits(PIXMAN_a8r8g8b8, size, size, NULL, size * 4)))
		die("out of memory");
	scale = (double)MAX(w, h) / size;
	pixman_transform_init_scale(&t, pixman_double_to_fixed(scale), pixman_double_to_fixed(scale));
	pixman_image_set_transform(src, &t);
	params = pixman_filter_create_separable_convolution(&nparams,
		pixman_double_to_fixed(MAX(scale, 1)), pixman_double_to_fixed(MAX(scale, 1)),
		PIXMAN_KERNEL_BOX, PIXMAN_KERNEL_BOX, PIXMAN_KERNEL_BOX, PIXMAN_KERNEL_BOX, 4, 4);
	pixman_image_set_filter(src, PIXMAN_FILTER_SEPARABLE_CONVOLUTION, params, nparams);
	free(params);
	pixman_image_composite32(PIXMAN_OP_SRC, src, NULL, dst, 0, 0, 0, 0,
		(size - (int)(w / scale)) / 2, (size - (int)(h / scale)) / 2, size, size);
	pixman_image_unref(src);
	free(px);
	return dst;
}

static void
iconfree(Icon *ic)
{
	if (ic->img)
		pixman_image_unref(ic->img);
	free(ic->id);
	free(ic);
}

static pixman_image_t *
icon(Client *c, int size)
{
	const char *id = c->xdg->app_id;
	char name[256], path[768], *p;
	Icon **pp, *ic;
	int n = 0;

	if (!id || !*id || strchr(id, '/') || size <= 0)
		return NULL;
	for (pp = &icons; (ic = *pp); pp = &ic->next, n++)
		if (ic->size == size && !strcmp(ic->id, id)) {
			*pp = ic->next;
			ic->next = icons;
			icons = ic;
			return ic->img;
		}
	if (n >= ICONCACHE) {
		for (pp = &icons; (*pp)->next; pp = &(*pp)->next)
			;
		iconfree(*pp);
		*pp = NULL;
	}
	ic = ecalloc(1, sizeof(*ic));
	if (!(ic->id = strdup(id)))
		die("out of memory");
	ic->size = size;
	ic->next = icons;
	icons = ic;
	if (iconname(id, name, sizeof(name)) && iconfile(name, size, path, sizeof(path)))
		return ic->img = loadpng(path, size);
	snprintf(name, sizeof(name), "%s", (p = strrchr(id, '.')) && p[1] ? p + 1 : id);
	for (p = name; *p; p++)
		*p = tolower((unsigned char)*p);
	if (iconfile(id, size, path, sizeof(path))
			|| (strcmp(name, id) && iconfile(name, size, path, sizeof(path))))
		ic->img = loadpng(path, size);
	return ic->img;
}

static void
drawicon(pixman_image_t *dst, pixman_image_t *ic, int x, int y, int size)
{
	pixman_image_composite32(PIXMAN_OP_OVER, ic, NULL, dst, 0, 0, 0, 0, x, y, size, size);
}

static FILE *
batopen(const char *file)
{
	char path[128];
	snprintf(path, sizeof(path), "/sys/class/power_supply/%s/%s", battery, file);
	return fopen(path, "r");
}

/* a number from the battery's sysfs dir, -1 if it's missing */
static long long
readbat(const char *file)
{
	FILE *f = batopen(file);
	long long v = -1;
	if (f && fscanf(f, "%lld", &v) != 1)
		v = -1;
	if (f)
		fclose(f);
	return v;
}

/* now/full rather than capacity: some drivers (sbs) report capacity
 * against the design capacity, which a worn battery never reaches */
static int
batpct(void)
{
	long long now, full, cap;
	if (((now = readbat("charge_now")) >= 0 && (full = readbat("charge_full")) > 0)
			|| ((now = readbat("energy_now")) >= 0 && (full = readbat("energy_full")) > 0))
		return MIN((now * 100 + full / 2) / full, 100);
	cap = readbat("capacity");
	return MIN(cap, 100); /* some report >100 while charging */
}

/* FNV-1a */
static uint64_t
fnv(uint64_t h, const void *p, size_t n)
{
	const unsigned char *b = p;
	while (n--)
		h = (h ^ *b++) * 0x100000001b3ULL;
	return h;
}

static void
drawbar(Monitor *m)
{
	float s = m->output->scale;
	int bw = (int)ceilf(barwidth * s), bh = (int)ceilf(m->m.height * s);
	int pad = (int)(barpad * s), y, bottom, i, occupied[NWS] = { 0 };
	int isz = bw - 2 * pad, th = isz + pad / 2, gap = pad / 2, ntasks = 0, span;
	char clk[LENGTH(clockfmt)][32] = { { 0 } }, lb[LABELSZ];
	uint64_t hash = 0xcbf29ce484222325ULL;
	struct timespec now;
	struct fcft_font *f;
	pixman_image_t *img;
	Client *c;
	Buf *b;

	if (bw <= 0 || bh <= 0 || !(f = monfont(m))) {
		m->nhits = 0;
		m->barhash = 0;
		return;
	}
	clock_gettime(CLOCK_REALTIME, &now); /* time() can lag the timerfd */
	for (i = 0; i < (int)LENGTH(clockfmt); i++)
		strftime(clk[i], sizeof(clk[i]), clockfmt[i], localtime(&now.tv_sec));
	wl_list_for_each(c, &clients, link) {
		if (c->mon != m)
			continue;
		occupied[c->ws] = 1;
		if (c->ws != m->ws)
			continue;
		if (c->xdg->app_id)
			hash = fnv(hash, c->xdg->app_id, strlen(c->xdg->app_id) + 1);
		hash = fnv(hash, &c, sizeof(c));
		ntasks++;
	}
	hash = fnv(hash, occupied, sizeof(occupied));
	hash = fnv(hash, &m->cur[m->ws], sizeof(m->cur[m->ws]));
	hash = fnv(hash, &m->ws, sizeof(m->ws));
	hash = fnv(hash, &s, sizeof(s));
	hash = fnv(hash, &m->m, sizeof(m->m));
	hash = fnv(hash, bat, sizeof(bat));
	hash = fnv(hash, clk, sizeof(clk));
	hash = fnv(hash, &caffeine, sizeof(caffeine));
	if (hash == m->barhash)
		return;
	m->barhash = hash;

	b = newbuf(bw, bh, &img);
	fillrect(img, barbg, 0, 0, bw, bh);
	m->nhits = 0;

	/* bottom: battery, then the clock */
	bottom = y = bh - (int)LENGTH(clockfmt) * f->height
		- (*bat ? f->height + pad / 2 : 0);
	if (*bat) {
		if (batcol)
			fillrect(img, batcol->bg, pad / 2, y - pad / 4, bw - pad, f->height + pad / 2);
		y += pad / 2 + drawline(img, f, bw, y, bat, batcol ? batcol->fg : statusfg);
	}
	if (caffeine)
		fillrect(img, selbg, pad / 2, y - pad / 4, bw - pad, (int)LENGTH(clockfmt) * f->height + pad / 2);
	m->hits[m->nhits++] = (Hit){ y, bh, -1, NULL };
	for (i = 0; i < (int)LENGTH(clockfmt); i++)
		y += drawline(img, f, bw, y, clk[i], caffeine ? selfg : statusfg);

	/* top: the current workspace and any with windows */
	y = 0;
	for (i = 0; i < NWS; i++) {
		int h = f->height + pad / 2;
		if (i != m->ws && !occupied[i])
			continue;
		if (i == m->ws)
			fillrect(img, selbg, pad / 2, y, bw - pad, h);
		drawline(img, f, bw, y + pad / 4, wsnames[i], i == m->ws ? selfg : barfg);
		m->hits[m->nhits++] = (Hit){ y, y + h, i, NULL };
		y += h + pad / 4;
	}

	/* tasks on the current workspace, in strip order, centred on the bar */
	span = ntasks * (th + gap) - gap;
	y = MAX(y + 2 * pad, MIN((bh - span) / 2, bottom - pad - span));
	wl_list_for_each(c, &clients, link) {
		pixman_image_t *ic;
		if (c->mon != m || c->ws != m->ws)
			continue;
		if (y + th > bottom - pad || m->nhits >= (int)LENGTH(m->hits))
			break;
		if (c == m->cur[m->ws])
			fillrect(img, selbg, pad / 4, y, bw - pad / 2, th);
		if ((ic = icon(c, isz)))
			drawicon(img, ic, (bw - isz) / 2, y + pad / 4, isz);
		else
			drawline(img, f, bw, y + (th - f->height) / 2, label(c, lb),
				c == m->cur[m->ws] ? selfg : barfg);
		m->hits[m->nhits++] = (Hit){ y, y + th, 0, c };
		y += th + gap;
	}

	showbuf(m->bar, b, img, m->m.x, m->m.y, barwidth, m->m.height);
}

static void
drawbars(void)
{
	Monitor *m;
	wl_list_for_each(m, &mons, link)
		drawbar(m);
}

/* alt-tab switcher: the current workspace's windows, most recent first */
static int
oncurws(Client *c)
{
	return selmon && c->mon == selmon && c->ws == selmon->ws;
}

static Client *
candidate(int i)
{
	Client *c;
	wl_list_for_each(c, &fstack, flink)
		if (oncurws(c) && i-- == 0)
			return c;
	return NULL;
}

static int
ncandidates(void)
{
	Client *c;
	int n = 0;
	wl_list_for_each(c, &fstack, flink)
		n += oncurws(c);
	return n;
}

static void
drawswitcher(void)
{
	Monitor *m = selmon;
	struct fcft_font *f;
	float s;
	int n = ncandidates(), pad, rowh, isz, bw, bh, w, h, i, x, y, ty, first;
	pixman_image_t *img, *ic;
	uint32_t fg;
	char lb[LABELSZ];
	Client *c;
	Buf *b;

	if (!cycling || !m || !n || m->m.width <= 2 * barwidth || !(f = monfont(m))) {
		wlr_scene_node_set_enabled(&switcher->node, false);
		return;
	}
	s = m->output->scale;
	pad = (int)(barpad * s);
	isz = f->height + pad / 2;
	rowh = isz + pad;
	w = MIN(switcherwidth, m->m.width - 2 * barwidth);
	bw = (int)ceilf(w * s);
	n = MAX(1, MIN(n, (int)((m->m.height * s - 2 * pad) / rowh)));
	first = MAX(0, cycleidx - n + 1);
	bh = n * rowh + 2 * pad;
	h = (int)ceilf(bh / s);

	b = newbuf(bw, bh, &img);
	fillrect(img, barbg, 0, 0, bw, bh);
	i = -1;
	wl_list_for_each(c, &fstack, flink) {
		if (!oncurws(c) || ++i < first)
			continue;
		if (i >= first + n)
			break;
		y = pad + (i - first) * rowh;
		fg = barfg;
		if (i == cycleidx) {
			fillrect(img, selbg, pad / 2, y, bw - pad, rowh);
			fg = selfg;
		}
		y += pad / 2;
		ty = y + (isz - f->height) / 2;
		x = pad;
		if ((ic = icon(c, isz)))
			drawicon(img, ic, x, y, isz);
		else
			drawtext(img, f, x, ty, bw - pad, label(c, lb), fg);
		drawtext(img, f, x + isz + pad, ty, bw - pad,
			c->xdg->title ? c->xdg->title : "", fg);
	}
	showbuf(switcher, b, img, m->m.x + (m->m.width - w) / 2,
		m->m.y + (m->m.height - h) / 2, w, h);
	wlr_scene_node_set_enabled(&switcher->node, true);
}

static void
cycleend(int commit)
{
	Client *c = commit ? candidate(cycleidx) : NULL;

	cycling = 0;
	redraw();
	if (!commit)
		return;
	/* leave+enter so the app forgets the alt press it saw */
	wlr_seat_keyboard_notify_clear_focus(seat);
	focus(c ? c : selclient());
}

/* a wall-clock timer, so the clock is right straight after a suspend */
static int
tick(int fd, uint32_t mask, void *data)
{
	struct itimerspec next = { 0 };
	struct timespec now;
	Monitor *m;
	FILE *f;
	uint64_t n;
	int pct, ac, i;

	while (read(fd, &n, sizeof(n)) > 0)
		;
	clock_gettime(CLOCK_REALTIME, &now);
	next.it_value.tv_sec = now.tv_sec / 60 * 60 + 60;
	timerfd_settime(fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &next, NULL);
	wl_list_for_each(m, &mons, link)
		if (!m->font)
			m->fontscale = 0;
	pct = batpct();
	ac = !(f = batopen("status")) || fgetc(f) != 'D'; /* only Discharging starts with D */
	if (f)
		fclose(f);
	if (pct >= 0 && !(ac && pct > bathide))
		snprintf(bat, sizeof(bat), "%d%%%s", pct, ac ? batcharging : "");
	else
		bat[0] = '\0';
	batcol = NULL;
	for (i = 0; pct >= 0 && i < (int)LENGTH(batcolors); i++)
		if (pct < batcolors[i].below) {
			batcol = &batcolors[i];
			break;
		}
	redraw();
	return 0;
}

/* the bar's monitor if the bar is on top at x, y: not under a fullscreen window */
static Monitor *
barat(double x, double y)
{
	struct wlr_scene_node *n = wlr_scene_node_at(&scene->tree.node, x, y, NULL, NULL);
	Monitor *m;
	wl_list_for_each(m, &mons, link)
		if (n == &m->bar->node)
			return m;
	return NULL;
}

static void
barclick(Monitor *m, double ly)
{
	int y = (int)((ly - m->m.y) * m->output->scale), i;
	if (drawsrc) { /* hits must not point at windows that just went */
		wl_event_source_remove(drawsrc);
		drawnow(NULL);
	}
	for (i = 0; i < m->nhits; i++) {
		if (y < m->hits[i].y0 || y >= m->hits[i].y1)
			continue;
		if (m->hits[i].ws < 0) {
			caffeinate(NULL);
			return;
		}
		selmon = m;
		if (m->hits[i].c)
			focus(m->hits[i].c);
		else if (m->hits[i].ws != m->ws)
			view(&(Arg){ .i = m->hits[i].ws });
		else
			focus(selclient());
		return;
	}
}

/* commands */
static void
cycle(const Arg *arg)
{
	int n = ncandidates();
	if (!n)
		return;
	if (!cycling) {
		cycling = 1;
		cycleidx = 0;
		cyclemods = keymods & ~WLR_MODIFIER_SHIFT; /* released = commit */
	}
	cycleidx = ((cycleidx + arg->i) % n + n) % n;
	if (cyclemods)
		redraw();
	else
		cycleend(1);
}

static void
poweroutputs(int on)
{
	struct wlr_gamma_control_v1 *gc;
	struct wlr_output_state st;
	Monitor *m;

	wl_list_for_each(m, &mons, link) {
		wlr_output_state_init(&st);
		wlr_output_state_set_enabled(&st, on);
		if (on && (gc = wlr_gamma_control_manager_v1_get_control(gammamgr, m->output))
				&& wlr_gamma_control_v1_apply(gc, &st) /* the scene only sends it on a change */
				&& !wlr_output_test_state(m->output, &st)) {
			wlr_output_state_set_color_transform(&st, NULL);
			wlr_gamma_control_v1_send_failed_and_destroy(gc);
		}
		wlr_output_commit_state(m->output, &st);
		wlr_output_state_finish(&st);
	}
	asleep = !on;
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
	poweroutputs(1);
	return 1;
}

/* idle timers stop with caffeine on, locked or not, or while an inhibitor's window can be seen */
static void
checkidle(void)
{
	struct wlr_idle_inhibitor_v1 *in;
	struct wlr_surface *s;
	struct wlr_xdg_popup *p;
	Client *c;
	int on = 0;

	if (!(on = caffeine) && !locked && !asleep)
		wl_list_for_each(in, &inhibitmgr->inhibitors, link) {
			s = wlr_surface_get_root_surface(in->surface);
			while ((p = wlr_xdg_popup_try_from_wlr_surface(s)) && p->parent)
				s = wlr_surface_get_root_surface(p->parent);
			c = clientfromsurface(s);
			on |= !c || (c->mon && visible(c));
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
displayoff(const Arg *arg)
{
	poweroutputs(0);
}

static void
focusorspawn(const Arg *arg)
{
	const char *const *cmd = arg->v;
	Client *c, *sel = selclient(), *first = NULL, *next = NULL;
	int after = 0;

	wl_list_for_each(c, &clients, link) {
		if (!c->mon || !c->xdg->app_id || strcmp(c->xdg->app_id, cmd[0]))
			continue;
		if (!first)
			first = c;
		if (after && !next)
			next = c;
		if (c == sel)
			after = 1;
	}
	if (first)
		focus(next ? next : first);
	else
		launch(&(Arg){ .v = cmd + 1 });
}

static void
focusstep(const Arg *arg)
{
	Client *c = selclient(), *n;
	if (c && (n = adjacent(c, arg->i)))
		focus(n);
}

static void
killclient(const Arg *arg)
{
	Client *c = selclient();
	if (c)
		wlr_xdg_toplevel_send_close(top(c)->xdg);
}

static void
movestep(const Arg *arg)
{
	Client *c = selclient(), *n;
	if (!c || !(n = adjacent(c, arg->i)))
		return;
	wl_list_remove(&c->link);
	wl_list_insert(arg->i > 0 ? &n->link : n->link.prev, &c->link);
	arrange(selmon);
}

/* never while locked. a quit exits 0, anything else (a signal) 1: a login
 * shell can then hand itself back only to the user who quit */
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
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char path[PATH_MAX];
	size_t n = 7;

	snprintf(path, sizeof(path), "%s/systemd/private", dir ? dir : "");
	if (!dir || access(path, F_OK)) {
		spawn(arg);
		return;
	}
	while (*cmd && n < LENGTH(argv) - 1)
		argv[n++] = *cmd++;
	argv[n] = NULL;
	spawn(&(Arg){ .v = argv });
}

/* SIGUSR1 turns the displays off, e.g. from swayidle (any input wakes them); the rest quit */
static int
onsignal(int sig, void *data)
{
	if (sig == SIGUSR1)
		poweroutputs(0);
	else
		wl_display_terminate(dpy);
	return 0;
}

static void
spawnsh(const char *cmd)
{
	if (cmd)
		spawn(&(Arg){ .v = (const char *[]){ "/bin/sh", "-c", cmd, NULL } });
}

static void
tag(const Arg *arg)
{
	Client *c = selclient();
	if (!c || arg->i == c->ws || arg->i < 0 || arg->i >= NWS)
		return;
	selmon->cur[c->ws] = neighbour(c);
	c->ws = arg->i;
	selmon->cur[c->ws] = c;
	view(arg);
}

static void
togglefullscreen(const Arg *arg)
{
	Client *c = selclient();
	if (c)
		setfullscreen(c, !c->fullscreen);
}

static void
caffeinate(const Arg *arg)
{
	caffeine = !caffeine;
	redraw();
}

static void
togglesplit(const Arg *arg)
{
	if (!selmon)
		return;
	selmon->split[selmon->ws] ^= 1;
	arrange(selmon);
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
	if (!selmon->cur[ws])
		selmon->cur[ws] = firstonws(selmon, ws);
	focus(selmon->cur[ws]);
}

/* 0 goes back to the previous workspace, as view() does for the current one */
static void
wsstep(const Arg *arg)
{
	if (selmon)
		view(&(Arg){ .i = selmon->ws + arg->i });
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

	keymods = CLEANMASK(wlr_keyboard_get_modifiers(k->kb));
	active();
	if (asleep && pressed) { /* the waking key is not typed */
		poweroutputs(1);
		return;
	}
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
		if (cycling && (pressed ? syms[i] == XKB_KEY_Escape : (modmask(syms[i]) & cyclemods) != 0)) {
			cycleend(!pressed); /* swallowed: the app never sees a lone alt */
			return;
		}
		for (j = 0; pressed && j < LENGTH(keys); j++)
			if (syms[i] == keys[j].keysym && keymods == (keys[j].mod & ~LOCKED)
					&& (cycling ? keys[j].func == cycle : !locked || keys[j].mod & LOCKED)) {
				keys[j].func(&keys[j].arg);
				handled = 1;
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
		cycleend(1); /* fallback if the release wasn't a known modifier key */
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
	} else if (c && c->mon && (root(c) != selclient() || focuslayer)) {
		focus(c);
	}
}

static void
motionnotify(uint32_t time)
{
	struct wlr_surface *surface;
	double sx, sy;

	if (!time) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		time = now.tv_sec * 1000 + now.tv_nsec / 1000000;
	}
	wlr_scene_node_set_position(&layers[LyrDrag]->node, (int)cursor->x, (int)cursor->y);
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
}

static void
motionrelative(struct wl_listener *l, void *data)
{
	struct wlr_pointer_motion_event *ev = data;
	wake();
	wlr_cursor_move(cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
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

static void
buttonpress(struct wl_listener *l, void *data)
{
	struct wlr_pointer_button_event *ev = data;
	uint32_t bit = 1u << (ev->button & 31);
	int woke = wake();
	struct wlr_surface *s;
	double sx, sy;
	Monitor *m;

	if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (swallowed & bit) {
			swallowed &= ~bit;
			return;
		}
	} else if (woke) {
		swallowed |= bit;
		return;
	} else if (!locked && (m = barat(cursor->x, cursor->y))) {
		swallowed |= bit;
		barclick(m, cursor->y);
		return;
	} else if (!locked && (s = surfaceat(cursor->x, cursor->y, &sx, &sy))) {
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
	if (fabs(d = h ? swipedx : swipedy) < swipethresh || fabs(swipedx) == fabs(swipedy))
		return;
	(h ? focusstep : wsstep)(&(Arg){ .i = (d < 0) == !!swipenatural ? +1 : -1 });
	swiping = 2;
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
	if ((gesturedrop = wake()))
		return;
	wlr_pointer_gestures_v1_send_pinch_begin(gestures, seat, ev->time_msec, ev->fingers);
}

static void
pinchupdate(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_update_event *ev = data;
	if (gesturedrop)
		return;
	wlr_pointer_gestures_v1_send_pinch_update(gestures, seat, ev->time_msec,
		ev->dx, ev->dy, ev->scale, ev->rotation);
}

static void
pinchend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_pinch_end_event *ev = data;
	if (!gesturedrop)
		wlr_pointer_gestures_v1_send_pinch_end(gestures, seat, ev->time_msec, ev->cancelled);
	gesturedrop = 0;
}

static void
holdbegin(struct wl_listener *l, void *data)
{
	struct wlr_pointer_hold_begin_event *ev = data;
	if ((gesturedrop = wake()))
		return;
	wlr_pointer_gestures_v1_send_hold_begin(gestures, seat, ev->time_msec, ev->fingers);
}

static void
holdend(struct wl_listener *l, void *data)
{
	struct wlr_pointer_hold_end_event *ev = data;
	if (!gesturedrop)
		wlr_pointer_gestures_v1_send_hold_end(gestures, seat, ev->time_msec, ev->cancelled);
	gesturedrop = 0;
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
	Client *c;

	wl_list_for_each_safe(ls, tmp, &layersurfs, link)
		if (ls->mon == m) {
			ls->mon = NULL;
			wlr_layer_surface_v1_destroy(ls->ls);
		}
	if (m->locksurf) {
		wl_list_remove(&m->locksurf_destroy.link);
		wlr_scene_node_destroy(&m->locktree->node);
	}
	wl_list_remove(&m->frame.link);
	wl_list_remove(&m->request_state.link);
	wl_list_remove(&m->destroy.link);
	wl_list_remove(&m->link);
	if (!wl_list_empty(&mons))
		other = wl_container_of(mons.next, other, link);
	movemon(m, other);
	wl_list_for_each(c, &dialogs, link)
		if (c->mon == m)
			c->mon = other;
	if (selmon == m)
		selmon = other;
	wlr_scene_node_destroy(&m->bar->node);
	fcft_destroy(m->font);
	free(m);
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
	Monitor *m;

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

	m = ecalloc(1, sizeof(*m));
	m->output = o;
	o->data = m;
	m->lockwait = lockpending;
	m->bar = wlr_scene_buffer_create(layers[LyrBar], NULL);
	LISTEN(&o->events.frame, &m->frame, outputframe);
	LISTEN(&o->events.request_state, &m->request_state, outputrequeststate);
	LISTEN(&o->events.destroy, &m->destroy, outputdestroy);
	wl_list_insert(mons.prev, &m->link);
	if (!selmon)
		selmon = m;
	movemon(NULL, m);
	lo = wlr_output_layout_add_auto(output_layout, o);
	wlr_scene_output_layout_add_output(scene_layout, lo, wlr_scene_output_create(scene, o));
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
	wl_list_for_each(m, &mons, link) {
		wlr_output_init_render(m->output, alloc, drw);
		m->barhash = 0; /* the bar's texture belonged to the old renderer */
	}
	redraw();
	wlr_allocator_destroy(oalloc);
	wlr_renderer_destroy(odrw);
}

static void
setup(void)
{
	struct wlr_xdg_shell *xdg_shell;
	struct xkb_context *ctx;
	int i;

	if (!(dpy = wl_display_create()))
		die("cannot create display");
	loop = wl_display_get_event_loop(dpy);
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
	switcher = wlr_scene_buffer_create(layers[LyrSwitcher], NULL);
	lockbg = wlr_scene_rect_create(layers[LyrLock], 1, 1, (float[4]){ 0, 0, 0, 1 });
	wlr_scene_node_set_enabled(&lockbg->node, false);
	output_layout = wlr_output_layout_create(dpy);
	scene_layout = wlr_scene_attach_output_layout(scene, output_layout);
	wl_list_init(&mons);
	wl_list_init(&clients);
	wl_list_init(&fstack);
	wl_list_init(&dialogs);
	wl_list_init(&layersurfs);
	LISTEN_STATIC(&backend->events.new_output, createmon);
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
	gammamgr = wlr_gamma_control_manager_v1_create(dpy);
	wlr_scene_set_gamma_control_manager_v1(scene, gammamgr);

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

	fcft_init(FCFT_LOG_COLORIZE_AUTO, false, FCFT_LOG_CLASS_ERROR);
	initdatadirs();
	if ((tickfd = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK)) < 0
			|| !(srcs[LENGTH(sigs)] = wl_event_loop_add_fd(loop, tickfd, WL_EVENT_READABLE, tick, NULL)))
		die("cannot create clock timer");
}

int
main(int argc, char *argv[])
{
	const char *sock, *startcmd = NULL;
	Icon *ic;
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
	setenv("XDG_CURRENT_DESKTOP", "moonchild", 0);
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
	tick(tickfd, 0, NULL);
	for (i = 0; i < LENGTH(autostart); i++)
		spawnsh(autostart[i]);
	spawnsh(startcmd);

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
	if (drawsrc)
		wl_event_source_remove(drawsrc);
	wl_display_destroy(dpy);
	close(tickfd);
	while (icons) {
		ic = icons;
		icons = ic->next;
		iconfree(ic);
	}
	fcft_fini();
	return quitting ? EXIT_SUCCESS : EXIT_FAILURE;
usage:
	fputs("usage: moonchild [-dv] [-s startup command]\n", stderr);
	return 1;
}
