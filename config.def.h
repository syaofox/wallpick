/* See LICENSE file for copyright and license details. */

/* appearance */
static const char *colors[ColLast] = {
	"#222222",   /* background */
	"#005577",   /* selected border */
};

/* layout */
#define THUMB_W         200
#define THUMB_H         150
#define PADDING         10
#define BORDER_W        3
#define WIN_W           900
#define WIN_H           600
#define SCROLL_STEP     40

/* supported image extensions */
static const char *exts[] = {
	".jpg", ".jpeg", ".png", ".bmp", ".gif", ".webp", ".tga"
};
