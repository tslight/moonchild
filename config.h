static const int borderpx          = 2; /* around the focused half of a split, and the switcher */
static const double edgeresist     = 200; /* distance pushed past a screen edge to switch */
static const uint32_t selbg        = 0x7c3aedff; /* those borders, the switcher's pick */
static const uint32_t switcherbg   = 0x000000ff;
static const int thumbwidth        = 240; /* window switcher thumbnails, logical px */
static const int switcherpad       = 12; /* around them */
static const char *wsnames[]       = { "1", "2", "3", "4" }; /* as taskbars show them */
/* monitors: name, scale (0 = guess from physical size). first match wins */
static const MonitorRule monrules[] = {
	/* { "eDP-1", 1.75 }, */
	{ NULL, 0 },
};
/* keyboard: NULL fields fall back to XKB_DEFAULT_*, the variant only when layout is NULL too */
static const struct xkb_rule_names xkb_rules = { .layout = "gb", .model = "pc105",
	.options = "terminate:ctrl_alt_bksp" };
static const int repeat_rate       = 25;
static const int repeat_delay      = 600;
/* touchpad */
static const int tap_to_click      = 0;
static const int natural_scrolling = 1;
static const int disable_while_typing = 1;
static const double accel_speed    = 0.0;  /* -1.0 .. 1.0 */
/* gestures: N-finger swipe left/right = next/prev window, up/down = workspace */
static const unsigned swipefingers = 3;
static const double swipethresh[]  = { 90, 90 }; /* swipe distance per step: vertical, horizontal */
static const int swipenatural      = 1; /* content follows fingers */

#define MODKEY WLR_MODIFIER_LOGO
#define ALT    WLR_MODIFIER_ALT
#define CTRL   WLR_MODIFIER_CTRL
#define SHIFT  WLR_MODIFIER_SHIFT
#define SHCMD(cmd) { .v = (const char *[]){ "/bin/sh", "-c", cmd, NULL } }
#define SHOT(cmd) SHCMD("d=${XDG_PICTURES_DIR:-$HOME/img}/scrot; mkdir -p \"$d\"; " \
	"f=\"$d/$(date +%F-%H%M%S).png\"; " cmd " \"$f\" && wl-copy -t image/png <\"$f\"")
#define LOCKCMD "waylock -fork-on-lock -init-color 0x000000 -input-color 0x7c3aed -fail-color 0xcc0000"
static const char *lockcmd[] = { "/bin/sh", "-c", LOCKCMD, NULL };
/* menus: MENUCOLS and MENULINES say how much fits on the screen */
#define MENUARGS "-f monospace:size=11:weight=bold --minimal-lines -x 8 -y 8 -B 2 -r 0 " \
	"-b 000000ff -t bbbbbbff -s 7c3aedff -S ffffffff -C 7c3aedff -m ffffffff"
static const int menucell[] = { 9, 20 }; /* the font's character width, row height in fuzzel */
/* the launcher lists as many lines as fuzzel will have apps: those not hidden
 * from desktop files, the first of each id */
static const char *menucmd[] = { "/bin/sh", "-c",
	"n=$(IFS=:; for p in ${XDG_DATA_HOME:-$HOME/.local/share}:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}; do "
	"find -L \"$p/applications\" -name '*.desktop' -printf '%P\\t%p\\n' 2>/dev/null; done | awk -F'\\t' "
	"'!s[$1]++ { ok = 1; e = 0; while ((getline l < $2) > 0) if (l ~ /^\\[/) e = l == \"[Desktop Entry]\"; "
	"else if (e && l ~ /^(NoDisplay|Hidden) *= *true/) ok = 0; else if (e && sub(/^TryExec *= */, \"\", l) "
	"&& system(\"command -v \\\"\" l \"\\\" >/dev/null\")) ok = 0; close($2); n += ok } END { print n + 0 }'); "
	"fuzzel -l $((n < MENULINES ? n : MENULINES)) "
	MENUARGS, NULL };
