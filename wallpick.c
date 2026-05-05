/* See LICENSE file for copyright and license details. */

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xresource.h>
#include <X11/keysym.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdarg.h>

/* appearance */
enum { ColBg, ColBorderSel, ColLast };

#define LENGTH(x)       (sizeof(x) / sizeof((x)[0]))

#include "config.h"

typedef struct {
	char *path;
	char *name;
	Pixmap thumb;
} Image;

static Display *dpy;
static Window win;
static GC gc;
static int screen;
static Visual *visual;
static unsigned int depth;
static Atom wm_delete_window;

static Image *images = NULL;
static int num_images = 0;
static int sel = -1;
static int loading_idx = 0;

static int win_w, win_h;
static int cols, rows;
static int scroll_y = 0, content_h;
static int running = 1;

static void
die(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fprintf(stderr, "\n");
	exit(1);
}

static void
load_xresources(void)
{
	char *xrm;
	XrmDatabase db;
	XrmInitialize();
	if ((xrm = XResourceManagerString(dpy)) && (db = XrmGetStringDatabase(xrm))) {
		struct { const char *name; const char **val; } tbl[] = {
			{ "wallpick.background",     &colors[ColBg] },
			{ "wallpick.borderSelected", &colors[ColBorderSel] },
		};
		char *type;
		XrmValue v;
		for (int i = 0; i < LENGTH(tbl); i++) {
			if (XrmGetResource(db, tbl[i].name, "String", &type, &v) == True
			    && type && !strcmp(type, "String"))
				*tbl[i].val = strdup(v.addr);
		}
		XrmDestroyDatabase(db);
	}
}

static int
popcount(unsigned long x)
{
	int n = 0;
	while (x) {
		n += x & 1;
		x >>= 1;
	}
	return n;
}

static unsigned long
xcolor(const char *hex)
{
	unsigned int r, g, b;
	if (hex[0] == '#')
		sscanf(hex + 1, "%02x%02x%02x", &r, &g, &b);
	else
		sscanf(hex, "%02x%02x%02x", &r, &g, &b);
	return (r << 16) | (g << 8) | b;
}

static unsigned long
pack_pixel(unsigned char r, unsigned char g, unsigned char b)
{
	if (visual->class != TrueColor)
		return 0;
	int rs = ffs(visual->red_mask) - 1;
	int gs = ffs(visual->green_mask) - 1;
	int bs = ffs(visual->blue_mask) - 1;
	int rw = popcount(visual->red_mask);
	int gw = popcount(visual->green_mask);
	int bw = popcount(visual->blue_mask);
	return ((unsigned long)r * ((1UL << rw) - 1) / 255) << rs
	     | ((unsigned long)g * ((1UL << gw) - 1) / 255) << gs
	     | ((unsigned long)b * ((1UL << bw) - 1) / 255) << bs;
}

static int
str_ends_with(const char *str, const char *suffix)
{
	size_t sl = strlen(str), sufl = strlen(suffix);
	return sl >= sufl && !strcmp(str + sl - sufl, suffix);
}

static int
is_image(const char *name)
{
	for (int i = 0; i < (int)(sizeof(exts) / sizeof(exts[0])); i++)
		if (str_ends_with(name, exts[i]))
			return 1;
	return 0;
}

static int
name_cmp(const void *a, const void *b)
{
	return strcmp(((const Image *)a)->name, ((const Image *)b)->name);
}

static void
scan_dir(const char *dir)
{
	DIR *d = opendir(dir);
	if (!d)
		die("wallpick: cannot open directory '%s'", dir);
	struct dirent *e;
	int cap = 0;
	while ((e = readdir(d)) != NULL) {
		if (!is_image(e->d_name))
			continue;
		if (num_images >= cap) {
			cap = cap ? cap * 2 : 64;
			images = realloc(images, cap * sizeof(Image));
		}
		struct stat st;
		char *full = malloc(strlen(dir) + strlen(e->d_name) + 2);
		sprintf(full, "%s/%s", dir, e->d_name);
		if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
			images[num_images].path = full;
			images[num_images].name = strdup(e->d_name);
			images[num_images].thumb = None;
			num_images++;
		} else {
			free(full);
		}
	}
	closedir(d);
	qsort(images, num_images, sizeof(Image), name_cmp);
}

static unsigned char *
resize_bilinear(unsigned char *data, int w, int h, int tw, int th)
{
	unsigned char *out = malloc(tw * th * 4);
	float xr = (float)(w - 1) / (tw - 1);
	float yr = (float)(h - 1) / (th - 1);
	for (int y = 0; y < th; y++) {
		float sy = y * yr;
		int iy = (int)sy;
		float dy = sy - iy;
		int iy1 = iy + 1 < h ? iy + 1 : h - 1;
		for (int x = 0; x < tw; x++) {
			float sx = x * xr;
			int ix = (int)sx;
			float dx = sx - ix;
			int ix1 = ix + 1 < w ? ix + 1 : w - 1;
			for (int c = 0; c < 4; c++) {
				float v = (1 - dy) * ((1 - dx) * data[(iy * w + ix) * 4 + c]
				         + dx * data[(iy * w + ix1) * 4 + c])
				         + dy * ((1 - dx) * data[(iy1 * w + ix) * 4 + c]
				         + dx * data[(iy1 * w + ix1) * 4 + c]);
				out[(y * tw + x) * 4 + c] = (unsigned char)(v + 0.5f);
			}
		}
	}
	return out;
}

