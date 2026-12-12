static const int barwidth          = 48; /* bar width, logical px */
static const int barpad            = 8; /* bar padding, logical px */
static const char *barfonts[]      = { "monospace:size=11:weight=bold" };
static const char *fonts[]         = { "monospace:size=11:weight=bold" }; /* alt-tab switcher */
static const uint32_t barbg        = 0x000000ff;
static const uint32_t barfg        = 0xbbbbbbff;
static const uint32_t statusfg     = 0xffffffff; /* clock, battery */
static const uint32_t selbg        = 0x7c3aedff; /* current workspace */
static const uint32_t selfg        = 0xffffffff;
static const char *clockfmt[]      = { "%H:%M", "%d/%m" }; /* one line each */
static const char *battery         = "BAT0"; /* /sys/class/power_supply/ */
static const char *batcharging     = "+"; /* after the % when not discharging */
static const int bathide           = 95; /* hide above this % when not discharging */
static const BatColor batcolors[]  = {
	/* below %, fg, bg. first match wins, else statusfg on barbg */
	{ 25, 0xffffffff, 0x8b0000ff },
	{ 51, 0xffff00ff, 0x000000ff },
};
static const int switcherwidth     = 640; /* alt-tab list width, logical px */
static const char *wsnames[]       = { "1", "2", "3", "4", "5", "6", "7", "8", "9" };
/* monitors: name, scale (0 = guess from physical size). first match wins */
static const MonitorRule monrules[] = {
	/* { "eDP-1", 1.75 }, */
	{ NULL, 0 },
};
/* keyboard: NULL fields fall back to XKB_DEFAULT_* environment variables */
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
static const double swipethresh    = 100; /* distance before a swipe acts */
static const int swipenatural      = 1; /* content follows fingers */

#define MODKEY WLR_MODIFIER_LOGO
#define ALT    WLR_MODIFIER_ALT
#define CTRL   WLR_MODIFIER_CTRL
#define SHIFT  WLR_MODIFIER_SHIFT
#define SHCMD(cmd) { .v = (const char *[]){ "/bin/sh", "-c", cmd, NULL } }
#define SHOT(cmd) SHCMD("d=${XDG_PICTURES_DIR:-$HOME/img}/scrot; mkdir -p \"$d\"; " \
	"f=\"$d/$(date +%F-%H%M%S).png\"; " cmd " \"$f\" && wl-copy -t image/png <\"$f\"")
#define LOCKCMD "waylock -fork-on-lock -init-color 0x000000 -input-color 0x7c3aed -fail-color 0xcc0000"
#define MENUARGS "-i -f 'monospace bold 13' -N 000000 -n bbbbbb -M 7c3aed -m ffffff -S 7c3aed -s ffffff"
#define WS(KEY, N) \
	{ MODKEY,      KEY, view, { .i = N } }, \
	{ MODKEY|CTRL, KEY, tag,  { .i = N } }

/* focusorspawn: first element is the app_id to match, the rest is argv */
static const char *termcmd[] = { "foot",      "foot",      NULL };
static const char *editcmd[] = { "emacs",     "emacs",     NULL };
static const char *wwwcmd[]  = { "librewolf", "librewolf", NULL };

/* commands run at startup, via /bin/sh -c */
static const char *autostart[] = {
	"wl-paste --watch cliphist store",
	"wlsunset -S 09:00 -s 17:00 -T 6000 -t 3500",
	/* dim at 90s, off at 3m, lock at 5m, suspend at 15m */
	"swayidle -w timeout 90 'brightnessctl -q -s set 1%' resume 'brightnessctl -q -r' "
		"timeout 180 'pkill -USR1 -x moonchild' "
		"timeout 300 '" LOCKCMD "' timeout 900 'systemctl suspend' before-sleep '" LOCKCMD "'",
	NULL,
};