static const char *clipcmd[] = { "/bin/sh", "-c",
	"w=$(cliphist list | wc -L); w=$((w < 10 ? 10 : w < $MENUCOLS ? w + 1 : $MENUCOLS)); "
	"cliphist list | fuzzel --dmenu -l $MENULINES -w $w -p 'clipboard ' " MENUARGS
	" | cliphist decode | wl-copy", NULL };
/* $PPID is moonchild: SIGUSR2 quits it to the tty; SIGRTMIN toggles ivory's caffeine */
#define CAFFEINE "pkill -RTMIN -x ivory"
static const char *powermenu[] = { "/bin/sh", "-c",
	"c=$(printf 'lock\\ncaffeine\\nquit\\nlogout\\nsuspend\\nreboot\\npoweroff' | fuzzel --dmenu -l 7 -w 9 "
	"--hide-prompt " MENUARGS "); "
	"case $c in lock) " LOCKCMD ";; caffeine) " CAFFEINE ";; quit) kill -USR2 $PPID;; logout) loginctl terminate-session \"$XDG_SESSION_ID\";; "
	"suspend|reboot|poweroff) systemctl $c;; esac", NULL };
static const char *volup[]      = { "wpctl", "set-volume", "-l", "1", "@DEFAULT_AUDIO_SINK@", "5%+", NULL };
static const char *voldown[]    = { "wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%-", NULL };
static const char *brightup[]   = { "brightnessctl", "-q", "set", "5%+", NULL };
static const char *brightdown[] = { "brightnessctl", "-q", "set", "5%-", NULL };
#define WS(KEY, N) \
	{ MODKEY,      KEY, view, { .i = N } }, \
	{ MODKEY|CTRL, KEY, tag,  { .i = N } }

/* focusorspawn: first element is the app_id to match, the rest is argv */
static const char *termcmd[] = { "foot",      "foot",      NULL };
static const char *editcmd[] = { "emacs",     "emacs",     NULL };
static const char *wwwcmd[]  = { "librewolf", "librewolf", NULL };

/* commands run at startup, via /bin/sh -c */
static const char *autostart[] = {
	"ivory",
	"wl-paste --watch cliphist store",
	"wlsunset -S 09:00 -s 17:00 -T 6000 -t 3500",
	/* dim at 90s, off at 3m, lock at 5m, suspend at 15m */
	"swayidle -w timeout 90 'brightnessctl -q -s set 1%' resume 'brightnessctl -q -r' "
		"timeout 180 'pkill -USR1 -x moonchild' "
		"timeout 300 '" LOCKCMD "' timeout 900 'systemctl suspend' before-sleep '" LOCKCMD "'",
	NULL,
};