static unsigned char *
crop_center(unsigned char *src, int sw, int sh, int tw, int th)
{
	int ox = (sw - tw) / 2;
	int oy = (sh - th) / 2;
	if (ox < 0) ox = 0;
	if (oy < 0) oy = 0;
	if (ox + tw > sw) ox = sw - tw;
	if (oy + th > sh) oy = sh - th;
	unsigned char *out = malloc(tw * th * 4);
	for (int y = 0; y < th; y++)
		memcpy(out + y * tw * 4, src + (y + oy) * sw * 4 + ox * 4, tw * 4);
	return out;
}

static Pixmap
make_thumb(const char *path)
{
	int w, h, n;
	unsigned char *data = stbi_load(path, &w, &h, &n, 4);
	if (!data)
		return None;

	float scale = (float)THUMB_W / w > (float)THUMB_H / h
	              ? (float)THUMB_W / w : (float)THUMB_H / h;
	int sw = (int)(w * scale + 0.5f);
	int sh = (int)(h * scale + 0.5f);

	unsigned char *scaled = resize_bilinear(data, w, h, sw, sh);
	stbi_image_free(data);
	if (!scaled)
		return None;

	unsigned char *thumb = crop_center(scaled, sw, sh, THUMB_W, THUMB_H);
	free(scaled);
	if (!thumb)
		return None;

	XImage *xi = XCreateImage(dpy, visual, depth, ZPixmap, 0, NULL,
	                          THUMB_W, THUMB_H, 32, 0);
	if (!xi) {
		free(thumb);
		return None;
	}
	xi->data = malloc(xi->bytes_per_line * xi->height);

	for (int y = 0; y < THUMB_H; y++)
		for (int x = 0; x < THUMB_W; x++) {
			int off = (y * THUMB_W + x) * 4;
			XPutPixel(xi, x, y, pack_pixel(thumb[off],
				thumb[off + 1], thumb[off + 2]));
		}

	free(thumb);
	Pixmap pix = XCreatePixmap(dpy, win, THUMB_W, THUMB_H, depth);
	XPutImage(dpy, pix, gc, xi, 0, 0, 0, 0, THUMB_W, THUMB_H);
	XDestroyImage(xi);
	return pix;
}

static void
load_next_thumb(void)
{
	if (loading_idx >= num_images)
		return;
	images[loading_idx].thumb = make_thumb(images[loading_idx].path);
	if (images[loading_idx].thumb == None)
		fprintf(stderr, "wallpick: failed to load '%s'\n",
		        images[loading_idx].name);
	loading_idx++;
}

static void
calc_layout(void)
{
	int cell = THUMB_W + BORDER_W * 2 + PADDING;
	cols = (win_w - PADDING) / cell;
	if (cols < 1) cols = 1;
	rows = (num_images + cols - 1) / cols;
	content_h = rows * (THUMB_H + BORDER_W * 2 + PADDING) + PADDING;
	if (scroll_y > content_h - win_h)
		scroll_y = content_h - win_h > 0 ? content_h - win_h : 0;
	if (scroll_y < 0) scroll_y = 0;
}

static int
thumb_x(int col)
{
	return PADDING + col * (THUMB_W + BORDER_W * 2 + PADDING);
}

static int
thumb_y(int row)
{
	return PADDING + row * (THUMB_H + BORDER_W * 2 + PADDING);
}

static void
draw(void)
{
	unsigned long bg = xcolor(colors[ColBg]);
	unsigned long selcol = xcolor(colors[ColBorderSel]);

	XSetForeground(dpy, gc, bg);
	XFillRectangle(dpy, win, gc, 0, 0, win_w, win_h);

	for (int i = 0; i < num_images; i++) {
		if (images[i].thumb == None) continue;
		int row = i / cols;
		int col = i % cols;
		int x = thumb_x(col);
		int y = thumb_y(row) - scroll_y;
		if (y + THUMB_H + BORDER_W * 2 < 0 || y > win_h)
			continue;

		if (i == sel) {
			XSetForeground(dpy, gc, selcol);
			XFillRectangle(dpy, win, gc, x - BORDER_W, y - BORDER_W,
			               THUMB_W + BORDER_W * 2,
			               THUMB_H + BORDER_W * 2);
		}

		XCopyArea(dpy, images[i].thumb, win, gc, 0, 0,
		          THUMB_W, THUMB_H, x, y);

		if (i != sel) {
			XSetForeground(dpy, gc, bg);
			XDrawRectangle(dpy, win, gc, x - 1, y - 1,
			               THUMB_W + 1, THUMB_H + 1);
		}
	}
	XFlush(dpy);
}