/* bindings with no modifier (media keys) also work on the lock screen */
static const Key keys[] = {
	/* modifier      key                        function       argument */
	{ ALT,           XKB_KEY_Tab,               cycle,         { .i = +1 } },
	{ ALT|SHIFT,     XKB_KEY_Tab,               cycle,         { .i = -1 } },
	{ MODKEY,        XKB_KEY_l,                 focusstep,     { .i = +1 } },
	{ MODKEY,        XKB_KEY_h,                 focusstep,     { .i = -1 } },
	{ MODKEY|CTRL,   XKB_KEY_l,                 movestep,      { .i = +1 } },
	{ MODKEY|CTRL,   XKB_KEY_h,                 movestep,      { .i = -1 } },
	{ MODKEY,        XKB_KEY_j,                 wsstep,        { .i = +1 } },
	{ MODKEY,        XKB_KEY_k,                 wsstep,        { .i = -1 } },
	{ MODKEY,        XKB_KEY_Tab,               wsstep,        { .i = 0 } }, /* previous */
	{ MODKEY,        XKB_KEY_space,             spawn,         SHCMD("wmenu-run " MENUARGS) },
	{ MODKEY,        XKB_KEY_v,                 spawn,         SHCMD("cliphist list | wmenu -l 10 -p clipboard " MENUARGS " | cliphist decode | wl-copy") },
	{ MODKEY|ALT,    XKB_KEY_l,                 spawn,         SHCMD(LOCKCMD) },
	{ MODKEY,        XKB_KEY_q,                 killclient,    { 0 } },
	{ MODKEY,        XKB_KEY_f,                 togglefullscreen, { 0 } },
	{ MODKEY,        XKB_KEY_s,                 togglesplit,   { 0 } },
	{ MODKEY,        XKB_KEY_c,                 caffeinate,    { 0 } },
	{ MODKEY,        XKB_KEY_t,                 focusorspawn,  { .v = termcmd } },
	{ MODKEY,        XKB_KEY_e,                 focusorspawn,  { .v = editcmd } },
	{ MODKEY,        XKB_KEY_w,                 focusorspawn,  { .v = wwwcmd } },
	{ MODKEY|CTRL,   XKB_KEY_t,                 spawn,         { .v = termcmd + 1 } },
	{ MODKEY|CTRL,   XKB_KEY_e,                 spawn,         { .v = editcmd + 1 } },
	{ MODKEY|CTRL,   XKB_KEY_w,                 spawn,         { .v = wwwcmd + 1 } },
	{ MODKEY|SHIFT,  XKB_KEY_p,                 displayoff,    { 0 } },
	{ MODKEY|SHIFT,  XKB_KEY_3,                 spawn,         SHOT("grim") },
	{ MODKEY|SHIFT,  XKB_KEY_4,                 spawn,         SHOT("g=$(slurp) && grim -g \"$g\"") },
	{ 0,             XKB_KEY_Print,             spawn,         SHOT("grim") },
	{ 0, XKB_KEY_XF86AudioRaiseVolume,  spawn, SHCMD("wpctl set-volume -l 1 @DEFAULT_AUDIO_SINK@ 5%+") },
	{ 0, XKB_KEY_XF86AudioLowerVolume,  spawn, SHCMD("wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%-") },
	{ 0, XKB_KEY_XF86AudioMute,         spawn, SHCMD("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle") },
	{ 0, XKB_KEY_XF86AudioMicMute,      spawn, SHCMD("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle") },
	{ 0, XKB_KEY_XF86MonBrightnessUp,   spawn, SHCMD("brightnessctl -q set 5%+") },
	{ 0, XKB_KEY_XF86MonBrightnessDown, spawn, SHCMD("brightnessctl -q set 5%-") },
	{ 0, XKB_KEY_XF86KbdBrightnessUp,   spawn, SHCMD("brightnessctl -q -d '*::kbd_backlight' set 10%+") },
	{ 0, XKB_KEY_XF86KbdBrightnessDown, spawn, SHCMD("brightnessctl -q -d '*::kbd_backlight' set 10%-") },
	WS(XKB_KEY_1, 0), WS(XKB_KEY_2, 1), WS(XKB_KEY_3, 2),
	WS(XKB_KEY_4, 3), WS(XKB_KEY_5, 4), WS(XKB_KEY_6, 5),
	WS(XKB_KEY_7, 6), WS(XKB_KEY_8, 7), WS(XKB_KEY_9, 8),
	{ MODKEY|CTRL,   XKB_KEY_BackSpace,         quit,          { 0 } },
};