/* LOCKED bindings also work on the lock screen */
static const Key keys[] = {
	/* modifier      key                        function       argument */
	/* switcher, hold the modifier to pick: 1 this workspace, 2 this app's windows, 3 all */
	{ CTRL,          XKB_KEY_Escape,            cycle,         { .i = +1 } },
	{ CTRL|SHIFT,    XKB_KEY_Escape,            cycle,         { .i = -1 } },
	{ ALT,           XKB_KEY_Escape,            cycle,         { .i = +2 } },
	{ ALT|SHIFT,     XKB_KEY_Escape,            cycle,         { .i = -2 } },
	{ MODKEY,        XKB_KEY_Escape,            cycle,         { .i = +3 } },
	{ MODKEY|SHIFT,  XKB_KEY_Escape,            cycle,         { .i = -3 } },
	{ MODKEY,        XKB_KEY_l,                 focusstep,     { .i = +1 } },
	{ MODKEY,        XKB_KEY_h,                 focusstep,     { .i = -1 } },
	{ MODKEY|CTRL,   XKB_KEY_l,                 movestep,      { .i = +1 } },
	{ MODKEY|CTRL,   XKB_KEY_h,                 movestep,      { .i = -1 } },
	{ MODKEY,        XKB_KEY_j,                 wsstep,        { .i = +1 } },
	{ MODKEY,        XKB_KEY_k,                 wsstep,        { .i = -1 } },
	{ MODKEY|CTRL,   XKB_KEY_j,                 tagstep,       { .i = +1 } }, /* the window, and follow it */
	{ MODKEY|CTRL,   XKB_KEY_k,                 tagstep,       { .i = -1 } },
	{ MODKEY,        XKB_KEY_Tab,               wsstep,        { .i = 0 } }, /* previous */
	{ MODKEY,        XKB_KEY_space,             menu,          { .v = menucmd } },
	{ MODKEY,        XKB_KEY_v,                 menu,          { .v = clipcmd } },
	{ MODKEY|ALT|LOCKED, XKB_KEY_l,             spawn,         { .v = lockcmd } },
	{ MODKEY,        XKB_KEY_q,                 killclient,    { 0 } },
	{ MODKEY,        XKB_KEY_f,                 togglefullscreen, { 0 } },
	{ MODKEY,        XKB_KEY_s,                 togglesplit,   { .i = 1 } }, /* side by side */
	{ MODKEY|CTRL,   XKB_KEY_s,                 togglesplit,   { .i = 2 } }, /* one above the other */
	{ MODKEY,        XKB_KEY_Left,              resizesplit,   { .i = -50 } }, /* per mille */
	{ MODKEY,        XKB_KEY_Right,             resizesplit,   { .i = +50 } },
	{ MODKEY,        XKB_KEY_Up,                resizesplit,   { .i = -50 } },
	{ MODKEY,        XKB_KEY_Down,              resizesplit,   { .i = +50 } },
	{ MODKEY,        XKB_KEY_c,                 spawn,         SHCMD(CAFFEINE) },
	{ MODKEY,        XKB_KEY_t,                 focusorspawn,  { .v = termcmd } },
	{ MODKEY,        XKB_KEY_e,                 focusorspawn,  { .v = editcmd } },
	{ MODKEY,        XKB_KEY_w,                 focusorspawn,  { .v = wwwcmd } },
	{ MODKEY|CTRL,   XKB_KEY_t,                 launch,        { .v = termcmd + 1 } },
	{ MODKEY|CTRL,   XKB_KEY_e,                 launch,        { .v = editcmd + 1 } },
	{ MODKEY|CTRL,   XKB_KEY_w,                 launch,        { .v = wwwcmd + 1 } },
	{ MODKEY|SHIFT,  XKB_KEY_p,                 displayoff,    { 0 } },
	{ MODKEY|SHIFT,  XKB_KEY_3,                 spawn,         SHOT("grim") },
	{ MODKEY|SHIFT,  XKB_KEY_4,                 spawn,         SHOT("g=$(slurp) && grim -g \"$g\"") },
	{ 0,             XKB_KEY_Print,             spawn,         SHOT("grim") },
	{ LOCKED, XKB_KEY_XF86AudioRaiseVolume,  spawn, { .v = volup } },
	{ LOCKED, XKB_KEY_XF86AudioLowerVolume,  spawn, { .v = voldown } },
	{ LOCKED, XKB_KEY_XF86AudioMute,         spawn, SHCMD("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle") },
	{ LOCKED, XKB_KEY_XF86AudioMicMute,      spawn, SHCMD("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle") },
	{ LOCKED, XKB_KEY_XF86MonBrightnessUp,   spawn, { .v = brightup } },
	{ LOCKED, XKB_KEY_XF86MonBrightnessDown, spawn, { .v = brightdown } },
	{ LOCKED, XKB_KEY_XF86KbdBrightnessUp,   spawn, SHCMD("brightnessctl -q -d '*::kbd_backlight' set 10%+") },
	{ LOCKED, XKB_KEY_XF86KbdBrightnessDown, spawn, SHCMD("brightnessctl -q -d '*::kbd_backlight' set 10%-") },
	WS(XKB_KEY_1, 0), WS(XKB_KEY_2, 1), WS(XKB_KEY_3, 2), WS(XKB_KEY_4, 3),
	{ MODKEY|CTRL,   XKB_KEY_BackSpace,         menu,          { .v = powermenu } },
};