static void
select_image(int idx)
{
	if (idx < 0) idx = 0;
	if (idx >= num_images) idx = num_images - 1;
	if (idx == sel) return;
	sel = idx;

	int row = idx / cols;
	int y0 = thumb_y(row) - BORDER_W - PADDING;
	int y1 = y0 + THUMB_H + BORDER_W * 2 + PADDING * 2;
	if (y0 < scroll_y)
		scroll_y = y0;
	else if (y1 > scroll_y + win_h)
		scroll_y = y1 - win_h;
	if (scroll_y < 0) scroll_y = 0;
	if (content_h < win_h) scroll_y = 0;

	draw();
}

static void
confirm(void)
{
	if (sel >= 0 && sel < num_images)
		printf("%s\n", images[sel].path);
	running = 0;
}

static void
handle(XEvent *ev)
{
	switch (ev->type) {
	case Expose:
		if (ev->xexpose.count == 0) draw();
		break;
	case ConfigureNotify:
		win_w = ev->xconfigure.width;
		win_h = ev->xconfigure.height;
		calc_layout();
		draw();
		break;
	case ButtonPress: {
		if (ev->xbutton.button == Button4) {
			scroll_y -= SCROLL_STEP;
			calc_layout();
			draw();
			break;
		}
		if (ev->xbutton.button == Button5) {
			scroll_y += SCROLL_STEP;
			calc_layout();
			draw();
			break;
		}
		int mx = ev->xbutton.x;
		int my = ev->xbutton.y + scroll_y;
		for (int i = 0; i < num_images; i++) {
			int row = i / cols, col = i % cols;
			int x = thumb_x(col), y = thumb_y(row);
			if (mx >= x - BORDER_W && mx < x + THUMB_W + BORDER_W &&
			    my >= y - BORDER_W && my < y + THUMB_H + BORDER_W) {
				if (i == sel)
					confirm();
				else
					select_image(i);
				break;
			}
		}
		break;
	}
	case KeyPress: {
		KeySym ks = XLookupKeysym(&ev->xkey, 0);
		switch (ks) {
		case XK_Left:   select_image(sel - 1); break;
		case XK_Right:  select_image(sel + 1); break;
		case XK_Up:     select_image(sel - cols); break;
		case XK_Down:   select_image(sel + cols); break;
		case XK_Return: case XK_KP_Enter: confirm(); break;
		case XK_Escape: sel = -1; running = 0; break;
		default: break;
		}
		break;
	}
	case ClientMessage:
		if ((Atom)ev->xclient.data.l[0] == wm_delete_window) {
			sel = -1;
			running = 0;
		}
		break;
	}
}

static void
run(void)
{
	XSelectInput(dpy, win, ExposureMask | ButtonPressMask |
	                      KeyPressMask | StructureNotifyMask);
	XMapWindow(dpy, win);

	wm_delete_window = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(dpy, win, &wm_delete_window, 1);

	while (running) {
		while (XPending(dpy)) {
			XEvent ev;
			XNextEvent(dpy, &ev);
			handle(&ev);
		}
		if (loading_idx < num_images) {
			load_next_thumb();
			draw();
		} else {
			XEvent ev;
			XNextEvent(dpy, &ev);
			handle(&ev);
		}
	}
}

static void
usage(void)
{
	die("usage: wallpick [-v] <directory>");
}

int
main(int argc, char *argv[])
{
	if (argc == 2 && !strcmp(argv[1], "-v"))
		fprintf(stderr, "wallpick-"VERSION"\n"), exit(0);
	if (argc != 2)
		usage();

	if (!(dpy = XOpenDisplay(NULL)))
		die("wallpick: cannot open display");
	screen = DefaultScreen(dpy);
	load_xresources();
	visual = DefaultVisual(dpy, screen);
	depth = DefaultDepth(dpy, screen);
	win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen),
	                          0, 0, WIN_W, WIN_H, 0,
	                          BlackPixel(dpy, screen),
	                          BlackPixel(dpy, screen));
	gc = XCreateGC(dpy, win, 0, NULL);

	XSizeHints *sh = XAllocSizeHints();
	sh->flags = PMinSize | PSize;
	sh->width = WIN_W; sh->height = WIN_H;
	sh->min_width = 300; sh->min_height = 200;
	XSetWMNormalHints(dpy, win, sh);
	XFree(sh);

	XClassHint ch = { "wallpick", "wallpick" };
	XSetClassHint(dpy, win, &ch);
	XStoreName(dpy, win, "wallpick");

	win_w = WIN_W; win_h = WIN_H;

	scan_dir(argv[1]);
	if (num_images == 0)
		die("wallpick: no images found in '%s'", argv[1]);
	sel = 0;
	calc_layout();
	run();

	for (int i = 0; i < num_images; i++) {
		if (images[i].thumb != None)
			XFreePixmap(dpy, images[i].thumb);
		free(images[i].path);
		free(images[i].name);
	}
	free(images);
	XFreeGC(dpy, gc);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
	return sel >= 0 ? 0 : 1;
}
