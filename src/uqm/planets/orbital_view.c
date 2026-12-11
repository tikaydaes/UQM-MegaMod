/*
 *  Precursor Orbital Mechanics Renderer, Textured Planets/Shadows/Eclipses,
 *  Authentic Vector Precursor Flagship, Alien/Station Icons, Minimap & Mouse
 */

#include "orbital_view.h"
#include "flagship_vector.h"
#include "starbase_3d.h"
#include "../colors.h"
#include "../controls.h"
#include "../globdata.h"
#include "../setup.h"
#include "../sis.h"
#include "../units.h"
#include "options.h"
#include "libs/gfxlib.h"
#include "libs/graphics/gfx_common.h"
#include "libs/graphics/context.h"
#include "libs/inplib.h"

#include SDL_INCLUDE(SDL.h)

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Extern IP frames already loaded by solarsys.c */
extern FRAME SunFrame;
extern FRAME OrbitalShield;
extern FRAME SpaceJunkFrame;

/* Helper from input.c for direct mouse canvas mapping regardless of optMouseInput */
extern POINT ScaleCanvas (void);

ORBITAL_VIEW_STATE OrbitalView;

static int hovered_body = ORBITAL_TARGET_NONE;
static BOOLEAN prev_mouse_left = FALSE;
static BOOLEAN prev_mouse_right = FALSE;
static BOOLEAN saved_bridge_view = FALSE;

static double
clampd (double v, double lo, double hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

static void
formatLagrangeLabel (int lidx, char *buf, size_t sz)
{
	if (!buf || sz == 0)
		return;
	if (lidx >= 0 && lidx < OrbitalSys.num_lagrange)
	{
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[lidx];
		int kind = (lp->kind == 1 || lp->kind == 2 || lp->kind == 4 || lp->kind == 5)
				? (int)lp->kind : 1;
		if (lp->body_b >= 1 && lp->body_b < OrbitalSys.num_bodies
				&& OrbitalSys.bodies[lp->body_b].label[0] != '\0')
		{
			snprintf (buf, sz, "%s L%d", OrbitalSys.bodies[lp->body_b].label, kind);
			return;
		}
		snprintf (buf, sz, "L%d", kind);
		return;
	}
	snprintf (buf, sz, "LAGRANGE");
}

static BOOLEAN
getSelectedTargetPosAndLabel (double *out_x, double *out_y,
		char *label_buf, size_t label_sz)
{
	int tgt = OrbitalSys.selected_target;
	if (tgt >= 0 && tgt < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *tb = &OrbitalSys.bodies[tgt];
		*out_x = tb->x;
		*out_y = tb->y;
		if (label_buf && label_sz > 0)
			snprintf (label_buf, label_sz, "%s", tb->label);
		return TRUE;
	}
	if (ORBITAL_TARGET_IS_LAGRANGE (tgt))
	{
		int lidx = ORBITAL_TARGET_LAGRANGE_IDX (tgt);
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[lidx];
		*out_x = lp->x;
		*out_y = lp->y;
		if (label_buf && label_sz > 0)
			formatLagrangeLabel (lidx, label_buf, label_sz);
		return TRUE;
	}
	return FALSE;
}

/* Three-regime dynamic camera zoom (SD pixels per OU; x4 in 4x HD):
 * 1. Deep interplanetary space: zooms WAY out (down to 0.022 SD px/OU, ~10,300 OU
 *    across!) automatically framing the nearest planet(s) from far away.
 * 2. Planetary neighborhood (NOT locked in orbit): smoothly zooms in to ~0.135-0.165
 *    SD px/OU (~1,450-1,800 OU across) so the planet AND all its moons stay in view.
 * 3. Locked in Orbit (ORBITAL_MODE_ORBIT_LOCK ONLY): zooms all the way in to
 *    0.50-0.64 SD px/OU right above the colossal native-HD planet surface! */
#define ORBITAL_ZOOM_MIN_SD         0.022
#define ORBITAL_ZOOM_APPROACH_SD    0.165
#define ORBITAL_ZOOM_MAX_SD         0.64
#define ORBITAL_ZOOM_CLOSEUP_MAX_SD 12.0   /* Extreme ship close-up zoom (SD px/OU) */

static double
fullSystemZoomSD (void)
{
	double half_min_sd = (double)((SIS_SCREEN_WIDTH < SIS_SCREEN_HEIGHT)
			? SIS_SCREEN_WIDTH : SIS_SCREEN_HEIGHT)
			/ (double)RES_SCALE (1) * 0.5;
	double z = half_min_sd / (ORBITAL_SYSTEM_RADIUS * 1.08);
	if (z < 0.0015)
		z = 0.0015;
	return z;
}

double
OrbitalView_MaxPixelsPerOU (void)
{
	return ORBITAL_ZOOM_MAX_SD * (double)RES_SCALE (1);
}

double
OrbitalView_PixelsPerOU (void)
{
	double z = (OrbitalView.cam_zoom > 0.0005) ? OrbitalView.cam_zoom : fullSystemZoomSD ();
	return z * (double)RES_SCALE (1);
}

static void
computeAdaptiveCamera (double *out_zoom, double *out_cx, double *out_cy)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double half_min_sd = (double)((SIS_SCREEN_WIDTH < SIS_SCREEN_HEIGHT)
			? SIS_SCREEN_WIDTH : SIS_SCREEN_HEIGHT)
			/ (double)RES_SCALE (1) * 0.5;
	double nearest_major_d = 1e9;
	int nearest_major_idx = -1;
	int i;

	*out_cx = fs->x;
	*out_cy = fs->y;

	/* Regime 3: ONLY when locked into orbit, zoom right in above the star/planet/moon */
	if (fs->mode == ORBITAL_MODE_ORBIT_LOCK
			&& fs->orbit_lock_body >= 0
			&& fs->orbit_lock_body < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *lb = &OrbitalSys.bodies[fs->orbit_lock_body];
		if (lb->kind == ORBITAL_BODY_STAR)
			*out_zoom = 0.34;
		else if (lb->is_gas_giant)
			*out_zoom = 0.50;
		else if (lb->kind == ORBITAL_BODY_MOON)
			*out_zoom = 0.64;
		else
			*out_zoom = 0.58;

		/* Frame the Flagship flying right above the towering body curvature */
		*out_cx = fs->x * 0.64 + lb->x * 0.36;
		*out_cy = fs->y * 0.64 + lb->y * 0.36;
		return;
	}

	/* Find nearest major body (planet or star) so we can see it from far away */
	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double d;
		if (b->kind == ORBITAL_BODY_MOON)
			continue;
		d = hypot (fs->x - b->x, fs->y - b->y);
		if (d < nearest_major_d)
		{
			nearest_major_d = d;
			nearest_major_idx = i;
		}
	}

	/* Regime 1 & 2: Smoothly frame nearest planet from far away, capping at
	 * planetary-system neighborhood zoom so moons/stations remain clearly visible
	 * whenever we are NOT locked in orbit. */
	{
		double max_free_zoom = ORBITAL_ZOOM_APPROACH_SD;
		double fit_span = nearest_major_d * 1.32 + 240.0;
		double z_target;

		/* If the nearest planet has moons, ensure the local neighborhood zoom
		 * stays wide enough to display its entire moon system comfortably. */
		if (nearest_major_idx >= 1)
		{
			double max_moon_r = 0.0;
			for (i = 1; i < OrbitalSys.num_bodies; ++i)
			{
				if (OrbitalSys.bodies[i].parent_index == nearest_major_idx
						&& OrbitalSys.bodies[i].orbit_dist > max_moon_r)
					max_moon_r = OrbitalSys.bodies[i].orbit_dist;
			}
			if (max_moon_r > 0.0)
			{
				double moon_fit = half_min_sd / (max_moon_r * 1.18);
				if (moon_fit < max_free_zoom)
					max_free_zoom = moon_fit;
				if (max_free_zoom < 0.095)
					max_free_zoom = 0.095;
			}
		}

		z_target = half_min_sd / (fit_span > 1.0 ? fit_span : 1.0);
		if (z_target < ORBITAL_ZOOM_MIN_SD)
			z_target = ORBITAL_ZOOM_MIN_SD;
		if (z_target > max_free_zoom)
			z_target = max_free_zoom;

		*out_zoom = z_target;
	}
}

static void
computeDesiredCamera (double *out_zoom, double *out_cx, double *out_cy)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double z_full = fullSystemZoomSD ();
	double z_mod = (OrbitalView.zoom_mod > 1e-6) ? OrbitalView.zoom_mod : 1.0;
	double base_z, cx, cy, z_final;

	computeAdaptiveCamera (&base_z, &cx, &cy);
	z_final = base_z * z_mod;
	if (z_final < z_full)
		z_final = z_full;
	if (z_final > ORBITAL_ZOOM_CLOSEUP_MAX_SD)
		z_final = ORBITAL_ZOOM_CLOSEUP_MAX_SD;

	/* When zoomed far in beyond normal orbit lock, center cleanly on the Flagship */
	if (z_final > ORBITAL_ZOOM_MAX_SD * 1.15)
	{
		double w_ship = log (z_final / (ORBITAL_ZOOM_MAX_SD * 1.15))
				/ log (2.2 / (ORBITAL_ZOOM_MAX_SD * 1.15));
		if (w_ship < 0.0) w_ship = 0.0;
		if (w_ship > 1.0) w_ship = 1.0;
		cx += (fs->x - cx) * w_ship;
		cy += (fs->y - cy) * w_ship;
	}
	/* When zoomed far out toward full solar-system view, pan smoothly toward system center
	 * so the entire solar system and outer Jump rim fit cleanly inside the viewport. */
	else if (z_final < 0.009)
	{
		double w_sys = log (0.009 / z_final) / log (0.009 / z_full);
		if (w_sys < 0.0) w_sys = 0.0;
		if (w_sys > 1.0) w_sys = 1.0;
		cx *= (1.0 - w_sys);
		cy *= (1.0 - w_sys);
	}

	*out_zoom = z_final;
	*out_cx = cx;
	*out_cy = cy;
}

void
OrbitalView_Init (void)
{
	double z, cx, cy;
	memset (&OrbitalView, 0, sizeof (OrbitalView));
	OrbitalView.zoom_mod = 1.0;
	computeDesiredCamera (&z, &cx, &cy);
	OrbitalView.cam_x = cx;
	OrbitalView.cam_y = cy;
	OrbitalView.cam_zoom = z;
	OrbitalView.map_cx = 0.0;
	OrbitalView.map_cy = 0.0;
	OrbitalView.map_radius = ORBITAL_SYSTEM_RADIUS * 1.06;
	OrbitalView.full_map_open = FALSE;
	OrbitalView.map_hidden = FALSE;
	OrbitalView.map_cycle_step = 0;
	OrbitalView.bridge_view = saved_bridge_view;
	OrbitalView.bridge_roll = 0.0;
	OrbitalView.frame_tick = 0;
	hovered_body = ORBITAL_TARGET_NONE;
	prev_mouse_left = FALSE;
	prev_mouse_right = FALSE;
}

void
OrbitalView_ToggleBridgeView (void)
{
	OrbitalView.bridge_view = (BOOLEAN)!OrbitalView.bridge_view;
	saved_bridge_view = OrbitalView.bridge_view;
	OrbitalView.bridge_roll = 0.0;
}

void
OrbitalView_AdjustZoom (double factor)
{
	double base_z, cx, cy;
	double z_full = fullSystemZoomSD ();
	double min_mod, max_mod;

	if (!OrbitalSys.initialized || factor <= 0.0)
		return;

	if (OrbitalView.zoom_mod <= 1e-6)
		OrbitalView.zoom_mod = 1.0;

	computeAdaptiveCamera (&base_z, &cx, &cy);
	if (base_z < 1e-6)
		base_z = ORBITAL_ZOOM_MIN_SD;

	min_mod = z_full / base_z;
	max_mod = ORBITAL_ZOOM_CLOSEUP_MAX_SD / base_z;
	OrbitalView.zoom_mod *= factor;
	if (OrbitalView.zoom_mod < min_mod)
		OrbitalView.zoom_mod = min_mod;
	if (OrbitalView.zoom_mod > max_mod)
		OrbitalView.zoom_mod = max_mod;
}

void
OrbitalView_ResetZoom (void)
{
	OrbitalView.zoom_mod = 1.0;
}

void
OrbitalView_ToggleFullMap (void)
{
	/* M cycles: Mini (0) -> Max (1) -> Mini (2) -> Off (3) -> Mini (0) -> ... */
	OrbitalView.map_cycle_step = (OrbitalView.map_cycle_step + 1) & 3;
	OrbitalView.full_map_open = (BOOLEAN)(OrbitalView.map_cycle_step == 1);
	OrbitalView.map_hidden = (BOOLEAN)(OrbitalView.map_cycle_step == 3);
}

void
OrbitalView_WorldToScreen (double wx, double wy, int *sx, int *sy)
{
	double scale = OrbitalView_PixelsPerOU ();
	double half_w = (double)SIS_SCREEN_WIDTH * 0.5;
	double half_h = (double)SIS_SCREEN_HEIGHT * 0.5;

	*sx = (int)floor (half_w + (wx - OrbitalView.cam_x) * scale + 0.5);
	*sy = (int)floor (half_h + (wy - OrbitalView.cam_y) * scale + 0.5);
}

void
OrbitalView_ScreenToWorld (int sx, int sy, double *wx, double *wy)
{
	double scale = OrbitalView_PixelsPerOU ();
	double half_w = (double)SIS_SCREEN_WIDTH * 0.5;
	double half_h = (double)SIS_SCREEN_HEIGHT * 0.5;

	*wx = OrbitalView.cam_x + ((double)sx - half_w) / scale;
	*wy = OrbitalView.cam_y + ((double)sy - half_h) / scale;
}

/* ============================================================================
 * Clipped 2D Vector Primitives (overflow-safe)
 * ============================================================================ */

static int
outcode (double x, double y, double x0, double y0, double x1, double y1)
{
	int c = 0;
	if (x < x0) c |= 1;
	else if (x > x1) c |= 2;
	if (y < y0) c |= 4;
	else if (y > y1) c |= 8;
	return c;
}

static void
drawClippedLine (double ax, double ay, double bx, double by,
		int x0, int y0, int x1, int y1, BYTE thickness)
{
	double xmin = (double)x0, ymin = (double)y0;
	double xmax = (double)x1, ymax = (double)y1;
	int c0, c1, guard;

	if (!isfinite (ax) || !isfinite (ay) || !isfinite (bx) || !isfinite (by))
		return;

	c0 = outcode (ax, ay, xmin, ymin, xmax, ymax);
	c1 = outcode (bx, by, xmin, ymin, xmax, ymax);

	for (guard = 0; guard < 16; ++guard)
	{
		if (!(c0 | c1))
		{
			LINE l;
			Color prev_col = GetContextForeGroundColor ();
			/* Route 1px hairlines through Xiaolin Wu AA (a=252) on HD canvases */
			if (thickness <= 1 && prev_col.a == 255)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (
						prev_col.r, prev_col.g, prev_col.b, 252));
			l.first.x = (COORD)floor (ax + 0.5);
			l.first.y = (COORD)floor (ay + 0.5);
			l.second.x = (COORD)floor (bx + 0.5);
			l.second.y = (COORD)floor (by + 0.5);
			DrawLine (&l, thickness);
			if (thickness <= 1 && prev_col.a == 255)
				SetContextForeGroundColor (prev_col);
			return;
		}
		if (c0 & c1)
			return;

		{
			int out = c0 ? c0 : c1;
			double x = 0.0, y = 0.0;
			double dx = bx - ax;
			double dy = by - ay;

			if (out & 8)
			{
				x = ax + dx * (ymax - ay) / dy;
				y = ymax;
			}
			else if (out & 4)
			{
				x = ax + dx * (ymin - ay) / dy;
				y = ymin;
			}
			else if (out & 2)
			{
				y = ay + dy * (xmax - ax) / dx;
				x = xmax;
			}
			else if (out & 1)
			{
				y = ay + dy * (xmin - ax) / dx;
				x = xmin;
			}

			if (out == c0)
			{
				ax = x;
				ay = y;
				c0 = outcode (ax, ay, xmin, ymin, xmax, ymax);
			}
			else
			{
				bx = x;
				by = y;
				c1 = outcode (bx, by, xmin, ymin, xmax, ymax);
			}
		}
	}
}

static void
getActiveViewportSize (int *out_w, int *out_h)
{
	RECT clip;
	if (GetContextClipRect (&clip) && clip.extent.width > 0 && clip.extent.height > 0)
	{
		*out_w = (int)clip.extent.width;
		*out_h = (int)clip.extent.height;
	}
	else
	{
		*out_w = SIS_SCREEN_WIDTH;
		*out_h = SIS_SCREEN_HEIGHT;
	}
}

static void
drawViewportLine (double ax, double ay, double bx, double by, BYTE thickness)
{
	int vw, vh;
	getActiveViewportSize (&vw, &vh);
	drawClippedLine (ax, ay, bx, by,
			0, 0, vw - 1, vh - 1, thickness);
}

/* Liang-Barsky clipped, integer-indexed dashed segment drawer:
 * - Zero DCQ commands emitted for off-screen segments (preserves dot phase O(1)).
 * - Uses integer dash counter k so floating-point precision can NEVER infinite-loop.
 * - Enforces hard per-frame max_dots budget so UQM's 16,383-entry DCQ can never overflow. */
static void
drawClippedDashedSegment (double ax, double ay, double bx, double by,
		int x0, int y0, int x1, int y1, BYTE thickness,
		double dot_step, double dash_len,
		double *io_accum, int *io_dots_drawn, int max_dots)
{
	double dx = bx - ax;
	double dy = by - ay;
	double seg_len = hypot (dx, dy);
	double t0 = 0.0, t1 = 1.0;
	double p[4], q[4];
	int edge;

	if (seg_len < 0.5 || dot_step < 1.0 || dash_len <= 0.1)
		return;

	p[0] = -dx; q[0] = ax - (double)x0;
	p[1] =  dx; q[1] = (double)x1 - ax;
	p[2] = -dy; q[2] = ay - (double)y0;
	p[3] =  dy; q[3] = (double)y1 - ay;

	for (edge = 0; edge < 4; ++edge)
	{
		if (fabs (p[edge]) < 1e-9)
		{
			if (q[edge] < 0.0)
			{
				*io_accum = fmod (*io_accum + seg_len, dot_step);
				return;
			}
		}
		else
		{
			double t = q[edge] / p[edge];
			if (p[edge] < 0.0)
			{
				if (t > t1)
				{
					*io_accum = fmod (*io_accum + seg_len, dot_step);
					return;
				}
				if (t > t0) t0 = t;
			}
			else
			{
				if (t < t0)
				{
					*io_accum = fmod (*io_accum + seg_len, dot_step);
					return;
				}
				if (t < t1) t1 = t;
			}
		}
	}

	if (t0 < t1 && *io_dots_drawn < max_dots)
	{
		double ux = dx / seg_len;
		double uy = dy / seg_len;
		double s_start = *io_accum + t0 * seg_len;
		double s_end = *io_accum + t1 * seg_len;
		long k_first = (long)floor (s_start / dot_step);
		long k_last = (long)floor (s_end / dot_step);
		long k;

		if (k_last - k_first > (long)(max_dots - *io_dots_drawn + 2))
			k_last = k_first + (long)(max_dots - *io_dots_drawn + 2);

		for (k = k_first; k <= k_last && *io_dots_drawn < max_dots; ++k)
		{
			double d0 = (double)k * dot_step;
			double d1 = d0 + dash_len;
			if (d0 < s_start) d0 = s_start;
			if (d1 > s_end) d1 = s_end;
			if (d1 > d0 + 0.1)
			{
				double p0 = d0 - *io_accum;
				double p1 = d1 - *io_accum;
				drawClippedLine (
						ax + ux * p0, ay + uy * p0,
						ax + ux * p1, ay + uy * p1,
						x0, y0, x1, y1, thickness);
				(*io_dots_drawn)++;
			}
		}
	}

	*io_accum = fmod (*io_accum + seg_len, dot_step);
}

static void
drawClippedCircle (double cx, double cy, double r,
		int x0, int y0, int x1, int y1, BOOLEAN dashed, BYTE thickness)
{
	int segs, i;
	double step;

	if (r < 1.0)
		return;

	if (cx + r < (double)x0 || cx - r > (double)x1
			|| cy + r < (double)y0 || cy - r > (double)y1)
		return;

	/* Clamp stroke thickness relative to radius so small circles never turn square */
	{
		int max_thick = (int)floor (r * 0.35);
		if (max_thick < 1)
			max_thick = 1;
		if ((int)thickness > max_thick)
			thickness = (BYTE)max_thick;
		if (thickness < 1)
			thickness = 1;
	}

	if (r > 320.0)
	{
		double bx = (double)(x0 + x1) * 0.5;
		double by = (double)(y0 + y1) * 0.5;
		double d = hypot (bx - cx, by - cy);
		double half_diag = hypot ((double)(x1 - x0) * 0.5, (double)(y1 - y0) * 0.5);

		if (fabs (d - r) > half_diag + 4.0)
			return;

		{
			double center_ang = atan2 (by - cy, bx - cx);
			double span = (d > 1.0) ? ((half_diag + 24.0) / d) : M_PI;
			double a_start, a_end;
			if (span > M_PI) span = M_PI;
			a_start = center_ang - span;
			a_end = center_ang + span;

			if (dashed)
			{
				/* World-locked dash phase so orbit dashes stay rock-steady while flying */
				double dash_len_px = (double)RES_SCALE (5);
				double dash_ang = dash_len_px / r;
				int k0, k1, k;
				if (dash_ang < 0.002) dash_ang = 0.002;
				k0 = (int)floor (a_start / dash_ang);
				k1 = (int)ceil (a_end / dash_ang);
				if (k1 - k0 > 320)
				{
					dash_ang = (a_end - a_start) / 320.0;
					k0 = (int)floor (a_start / dash_ang);
					k1 = (int)ceil (a_end / dash_ang);
				}
				for (k = k0; k <= k1; ++k)
				{
					double a0, a1;
					if (k & 1)
						continue;
					a0 = (double)k * dash_ang;
					a1 = a0 + dash_ang;
					drawClippedLine (
							cx + cos (a0) * r, cy + sin (a0) * r,
							cx + cos (a1) * r, cy + sin (a1) * r,
							x0, y0, x1, y1, thickness);
				}
			}
			else
			{
				segs = 140;
				step = (a_end - a_start) / (double)segs;
				for (i = 0; i < segs; ++i)
				{
					double a0 = a_start + (double)i * step;
					double a1 = a0 + step;
					drawClippedLine (
							cx + cos (a0) * r, cy + sin (a0) * r,
							cx + cos (a1) * r, cy + sin (a1) * r,
							x0, y0, x1, y1, thickness);
				}
			}
		}
		return;
	}

	/* High-resolution smooth circle tessellation (~3px max chord) */
	segs = (int)floor ((2.0 * M_PI * r) / 3.0 + 0.5);
	if (segs < 48) segs = 48;
	if (segs > 240) segs = 240;
	if (dashed && (segs & 1))
		++segs;
	step = (2.0 * M_PI) / (double)segs;

	for (i = 0; i < segs; ++i)
	{
		double a0, a1;
		if (dashed && (i & 1))
			continue;
		a0 = (double)i * step;
		a1 = a0 + step;
		drawClippedLine (
				cx + cos (a0) * r, cy + sin (a0) * r,
				cx + cos (a1) * r, cy + sin (a1) * r,
				x0, y0, x1, y1, thickness);
	}
}

static void
drawThinSmoothCircle (double cx, double cy, double r,
		int x0, int y0, int x1, int y1, BOOLEAN dashed)
{
	int segs, i;
	double step;

	if (r < 1.0)
		return;
	if (cx + r < (double)x0 || cx - r > (double)x1
			|| cy + r < (double)y0 || cy - r > (double)y1)
		return;
	if (r > 320.0)
	{
		drawClippedCircle (cx, cy, r, x0, y0, x1, y1, dashed, 1);
		return;
	}

	segs = (int)floor ((2.0 * M_PI * r) / 2.5 + 0.5);
	if (segs < 32) segs = 32;
	if (segs > 240) segs = 240;
	if (dashed && (segs & 1))
		++segs;
	step = (2.0 * M_PI) / (double)segs;

	for (i = 0; i < segs; ++i)
	{
		double a0, a1;
		if (dashed && (i & 1))
			continue;
		a0 = (double)i * step;
		a1 = a0 + step;
		drawClippedLine (
				cx + cos (a0) * r, cy + sin (a0) * r,
				cx + cos (a1) * r, cy + sin (a1) * r,
				x0, y0, x1, y1, 1);
	}
}

/* Soft-edged concentric 1px antialiased Slave Shield energy ring (never square at any zoom) */
static void
drawSlaveShieldRing (double cx, double cy, double r,
		int x0, int y0, int x1, int y1)
{
	double outer_r;

	if (r < 1.0)
		return;
	outer_r = (r >= 24.0) ? (r * 1.04 + 2.0) : (r + 2.0);
	if (cx + outer_r < (double)x0 || cx - outer_r > (double)x1
			|| cy + outer_r < (double)y0 || cy - outer_r > (double)y1)
		return;

	if (r < 14.0)
	{
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x28, 0x58, 230));
		drawThinSmoothCircle (cx, cy, r, x0, y0, x1, y1, FALSE);
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x50, 0x80, 95));
		drawThinSmoothCircle (cx, cy, r + 1.0, x0, y0, x1, y1, FALSE);
	}
	else
	{
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x50, 0x80, 90));
		drawThinSmoothCircle (cx, cy, r - 1.0, x0, y0, x1, y1, FALSE);
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x28, 0x58, 245));
		drawThinSmoothCircle (cx, cy, r, x0, y0, x1, y1, FALSE);
		if (r >= 36.0)
		{
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x28, 0x58, 180));
			drawThinSmoothCircle (cx, cy, r + 1.0, x0, y0, x1, y1, FALSE);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x60, 0x90, 85));
			drawThinSmoothCircle (cx, cy, r + 2.0, x0, y0, x1, y1, FALSE);
		}
		else
		{
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x60, 0x90, 85));
			drawThinSmoothCircle (cx, cy, r + 1.0, x0, y0, x1, y1, FALSE);
		}
		if (r >= 24.0)
		{
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x60, 0x90, 110));
			drawThinSmoothCircle (cx, cy, r * 1.04, x0, y0, x1, y1, TRUE);
		}
	}
}

static void
drawClippedDisc (double cx, double cy, double r, int x0, int y0, int x1, int y1)
{
	int iy_start, iy_end, iy, step_y;

	if (r < 0.75)
	{
		int px = (int)floor (cx + 0.5);
		int py = (int)floor (cy + 0.5);
		if (px >= x0 && px <= x1 && py >= y0 && py <= y1)
		{
			RECT pt = { { (COORD)px, (COORD)py }, { 1, 1 } };
			DrawFilledRectangle (&pt);
		}
		return;
	}

	if (cx + r < (double)x0 || cx - r > (double)x1
			|| cy + r < (double)y0 || cy - r > (double)y1)
		return;

	iy_start = (int)ceil (cy - r);
	iy_end = (int)floor (cy + r);
	if (iy_start < y0) iy_start = y0;
	if (iy_end > y1) iy_end = y1;
	step_y = (r > 240.0) ? 3 : ((r > 120.0) ? 2 : 1);

	for (iy = iy_start; iy <= iy_end; iy += step_y)
	{
		double dy = (double)iy - cy;
		double span_sq = r * r - dy * dy;
		double half_w;
		int lx, rx;

		if (span_sq < 0.0)
			continue;
		half_w = sqrt (span_sq);
		lx = (int)floor (cx - half_w + 0.5);
		rx = (int)ceil (cx + half_w - 0.5);
		if (lx < x0) lx = x0;
		if (rx > x1) rx = x1;
		if (rx >= lx)
		{
			RECT bar;
			int bh = (iy + step_y - 1 <= iy_end) ? step_y : (iy_end - iy + 1);
			bar.corner.x = (COORD)lx;
			bar.corner.y = (COORD)iy;
			bar.extent.width = (COORD)(rx - lx + 1);
			bar.extent.height = (COORD)bh;
			DrawFilledRectangle (&bar);
		}
	}
}

/* Draw directional 3D sun terminator shadow (full/gibbous/quarter/crescent/backlit
 * phases in camera space) + parent-planet lunar eclipse shadow using analytical
 * O(1)-per-scanline horizontal bands over a textured planet/moon sphere! */
static void
drawDirectionalShadowAndEclipse (const ORBITAL_BODY *b,
		int bx, int by, double r_px, double scale,
		double sun_lx, double sun_ly, double sun_lz,
		BOOLEAN is_bridge, double cam_rx, double cam_ry)
{
	int vw, vh;
	int w, h;
	int iy_start, iy_end, iy;
	int step_y = (r_px > 120.0) ? 4 : ((r_px > 48.0) ? 2 : 1);
	double l_mag = sqrt (sun_lx * sun_lx + sun_ly * sun_ly + sun_lz * sun_lz);
	double p2;

	getActiveViewportSize (&vw, &vh);
	w = vw - 1;
	h = vh - 1;

	/* Optional lunar eclipse geometry if this body is a moon */
	BOOLEAN check_eclipse = FALSE;
	double p_x = 0.0, p_y = 0.0, p_rad = 0.0;
	double sh_ux = 1.0, sh_uy = 0.0; /* anti-solar unit axis from star through planet */
	double sh_px = 0.0, sh_py = 1.0; /* perpendicular to shadow axis */

	if (l_mag > 1e-6)
	{
		sun_lx /= l_mag;
		sun_ly /= l_mag;
		sun_lz /= l_mag;
	}
	else
	{
		sun_lx = 1.0;
		sun_ly = 0.0;
		sun_lz = 0.0;
	}
	p2 = sun_lx * sun_lx + sun_lz * sun_lz;

	if (b->kind == ORBITAL_BODY_MOON && b->parent_index >= 1)
	{
		const ORBITAL_BODY *p = &OrbitalSys.bodies[b->parent_index];
		double p_sun = hypot (p->x, p->y);
		if (p_sun > 1.0)
		{
			double proj;
			p_x = p->x;
			p_y = p->y;
			p_rad = p->surf_radius;
			sh_ux = p->x / p_sun;
			sh_uy = p->y / p_sun;
			sh_px = -sh_uy;
			sh_py = sh_ux;
			proj = (b->x - p_x) * sh_ux + (b->y - p_y) * sh_uy;
			/* Check eclipse whenever moon is behind parent planet relative to star */
			if (proj > 0.0)
			{
				double perp = fabs ((b->x - p_x) * sh_px + (b->y - p_y) * sh_py);
				if (perp < p_rad * 1.15 + b->surf_radius)
					check_eclipse = TRUE;
			}
		}
	}

	iy_start = (int)ceil ((double)by - r_px);
	iy_end = (int)floor ((double)by + r_px);
	if (iy_start < 0) iy_start = 0;
	if (iy_end > h) iy_end = h;

	for (iy = iy_start; iy <= iy_end; iy += step_y)
	{
		double dy = (double)iy - (double)by;
		double span_sq = r_px * r_px - dy * dy;
		double half_w;
		int lx, rx;
		double ny_norm, R_norm;

		if (span_sq <= 0.0)
			continue;
		half_w = sqrt (span_sq);
		lx = (int)floor ((double)bx - half_w + 0.5);
		rx = (int)floor ((double)bx + half_w + 0.5);
		if (lx < 0) lx = 0;
		if (rx > w) rx = w;
		if (rx < lx)
			continue;

		ny_norm = dy / r_px;
		R_norm = half_w / r_px;

		/* 1. Exact 3D Spherical Sun Terminator (4-band smooth dusk-to-night ramp)
		 * Solves nx*Lx + ny*Ly + sqrt(R^2 - nx^2)*Lz < thresh analytically on [-R, R]! */
		{
			static const double thresholds[4] = { 0.20, 0.04, -0.10, -0.26 };
			static const BYTE alphas[4]       = { 60,   84,    108,   128 };
			int band;

			for (band = 0; band < 4; ++band)
			{
				double thresh = thresholds[band];
				double c = thresh - ny_norm * sun_ly;
				double pts[4];
				int n_pts = 0, seg_i;

				pts[n_pts++] = -R_norm;
				if (p2 > 1e-10)
				{
					double disc = p2 * R_norm * R_norm - c * c;
					if (disc >= 0.0)
					{
						double roots[2];
						int nr = 0, ri;
						if (fabs (sun_lz) < 1e-6)
						{
							double r0 = c / sun_lx;
							if (r0 > -R_norm + 1e-6 && r0 < R_norm - 1e-6)
								roots[nr++] = r0;
						}
						else
						{
							double sd = fabs (sun_lz) * sqrt (disc);
							double r0 = (sun_lx * c - sd) / p2;
							double r1 = (sun_lx * c + sd) / p2;
							for (ri = 0; ri < 2; ++ri)
							{
								double rv = (ri == 0) ? r0 : r1;
								if (rv > -R_norm + 1e-6 && rv < R_norm - 1e-6
										&& sun_lz * (c - sun_lx * rv) >= -1e-7)
									roots[nr++] = rv;
							}
							if (nr == 2 && roots[0] > roots[1])
							{
								double tmp = roots[0];
								roots[0] = roots[1];
								roots[1] = tmp;
							}
							if (nr == 2 && fabs (roots[1] - roots[0]) < 1e-6)
								nr = 1;
						}
						for (ri = 0; ri < nr; ++ri)
							pts[n_pts++] = roots[ri];
					}
				}
				pts[n_pts++] = R_norm;

				for (seg_i = 0; seg_i + 1 < n_pts; ++seg_i)
				{
					double u0 = pts[seg_i];
					double u1 = pts[seg_i + 1];
					double um = 0.5 * (u0 + u1);
					double nz_sq = R_norm * R_norm - um * um;
					double nz = (nz_sq > 0.0) ? sqrt (nz_sq) : 0.0;
					double ndotl = sun_lx * um + ny_norm * sun_ly + sun_lz * nz;
					if (ndotl < thresh)
					{
						int sx0 = (int)floor ((double)bx + u0 * r_px + 0.5);
						int sx1 = (int)floor ((double)bx + u1 * r_px + 0.5);
						if (sx0 < lx) sx0 = lx;
						if (sx1 > rx) sx1 = rx;
						if (sx1 >= sx0)
						{
							RECT bar;
							SetContextForeGroundColor (BUILD_COLOR_RGBA (0x00, 0x02, 0x0A, alphas[band]));
							bar.corner.x = (COORD)sx0;
							bar.corner.y = (COORD)iy;
							bar.extent.width = (COORD)(sx1 - sx0 + 1);
							bar.extent.height = (COORD)step_y;
							if (bar.corner.y + bar.extent.height > SIS_SCREEN_HEIGHT)
								bar.extent.height = (COORD)(SIS_SCREEN_HEIGHT - bar.corner.y);
							DrawFilledRectangle (&bar);
						}
					}
				}
			}
		}

		/* 2. Planetary Lunar Eclipse Shadow Cone cast onto this moon
		 * Solved analytically into at most 3 horizontal scanline bands per row */
		if (check_eclipse && scale > 1e-6)
		{
			static const double e_rad_mul[3] = { 1.12, 1.01, 0.90 };
			static const BYTE e_alphas[3]    = { 60,   76,   116 };
			double c_perp, coeff_x;
			double dv = is_bridge ? (dy / scale) : 0.0;
			int eband;

			if (is_bridge)
			{
				c_perp = (b->x - p_x) * sh_px + (b->y - p_y) * sh_py;
				coeff_x = cam_rx * sh_px + cam_ry * sh_py;
			}
			else
			{
				double wy = b->y + dy / scale;
				c_perp = (b->x - p_x) * sh_px + (wy - p_y) * sh_py;
				coeff_x = sh_px;
			}

			for (eband = 0; eband < 3; ++eband)
			{
				double rad_lim = p_rad * e_rad_mul[eband];
				double h_lim_sq = rad_lim * rad_lim - dv * dv;
				double h_lim;
				int ex0 = lx, ex1 = rx;

				if (h_lim_sq <= 0.0)
					continue;
				h_lim = sqrt (h_lim_sq);

				if (fabs (coeff_x) < 1e-4)
				{
					if (fabs (c_perp) >= h_lim)
						continue;
				}
				else
				{
					double u0 = (-h_lim - c_perp) / coeff_x;
					double u1 = ( h_lim - c_perp) / coeff_x;
					double u_lo = (u0 < u1) ? u0 : u1;
					double u_hi = (u0 > u1) ? u0 : u1;
					int i_lo = (int)ceil ((double)bx + u_lo * scale);
					int i_hi = (int)floor ((double)bx + u_hi * scale);
					if (i_lo > ex0) ex0 = i_lo;
					if (i_hi < ex1) ex1 = i_hi;
				}

				if (ex1 >= ex0)
				{
					RECT ebar;
					SetContextForeGroundColor (
							BUILD_COLOR_RGBA (0x14, 0x04, 0x08, e_alphas[eband]));
					ebar.corner.x = (COORD)ex0;
					ebar.corner.y = (COORD)iy;
					ebar.extent.width = (COORD)(ex1 - ex0 + 1);
					ebar.extent.height = (COORD)step_y;
					if (ebar.corner.y + ebar.extent.height > SIS_SCREEN_HEIGHT)
						ebar.extent.height = (COORD)(SIS_SCREEN_HEIGHT - ebar.corner.y);
					DrawFilledRectangle (&ebar);
				}
			}
		}
	}
}

static double
drawScaledStamp (FRAME frame, int cx, int cy, double target_diam_px)
{
	RECT fr;
	STAMP s;
	int native_size;
	int oldScale, oldMode;
	int scale_val;

	if (!frame)
		return 0.0;

	GetFrameRect (frame, &fr);
	native_size = (fr.extent.width > fr.extent.height)
			? fr.extent.width : fr.extent.height;
	if (native_size <= 0)
		return 0.0;

	scale_val = (int)floor ((double)GSCALE_IDENTITY * target_diam_px / (double)native_size + 0.5);
	if (scale_val < 6)
		scale_val = 6;
	/* UQM's TFB_DrawCanvas_GetScaledExtent only supports downscaling (<= GSCALE_IDENTITY) */
	if (scale_val > GSCALE_IDENTITY)
		scale_val = GSCALE_IDENTITY;

	oldMode = SetGraphicScaleMode (TFB_SCALE_BILINEAR);
	oldScale = SetGraphicScale (scale_val);

	s.origin.x = (COORD)cx;
	s.origin.y = (COORD)cy;
	s.frame = frame;
	DrawStamp (&s);

	SetGraphicScale (oldScale);
	SetGraphicScaleMode (oldMode);

	return 0.5 * (double)native_size * (double)scale_val / (double)GSCALE_IDENTITY;
}

static void
drawSmallText (int x, int y, const char *str, Color col, TEXT_ALIGN align)
{
	TEXT t;
	FONT old_font;

	old_font = SetContextFont (TinyFont);
	SetContextForeGroundColor (col);
	t.baseline.x = (COORD)x;
	t.baseline.y = (COORD)y;
	t.align = align;
	t.pStr = str;
	t.CharCount = (COUNT)~0;
	font_DrawText (&t);
	SetContextFont (old_font);
}

/* ============================================================================
 * Procedural Parallax Starfield
 * ============================================================================ */

static void
drawParallaxStars (void)
{
	int layer, i;
	int w = SIS_SCREEN_WIDTH;
	int h = SIS_SCREEN_HEIGHT;
	/* Fixed zoom-independent parallax scale: distant stars at infinity drift smoothly
	 * only with ship translation, NEVER jumping or scrolling erratically while zooming! */
	double star_scale = 0.085 * (double)RES_SCALE (1);
	RECT bg = { { 0, 0 }, { (COORD)w, (COORD)h } };

	SetContextForeGroundColor (BLACK_COLOR);
	DrawFilledRectangle (&bg);

	for (layer = 0; layer < 3; ++layer)
	{
		double parallax = (layer == 0) ? 0.12 : ((layer == 1) ? 0.30 : 0.62);
		int count = (layer == 0) ? 48 : ((layer == 1) ? 32 : 18);
		int sz = (layer == 2) ? RES_SCALE (2) : RES_SCALE (1);
		Color c;

		if (layer == 0)
			c = BUILD_COLOR_RGBA (0x36, 0x42, 0x5E, 0xFF);
		else if (layer == 1)
			c = BUILD_COLOR_RGBA (0x72, 0x86, 0xAE, 0xFF);
		else
			c = BUILD_COLOR_RGBA (0xC8, 0xDA, 0xFA, 0xFF);

		SetContextForeGroundColor (c);

		for (i = 0; i < count; ++i)
		{
			DWORD h1 = (DWORD)((i + 1) * 2654435761u ^ (layer * 40503u));
			DWORD h2 = (DWORD)((i + 17) * 2246822519u ^ (layer * 12289u));
			double bx = (double)(h1 % (DWORD)w);
			double by = (double)(h2 % (DWORD)h);
			double sx = fmod (bx - OrbitalView.cam_x * star_scale * parallax, (double)w);
			double sy = fmod (by - OrbitalView.cam_y * star_scale * parallax, (double)h);
			RECT dot;

			if (sx < 0.0) sx += (double)w;
			if (sy < 0.0) sy += (double)h;

			dot.corner.x = (COORD)sx;
			dot.corner.y = (COORD)sy;
			dot.extent.width = (COORD)sz;
			dot.extent.height = (COORD)sz;
			DrawFilledRectangle (&dot);
		}
	}
}

/* Pick the largest native zoom frame from SunFrame (e.g. 269x249 in HD
 * instead of the tiny 30x30 frame 0!) so the star renders natively with zero blockiness. */
static FRAME
getBestNativeSunFrame (void)
{
	COUNT total, i, best_idx = 0;
	int best_w = 0;

	if (!SunFrame)
		return 0;

	total = GetFrameCount (SunFrame);
	if (total > 10)
	{
		/* Animated HD sun: largest zoom bank is bank 2 (offset 64..95) */
		COUNT anim = (COUNT)(OrbitalView.frame_tick & 31);
		COUNT idx = 64 + anim;
		if (idx < total)
			return SetAbsFrameIndex (SunFrame, idx);
	}

	/* Static/multi-zoom sun: pick the widest native frame in the first 5-frame bank */
	{
		COUNT limit = (total < 5) ? total : 5;
		for (i = 0; i < limit; ++i)
		{
			FRAME f = SetAbsFrameIndex (SunFrame, i);
			RECT fr;
			GetFrameRect (f, &fr);
			if (fr.extent.width > best_w)
			{
				best_w = fr.extent.width;
				best_idx = i;
			}
		}
		return SetAbsFrameIndex (SunFrame, best_idx);
	}
}

/* Crisp native-HD procedural vector Precursor Starbase / Ruined Starbase
 * (replaces the 6x6 pixel ambient-023 blip with sharp 1280x960 vector architecture!) */
static void uqmFvFillPoly (void *ctx, const FV_Pt *pts, int count, FV_Color col);
static void uqmFvStrokeLine (void *ctx, double x0, double y0, double x1, double y1,
		double width, FV_Color col);
static void uqmFvFillCircle (void *ctx, double cx, double cy, double radius, FV_Color col);

/* Compute direct sunlight intensity [0.0..1.0] for an orbiting body/station
 * considering planetary eclipse umbra (0.0) & penumbra (smooth ramp) behind its
 * parent planet (or any closer planet along the anti-solar line). */
static double
computeBodyEclipseFactor (const ORBITAL_BODY *b)
{
	double sun_int = 1.0;
	int i;

	if (!b || b->index <= 0)
		return 1.0;

	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *p = &OrbitalSys.bodies[i];
		double p_sun, sh_ux, sh_uy, sh_px, sh_py, proj, perp;
		double r_umbra, r_penumbra;

		if (i == b->index || p->is_special)
			continue;
		p_sun = hypot (p->x, p->y);
		if (p_sun <= 1.0)
			continue;

		sh_ux = p->x / p_sun;
		sh_uy = p->y / p_sun;
		proj = (b->x - p->x) * sh_ux + (b->y - p->y) * sh_uy;
		if (proj <= 0.0)
			continue;

		sh_px = -sh_uy;
		sh_py = sh_ux;
		perp = fabs ((b->x - p->x) * sh_px + (b->y - p->y) * sh_py);
		r_umbra = p->surf_radius * 0.90;
		r_penumbra = p->surf_radius * 1.12;
		if (perp < r_penumbra)
		{
			double f = (perp <= r_umbra) ? 0.0
					: ((perp - r_umbra) / (r_penumbra - r_umbra));
			if (f < sun_int)
				sun_int = f;
		}
	}
	return sun_int;
}

/* Authentic 3D solid-shaded Earth Starbase renderer (Top-Down & Bridge View)
 * with live 3D Sun lighting, planetary eclipse dimming, axial spin, orbiting
 * perspective, and breached Destroyed Starbase variant. */
static void
drawVectorStarbase (const ORBITAL_BODY *b, int cx, int cy, double r_px,
		BOOLEAN destroyed, double view_yaw, double view_pitch, double cam_roll,
		double sun_lx, double sun_ly, double sun_lz)
{
	FV_Ops ops = { NULL, uqmFvFillPoly, uqmFvStrokeLine, uqmFvFillCircle };
	SB3D_Params sp;

	sp.cx = (double)cx;
	sp.cy = (double)cy;
	sp.radius_px = r_px;
	sp.spin = (double)OrbitalView.frame_tick * (destroyed ? 0.004 : 0.012);
	sp.view_yaw = view_yaw;
	sp.view_pitch = view_pitch;
	sp.cam_roll = cam_roll;
	sp.sun_lx = sun_lx;
	sp.sun_ly = sun_ly;
	sp.sun_lz = sun_lz;
	sp.sun_intensity = computeBodyEclipseFactor (b);
	sp.destroyed = destroyed ? 1 : 0;
	sp.strobe_on = (((OrbitalView.frame_tick >> 4) & 1) == 0) ? 1 : 0;

	Starbase3D_Draw (&ops, &sp);
}

/* ============================================================================
 * Textured Celestial Bodies, Real Sun Shadows & Eclipses, Station Icons
 * ============================================================================ */

static void
drawWorldBodies (void)
{
	int i;
	double scale = OrbitalView_PixelsPerOU ();
	int w = SIS_SCREEN_WIDTH - 1;
	int h = SIS_SCREEN_HEIGHT - 1;
	BYTE thin = 1; /* Crisp native 1px anti-aliased hairline (never chunky 4px!) */

	/* 1. Planet & moon orbital path lines */
	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		const ORBITAL_BODY *p;
		int px, py;
		double r_px;

		if (b->parent_index < 0)
			continue;
		if (b->kind == ORBITAL_BODY_MOON && OrbitalView.cam_zoom < 0.065
				&& OrbitalSys.selected_target != i && hovered_body != i)
			continue;
		p = &OrbitalSys.bodies[b->parent_index];
		OrbitalView_WorldToScreen (p->x, p->y, &px, &py);
		r_px = b->orbit_dist * scale;

		SetContextForeGroundColor (b->orbit_color);
		drawClippedCircle ((double)px, (double)py, r_px, 0, 0, w, h, TRUE, thin);
	}

	/* 1b. Outer solar-system HyperSpace Jump rim ring when zoomed far out */
	if (OrbitalView.cam_zoom < 0.016)
	{
		int sx0, sy0;
		OrbitalView_WorldToScreen (0.0, 0.0, &sx0, &sy0);
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x24, 0x58, 0x70, 0xFF));
		drawClippedCircle ((double)sx0, (double)sy0,
				ORBITAL_SYSTEM_RADIUS * scale, 0, 0, w, h, TRUE, thin);
	}

	/* 2. Natural Lagrange L1 / L2 / L4 / L5 Jump Pocket markers */
	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[i];
		int kind = (lp->kind == 1 || lp->kind == 2 || lp->kind == 4 || lp->kind == 5)
				? (int)lp->kind : 1;
		BOOLEAN is_trojan = (BOOLEAN)(kind == 4 || kind == 5);
		BOOLEAN is_llocked = (OrbitalSys.flagship.mode == ORBITAL_MODE_LAGRANGE_LOCK
				&& OrbitalSys.flagship.lagrange_lock_idx == i);
		BOOLEAN is_selected = (OrbitalSys.selected_target == ORBITAL_TARGET_MAKE_LAGRANGE (i));
		double ship_dist = hypot (OrbitalSys.flagship.x - lp->x,
				OrbitalSys.flagship.y - lp->y);
		int lx, ly;
		char ltag[64];

		if (is_trojan)
		{
			BOOLEAN is_near = (BOOLEAN)(ship_dist <= 1800.0);
			double r;

			if (!is_llocked && !is_selected && !is_near && OrbitalView.cam_zoom < 0.012)
				continue;

			OrbitalView_WorldToScreen (lp->x, lp->y, &lx, &ly);
			if (lx < -40 || lx > w + 40 || ly < -40 || ly > h + 40)
				continue;

			r = (is_llocked || is_selected || is_near)
					? ((double)RES_SCALE (4))
					: ((double)RES_SCALE (1) * 2.5);
			if (is_selected)
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
			else if (is_llocked)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x60, 0xFF, 0xE0, 0xFF));
			else if (is_near)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x34, 0xB8, 0xC4, 0xFF));
			else
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x1C, 0x62, 0x74, 0xFF));

			/* 3-segment equilateral triangle outline for L4/L5 Trojan pockets */
			{
				double tx0 = (double)lx;
				double ty0 = (double)ly - r;
				double tx1 = (double)lx + r * 0.866;
				double ty1 = (double)ly + r * 0.5;
				double tx2 = (double)lx - r * 0.866;
				double ty2 = (double)ly + r * 0.5;
				drawViewportLine (tx0, ty0, tx1, ty1, thin);
				drawViewportLine (tx1, ty1, tx2, ty2, thin);
				drawViewportLine (tx2, ty2, tx0, ty0, thin);
			}

			if (is_selected)
			{
				int br = (int)ceil (r) + RES_SCALE (4);
				int arm = RES_SCALE (4);
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
				drawViewportLine (lx - br, ly - br, lx - br + arm, ly - br, thin);
				drawViewportLine (lx - br, ly - br, lx - br, ly - br + arm, thin);
				drawViewportLine (lx + br, ly - br, lx + br - arm, ly - br, thin);
				drawViewportLine (lx + br, ly - br, lx + br, ly - br + arm, thin);
				drawViewportLine (lx - br, ly + br, lx - br + arm, ly + br, thin);
				drawViewportLine (lx - br, ly + br, lx - br, ly + br - arm, thin);
				drawViewportLine (lx + br, ly + br, lx + br - arm, ly + br, thin);
				drawViewportLine (lx + br, ly + br, lx + br, ly + br - arm, thin);
			}

			if (is_llocked || is_selected || is_near)
			{
				int label_off = is_selected
						? ((int)ceil (r) + RES_SCALE (4))
						: (int)ceil (r);
				drawClippedCircle ((double)lx, (double)ly,
						ORBITAL_LAGRANGE_SNAP_RADIUS * scale,
						0, 0, w, h, TRUE, thin);
				if (is_selected)
				{
					char base_lbl[48];
					formatLagrangeLabel (i, base_lbl, sizeof (base_lbl));
					if (is_llocked)
						snprintf (ltag, sizeof (ltag), "%s LOCKED", base_lbl);
					else
						snprintf (ltag, sizeof (ltag), "%s", base_lbl);
				}
				else if (is_llocked)
					snprintf (ltag, sizeof (ltag), "L%d LOCKED", kind);
				else
					snprintf (ltag, sizeof (ltag), "L%d", kind);
				drawSmallText (lx, ly + label_off + RES_SCALE (8), ltag,
						(is_selected || is_llocked) ? BRIGHT_GREEN_COLOR
							: BUILD_COLOR_RGBA (0x44, 0xB8, 0xC8, 0xFF),
						ALIGN_CENTER);
			}
		}
		else
		{
			BOOLEAN near_planet = (BOOLEAN)(ship_dist <= 1800.0);
			int d = (OrbitalView.cam_zoom < 0.015 && !is_llocked && !is_selected)
					? RES_SCALE (2) : RES_SCALE (4);

			if (!near_planet && lp->body_b >= 1 && lp->body_b < OrbitalSys.num_bodies)
			{
				const ORBITAL_BODY *pb = &OrbitalSys.bodies[lp->body_b];
				if (hypot (OrbitalSys.flagship.x - pb->x,
						OrbitalSys.flagship.y - pb->y) < 2200.0)
					near_planet = TRUE;
			}

			if (!is_llocked && !is_selected && OrbitalView.cam_zoom < 0.014 && !near_planet)
				continue;

			OrbitalView_WorldToScreen (lp->x, lp->y, &lx, &ly);
			if (lx < -40 || lx > w + 40 || ly < -40 || ly > h + 40)
				continue;

			if (is_selected)
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
			else if (is_llocked)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x60, 0xFF, 0xE0, 0xFF));
			else
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x28, 0xA8, 0xC8, 0xFF));
			drawViewportLine (lx, ly - d, lx + d, ly, thin);
			drawViewportLine (lx + d, ly, lx, ly + d, thin);
			drawViewportLine (lx, ly + d, lx - d, ly, thin);
			drawViewportLine (lx - d, ly, lx, ly - d, thin);
			drawClippedCircle ((double)lx, (double)ly,
					ORBITAL_LAGRANGE_SNAP_RADIUS * scale,
					0, 0, w, h, TRUE, thin);

			if (is_selected)
			{
				int br = d + RES_SCALE (4);
				int arm = RES_SCALE (4);
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
				drawViewportLine (lx - br, ly - br, lx - br + arm, ly - br, thin);
				drawViewportLine (lx - br, ly - br, lx - br, ly - br + arm, thin);
				drawViewportLine (lx + br, ly - br, lx + br - arm, ly - br, thin);
				drawViewportLine (lx + br, ly - br, lx + br, ly - br + arm, thin);
				drawViewportLine (lx - br, ly + br, lx - br + arm, ly + br, thin);
				drawViewportLine (lx - br, ly + br, lx - br, ly + br - arm, thin);
				drawViewportLine (lx + br, ly + br, lx + br - arm, ly + br, thin);
				drawViewportLine (lx + br, ly + br, lx + br, ly + br - arm, thin);
			}

			if (is_llocked || is_selected || OrbitalView.cam_zoom >= 0.018 || near_planet)
			{
				int label_off = is_selected ? (d + RES_SCALE (4)) : d;
				if (is_selected)
				{
					char base_lbl[48];
					formatLagrangeLabel (i, base_lbl, sizeof (base_lbl));
					if (is_llocked)
						snprintf (ltag, sizeof (ltag), "%s LOCKED", base_lbl);
					else
						snprintf (ltag, sizeof (ltag), "%s", base_lbl);
				}
				else if (is_llocked)
					snprintf (ltag, sizeof (ltag), "L%d LOCKED", kind);
				else
					snprintf (ltag, sizeof (ltag), "L%d", kind);
				drawSmallText (lx, ly + label_off + RES_SCALE (8), ltag,
						(is_selected || is_llocked) ? BRIGHT_GREEN_COLOR
							: BUILD_COLOR_RGBA (0x48, 0xCC, 0xE8, 0xFF),
						ALIGN_CENTER);
			}
		}
	}

	/* 3. Celestial bodies with real scan textures, directional shadows, eclipses & icons */
	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		int bx, by;
		double sr = b->surf_radius * scale;
		double or_px = b->orbit_radius * scale;
		BOOLEAN is_locked = (OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK
				&& OrbitalSys.flagship.orbit_lock_body == i);
		BOOLEAN is_assist = (OrbitalSys.flagship.mode == ORBITAL_MODE_MANUAL
				&& OrbitalSys.flagship.assist_body == i);
		BOOLEAN assist_flash_on = (BOOLEAN)(is_assist
				&& (OrbitalSys.flagship.assist_active
					|| fmod (OrbitalSys.flagship.assist_flash_timer, 0.50) < 0.25));
		BOOLEAN is_selected = (OrbitalSys.selected_target == i);
		BOOLEAN is_hovered = (hovered_body == i);

		OrbitalView_WorldToScreen (b->x, b->y, &bx, &by);
		if (bx + (int)or_px + 260 < 0 || bx - (int)or_px - 260 > w
				|| by + (int)or_px + 260 < 0 || by - (int)or_px - 260 > h)
			continue;

		if (b->kind == ORBITAL_BODY_STAR)
		{
			/* Native high-resolution SunFrame (269x249 in HD!) + soft corona rings
			 * with ZERO blocky upscaling */
			FRAME best_sun = getBestNativeSunFrame ();
			/* Coronal orbit capture ring when Star is orbited, targeted, hovered, or assisted */
			if (is_locked || is_selected || is_hovered || is_assist)
			{
				if (is_locked)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x40, 0xFF, 0x70, 0xFF));
				else if (is_assist)
				{
					if (OrbitalSys.flagship.assist_active)
						SetContextForeGroundColor (BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF));
					else if (assist_flash_on)
						SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xE0, 0x40, 0xFF));
					else
						SetContextForeGroundColor (BUILD_COLOR_RGBA (0x68, 0x58, 0x20, 0xFF));
				}
				else
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x58, 0xD8, 0x98, 0xFF));

				drawClippedCircle ((double)bx, (double)by, or_px, 0, 0, w, h,
						(BOOLEAN)(!is_locked && !assist_flash_on),
						(assist_flash_on && IS_HD) ? 2 : thin);
			}
			/* Soft translucent solar corona glow extending to full physical star radius */
			SetContextForeGroundColor (BUILD_COLOR_RGBA (
					b->fill_color.r, b->fill_color.g, b->fill_color.b, 38));
			drawClippedDisc ((double)bx, (double)by, sr * 1.18, 0, 0, w, h);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (
					b->fill_color.r, b->fill_color.g, b->fill_color.b, 72));
			drawClippedDisc ((double)bx, (double)by, sr * 0.96, 0, 0, w, h);

			if (best_sun)
			{
				/* Draw native 1:1 (only downscale if sr*2 is smaller than native) */
				drawScaledStamp (best_sun, bx, by, sr * 2.05);
			}
			else
			{
				SetContextForeGroundColor (b->fill_color);
				drawClippedDisc ((double)bx, (double)by, sr, 0, 0, w, h);
			}
		}
		else
		{
			/* Stable orbit capture ring around planet/moon */
			if (is_locked)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x40, 0xFF, 0x70, 0xFF));
			else if (is_assist)
			{
				if (OrbitalSys.flagship.assist_active)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF));
				else if (assist_flash_on)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xE0, 0x40, 0xFF));
				else
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x68, 0x58, 0x20, 0xFF));
			}
			else if (is_selected || is_hovered)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x58, 0xD8, 0x98, 0xFF));
			else
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x24, 0x48, 0x5C, 0xFF));

			drawClippedCircle ((double)bx, (double)by, or_px, 0, 0, w, h,
					(BOOLEAN)(!is_locked && !assist_flash_on),
					(assist_flash_on && IS_HD) ? 2 : thin);

			if (b->is_special)
			{
				/* True 3D solid-shaded Earth/Precursor/Destroyed Starbase or native Sa-Matra */
				if (b->desc_copy.data_index == HIERARCHY_STARBASE
						|| b->desc_copy.data_index == PRECURSOR_STARBASE
						|| b->desc_copy.data_index == DESTROYED_STARBASE)
				{
					double dist_sun = hypot (b->x, b->y);
					double sun_ux = (dist_sun > 1.0) ? (-b->x / dist_sun) : 1.0;
					double sun_uy = (dist_sun > 1.0) ? (-b->y / dist_sun) : 0.0;
					drawVectorStarbase (b, bx, by, sr * 1.02,
							(BOOLEAN)(b->desc_copy.data_index == DESTROYED_STARBASE),
							0.25, 0.62, 0.0, sun_ux, sun_uy, 0.42);
				}
				else if (SpaceJunkFrame)
				{
					FRAME st_frame = SetAbsFrameIndex (SpaceJunkFrame, b->special_frame_idx);
					drawScaledStamp (st_frame, bx, by, sr * 2.0);
				}
				else
				{
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x80, 0xD8, 0xFF, 0xFF));
					drawClippedCircle ((double)bx, (double)by, sr, 0, 0, w, h, FALSE, thin);
				}
			}
			else
			{
				/* Native-resolution 3D textured planet / moon sphere (generated directly
				 * at up to 300x300 in HD — ZERO upscaling!) */
				FRAME sphere = b->owns_orbit_tex ? b->desc_copy.orbit.SphereFrame : 0;
				FRAME overlay = b->owns_orbit_tex ? b->desc_copy.orbit.ObjectFrame : 0;
				double drawn_r = sr;

				double dist_sun = hypot (b->x, b->y);
				double sun_ux = (dist_sun > 1.0) ? (-b->x / dist_sun) : 1.0;
				double sun_uy = (dist_sun > 1.0) ? (-b->y / dist_sun) : 0.0;

				if (sphere && sr >= (double)RES_SCALE (2))
				{
					RECT sfr;
					GetFrameRect (sphere, &sfr);
					drawn_r = drawScaledStamp (sphere, bx, by, sr * 2.02);
					if (drawn_r < 2.0)
						drawn_r = sr;
					/* Real-time directional sun terminator shadow + lunar eclipse shadow */
					if (drawn_r >= (double)RES_SCALE (3))
						drawDirectionalShadowAndEclipse (b, bx, by, drawn_r, scale,
								sun_ux, sun_uy, 0.0, FALSE, 1.0, 0.0);
					/* Draw planetary rings / shield overlay at the exact same scale ratio as sphere */
					if (overlay && sfr.extent.width > 0)
					{
						RECT ofr;
						int omax;
						GetFrameRect (overlay, &ofr);
						omax = (ofr.extent.width > ofr.extent.height)
								? ofr.extent.width : ofr.extent.height;
						drawScaledStamp (overlay, bx, by,
								(double)omax * (drawn_r * 2.0) / (double)sfr.extent.width);
					}
				}
				else
				{
					double min_r = (double)RES_SCALE (b->kind == ORBITAL_BODY_PLANET ? 2 : 1);
					drawn_r = (sr > min_r) ? sr : min_r;
					SetContextForeGroundColor (b->fill_color);
					drawClippedDisc ((double)bx, (double)by, drawn_r, 0, 0, w, h);
					if (drawn_r >= (double)RES_SCALE (3))
						drawDirectionalShadowAndEclipse (b, bx, by, drawn_r, scale,
								sun_ux, sun_uy, 0.0, FALSE, 1.0, 0.0);
				}

				/* Smooth antialiased Slave Shield glow ring scaling cleanly with camera zoom */
				if (b->is_shielded)
					drawSlaveShieldRing ((double)bx, (double)by, drawn_r * 1.07, 0, 0, w, h);
			}
		}

		/* Target / hover / 3-flash orbit-assist highlight brackets (Star, Planets, Moons) */
		if (is_selected || is_hovered || is_assist)
		{
			int br = (int)floor (sr + RES_SCALE (5));
			int arm = RES_SCALE (5);
			BYTE b_thick = thin;
			if (is_assist)
			{
				br = (int)floor (sr + RES_SCALE (assist_flash_on ? 7 : 5));
				arm = RES_SCALE (assist_flash_on ? 7 : 5);
				b_thick = (assist_flash_on && IS_HD) ? 2 : thin;
				if (OrbitalSys.flagship.assist_active)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF));
				else if (assist_flash_on)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xE8, 0x48, 0xFF));
				else
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x80, 0x6A, 0x24, 0xFF));
			}
			else
			{
				SetContextForeGroundColor (is_selected
						? BRIGHT_GREEN_COLOR
						: BUILD_COLOR_RGBA (0x80, 0xF0, 0xFF, 0xFF));
			}
			drawViewportLine (bx - br, by - br, bx - br + arm, by - br, b_thick);
			drawViewportLine (bx - br, by - br, bx - br, by - br + arm, b_thick);
			drawViewportLine (bx + br, by - br, bx + br - arm, by - br, b_thick);
			drawViewportLine (bx + br, by - br, bx + br, by - br + arm, b_thick);
			drawViewportLine (bx - br, by + br, bx - br + arm, by + br, b_thick);
			drawViewportLine (bx - br, by + br, bx - br, by + br - arm, b_thick);
			drawViewportLine (bx + br, by + br, bx + br - arm, by + br, b_thick);
			drawViewportLine (bx + br, by + br, bx + br, by + br - arm, b_thick);
		}

		if (b->kind == ORBITAL_BODY_PLANET
				|| (b->kind == ORBITAL_BODY_MOON && OrbitalView.cam_zoom >= 0.065)
				|| is_selected || is_hovered || is_locked || is_assist)
		{
			int label_off = (int)sr;
			if (label_off < RES_SCALE (4))
				label_off = RES_SCALE (4);
			drawSmallText (bx, by + label_off + RES_SCALE (8), b->label,
					(is_assist && assist_flash_on)
						? BUILD_COLOR_RGBA (0xFF, 0xE8, 0x48, 0xFF)
						: (is_selected ? BRIGHT_GREEN_COLOR
						: (is_hovered ? WHITE_COLOR : BUILD_COLOR_RGBA (0x90, 0xA8, 0xC0, 0xFF))),
					ALIGN_CENTER);
		}
	}
}

/* ============================================================================
 * Authentic Vector Precursor Hull (Star Control II Vindicator) & Alien Icons
 * ============================================================================ */

static void
rotateLocalPt (double cx, double cy, double ang, double lx, double ly,
		double *ox, double *oy)
{
	double c = cos (ang);
	double s = sin (ang);
	*ox = cx + lx * c - ly * s;
	*oy = cy + lx * s + ly * c;
}

static double
flagshipHalfLenPx (void)
{
	/* Normal adaptive range: sleek 3.75..5.5 SD px half-length so huge planets
	 * tower right underneath; scales smoothly UP to 76 SD px when zoomed all the
	 * way in on the ship, and down to ~2.3 SD px at full solar-system view! */
	double cz = (OrbitalView.cam_zoom > 0.0005) ? OrbitalView.cam_zoom : fullSystemZoomSD ();
	double half_sd;
	if (cz > ORBITAL_ZOOM_MAX_SD)
	{
		half_sd = 5.5 * pow (cz / ORBITAL_ZOOM_MAX_SD, 0.88);
		if (half_sd > 76.0)
			half_sd = 76.0;
	}
	else if (cz < ORBITAL_ZOOM_MIN_SD)
	{
		double z_full = fullSystemZoomSD ();
		double t = log (cz / z_full) / log (ORBITAL_ZOOM_MIN_SD / z_full);
		if (t < 0.0) t = 0.0;
		if (t > 1.0) t = 1.0;
		half_sd = 2.3 + 1.45 * t;
	}
	else
	{
		double lz = log (cz / ORBITAL_ZOOM_MIN_SD)
				/ log (ORBITAL_ZOOM_MAX_SD / ORBITAL_ZOOM_MIN_SD);
		if (lz < 0.0) lz = 0.0;
		if (lz > 1.0) lz = 1.0;
		half_sd = 3.75 + 1.75 * lz;
	}
	return (double)RES_SCALE (1) * half_sd;
}

static void
drawTrajectoryAndGuideline (void)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	int sx, sy, i;
	BYTE thin = 1;
	BYTE traj_w = IS_HD ? 2 : 1;

	OrbitalView_WorldToScreen (fs->x, fs->y, &sx, &sy);

	/* 1. Gravity-projected trajectory spline (hidden when locked in stable orbit) */
	if (OrbitalSys.num_predict > 1
			&& fs->mode != ORBITAL_MODE_ORBIT_LOCK)
	{
		int px = sx, py = sy;
		for (i = 0; i < OrbitalSys.num_predict; ++i)
		{
			int nx, ny;
			Color seg_col;

			OrbitalView_WorldToScreen (OrbitalSys.predict[i].x,
					OrbitalSys.predict[i].y, &nx, &ny);

			if (OrbitalSys.predict[i].will_collide)
				seg_col = BUILD_COLOR_RGBA (0xFF, 0x48, 0x38, 0xFF);
			else if (OrbitalSys.predict[i].in_capture_band)
				seg_col = BUILD_COLOR_RGBA (0x38, 0xFF, 0x78, 0xFF);
			else
			{
				int fade = 200 - (i * 150) / ORBITAL_MAX_PREDICT_PTS;
				if (fade < 40) fade = 40;
				seg_col = BUILD_COLOR_RGBA (0x20, (BYTE)(fade * 3 / 4), (BYTE)fade, 0xFF);
			}

			SetContextForeGroundColor (seg_col);
			drawViewportLine ((double)px, (double)py, (double)nx, (double)ny, traj_w);
			px = nx;
			py = ny;
		}
	}

	/* 2. Full cross-space dotted AI autopilot trajectory drawn OVER the projected line
	 * (all the way to insertion, including 1-hop or 2-hop MGA slingshot bends BEFORE
	 * the flyby bodies even arrive!) */
	if (fs->mode == ORBITAL_MODE_AUTOPILOT
			&& OrbitalSys.plan.valid
			&& OrbitalSys.plan.num_pts > 1)
	{
		const ORBITAL_FLIGHT_PLAN *pl = &OrbitalSys.plan;
		double dot_step = (double)RES_SCALE (6);
		double dash_len = (double)RES_SCALE (1) * 2.4;
		double accum = 0.0;
		double prev_sx = (double)sx, prev_sy = (double)sy;
		int dots_drawn = 0;
		int hk;

		for (i = 1; i < pl->num_pts; ++i)
		{
			int nx, ny;
			Color dot_col = BUILD_COLOR_RGBA (0x68, 0xFF, 0xD4, 0xFF);

			/* Skip waypoints already behind the flagship along the locked-in trajectory */
			if (pl->pts[i].t <= pl->elapsed_sec)
				continue;

			OrbitalView_WorldToScreen (pl->pts[i].x, pl->pts[i].y, &nx, &ny);

			if (pl->active_hop <= 0 && pl->num_hops >= 1 && !pl->hops[0].passed
					&& pl->pts[i].t <= pl->hops[0].eta)
				dot_col = BUILD_COLOR_RGBA (0xFF, 0xD0, 0x48, 0xFF);
			else if (pl->active_hop <= 1 && pl->num_hops >= 2 && !pl->hops[1].passed
					&& pl->pts[i].t <= pl->hops[1].eta)
				dot_col = BUILD_COLOR_RGBA (0xFF, 0x98, 0x38, 0xFF);
			SetContextForeGroundColor (dot_col);

			drawClippedDashedSegment (prev_sx, prev_sy, (double)nx, (double)ny,
					0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1,
					traj_w, dot_step, dash_len, &accum, &dots_drawn, 360);
			prev_sx = (double)nx;
			prev_sy = (double)ny;
		}

		/* Slingshot periapsis diamond markers (where each slingshot happens before body arrives) */
		for (hk = pl->active_hop; hk < pl->num_hops; ++hk)
		{
			if (!pl->hops[hk].passed && pl->hops[hk].eta > 0.2)
			{
				int mx, my;
				double r_dm = (double)RES_SCALE (5);
				Color mcol = (hk == 0)
						? BUILD_COLOR_RGBA (0xFF, 0xD0, 0x48, 0xFF)
						: BUILD_COLOR_RGBA (0xFF, 0x98, 0x38, 0xFF);
				OrbitalView_WorldToScreen (pl->hops[hk].x, pl->hops[hk].y, &mx, &my);
				if (mx >= -40 && mx <= SIS_SCREEN_WIDTH + 40
						&& my >= -40 && my <= SIS_SCREEN_HEIGHT + 40)
				{
					const char *tag = (pl->num_hops > 1)
							? ((hk == 0) ? "SLING 1" : "SLING 2")
							: "SLINGSHOT";
					SetContextForeGroundColor (mcol);
					drawViewportLine (mx, my - r_dm, mx + r_dm, my, thin);
					drawViewportLine (mx + r_dm, my, mx, my + r_dm, thin);
					drawViewportLine (mx, my + r_dm, mx - r_dm, my, thin);
					drawViewportLine (mx - r_dm, my, mx, my - r_dm, thin);
					drawSmallText (mx, my - RES_SCALE (7), tag, mcol, ALIGN_CENTER);
				}
			}
		}

		/* Predicted orbital insertion / Lagrange intercept marker at target's future position */
		if ((pl->target_body >= 0 && pl->target_body < OrbitalSys.num_bodies)
				|| ORBITAL_TARGET_IS_LAGRANGE (pl->target_body))
		{
			int ix, iy;
			double target_r = ORBITAL_TARGET_IS_LAGRANGE (pl->target_body)
					? ORBITAL_LAGRANGE_SNAP_RADIUS
					: OrbitalSys.bodies[pl->target_body].orbit_radius;
			double ir = target_r * OrbitalView_PixelsPerOU ();
			OrbitalView_WorldToScreen (pl->intercept_x, pl->intercept_y, &ix, &iy);
			if (ix >= -120 && ix <= SIS_SCREEN_WIDTH + 120
					&& iy >= -120 && iy <= SIS_SCREEN_HEIGHT + 120)
			{
				if (ir < (double)RES_SCALE (4))
					ir = (double)RES_SCALE (4);
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x68, 0xFF, 0xD4, 0xFF));
				drawClippedCircle ((double)ix, (double)iy, ir,
						0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1, TRUE, thin);
			}
		}
	}

	/* 2. Heading / Facing Indicator:
	 *    - In settled Orbit Lock: a compact, crisp nose-direction tick along fs->heading
	 *    - In flight: full dashed fly-by-wire target_heading guideline + tip reticle */
	{
		double nose_r = flagshipHalfLenPx () + (double)RES_SCALE (2);
		if (fs->mode == ORBITAL_MODE_ORBIT_LOCK && fs->orbit_settled)
		{
			double hx = cos (fs->heading);
			double hy = sin (fs->heading);
			double r0 = nose_r;
			double r1 = nose_r + (double)RES_SCALE (11);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x80, 0xE8, 0xFF, 0xFF));
			drawViewportLine (
					(double)sx + hx * r0, (double)sy + hy * r0,
					(double)sx + hx * r1, (double)sy + hy * r1,
					thin);
		}
		else
		{
			double ray_len = (double)RES_SCALE (26);
			double tx = cos (fs->target_heading);
			double ty = sin (fs->target_heading);
			int seg;

			if (fs->mode == ORBITAL_MODE_RETRO_BRAKE)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xB8, 0x38, 0xFF));
			else if (fs->mode == ORBITAL_MODE_AUTOPILOT)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x50, 0xFF, 0x90, 0xFF));
			else
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x90, 0xE8, 0xFF, 0xFF));

			for (seg = 0; seg < 4; ++seg)
			{
				double r0 = nose_r + (double)seg * (ray_len * 0.24);
				double r1 = r0 + ray_len * 0.14;
				drawViewportLine (
						(double)sx + tx * r0, (double)sy + ty * r0,
						(double)sx + tx * r1, (double)sy + ty * r1,
						thin);
			}

			{
				double tip_x = (double)sx + tx * (nose_r + ray_len + (double)RES_SCALE (2));
				double tip_y = (double)sy + ty * (nose_r + ray_len + (double)RES_SCALE (2));
				double d = (double)RES_SCALE (2);
				drawViewportLine (tip_x - d, tip_y, tip_x + d, tip_y, thin);
				drawViewportLine (tip_x, tip_y - d, tip_x, tip_y + d, thin);
			}
		}
	}

	/* 2b. Bore-Sight Targeting Laser (along ship's actual facing heading, NOT velocity) */
	if (OrbitalSys.boresight_mode && fs->mode != ORBITAL_MODE_AUTOPILOT)
	{
		int bs_hit = Orbital_FindBodyAlongHeading (0.095);
		double hx = cos (fs->heading);
		double hy = sin (fs->heading);
		double nose_r = flagshipHalfLenPx () + (double)RES_SCALE (2);
		double start_x = (double)sx + hx * nose_r;
		double start_y = (double)sy + hy * nose_r;
		double end_x, end_y;
		double accum = 0.0;
		int dots = 0;

		if ((bs_hit >= 0 && bs_hit < OrbitalSys.num_bodies)
				|| ORBITAL_TARGET_IS_LAGRANGE (bs_hit))
		{
			int tx, ty;
			if (ORBITAL_TARGET_IS_LAGRANGE (bs_hit))
			{
				const ORBITAL_LAGRANGE_PT *lp =
						&OrbitalSys.lagrange[ORBITAL_TARGET_LAGRANGE_IDX (bs_hit)];
				OrbitalView_WorldToScreen (lp->x, lp->y, &tx, &ty);
			}
			else
			{
				OrbitalView_WorldToScreen (OrbitalSys.bodies[bs_hit].x,
						OrbitalSys.bodies[bs_hit].y, &tx, &ty);
			}
			end_x = (double)tx;
			end_y = (double)ty;
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x48, 0xFF, 0x98, 0xFF));
			drawClippedDashedSegment (start_x, start_y, end_x, end_y,
					0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1,
					thin, (double)RES_SCALE (6), (double)RES_SCALE (3),
					&accum, &dots, 220);
		}
		else
		{
			double span = hypot ((double)SIS_SCREEN_WIDTH, (double)SIS_SCREEN_HEIGHT);
			end_x = start_x + hx * span;
			end_y = start_y + hy * span;
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x38, 0xB8, 0xE8, 0xFF));
			drawClippedDashedSegment (start_x, start_y, end_x, end_y,
					0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1,
					thin, (double)RES_SCALE (8), (double)RES_SCALE (3),
					&accum, &dots, 180);
		}
	}

	/* 3. Velocity vector tick */
	{
		double spd = hypot (fs->vx, fs->vy);
		if (spd > 12.0)
		{
			double vlen = (double)RES_SCALE (7) + spd * 0.03 * (double)RES_SCALE (1);
			if (vlen > (double)RES_SCALE (22))
				vlen = (double)RES_SCALE (22);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x78, 0x8C, 0xA4, 0xFF));
			drawViewportLine (
					(double)sx, (double)sy,
					(double)sx + (fs->vx / spd) * vlen,
					(double)sy + (fs->vy / spd) * vlen,
					thin);
		}
	}
}

/* UQM native scanline/vector callbacks for FlagshipVector_Draw() */
static void
uqmFvFillPoly (void *ctx, const FV_Pt *pts, int count, FV_Color col)
{
	int w, h;
	double min_y = 1e9, max_y = -1e9;
	double xs[64];
	int i, y, yi0, yi1;

	(void)ctx;
	if (count < 3)
		return;
	getActiveViewportSize (&w, &h);

	for (i = 0; i < count; ++i)
	{
		if (pts[i].y < min_y) min_y = pts[i].y;
		if (pts[i].y > max_y) max_y = pts[i].y;
	}

	yi0 = (int)floor (min_y);
	yi1 = (int)ceil (max_y);
	if (yi0 < 0) yi0 = 0;
	if (yi1 >= h) yi1 = h - 1;

	SetContextForeGroundColor (BUILD_COLOR_RGBA (col.r, col.g, col.b, col.a));

	{
		int step_y = (yi1 - yi0 > 32) ? 2 : 1;
		for (y = yi0; y <= yi1; y += step_y)
		{
			double sy = (double)y + 0.5 * (double)step_y;
			int bh = (y + step_y - 1 <= yi1) ? step_y : (yi1 - y + 1);
			int n = 0;
			for (i = 0; i < count; ++i)
			{
				int j = (i + 1) % count;
				double y0 = pts[i].y, y1 = pts[j].y;
				double x0 = pts[i].x, x1 = pts[j].x;
				if ((y0 <= sy && y1 > sy) || (y1 <= sy && y0 > sy))
				{
					if (n < 64)
						xs[n++] = x0 + (sy - y0) * (x1 - x0) / (y1 - y0);
				}
			}
			for (i = 1; i < n; ++i)
			{
				double v = xs[i];
				int k = i - 1;
				while (k >= 0 && xs[k] > v)
				{
					xs[k + 1] = xs[k];
					--k;
				}
				xs[k + 1] = v;
			}
			for (i = 0; i + 1 < n; i += 2)
			{
				int x0 = (int)floor (xs[i] + 0.5);
				int x1 = (int)floor (xs[i + 1] - 0.5);
				if (x1 < 0 || x0 >= w)
					continue;
				if (x0 < 0) x0 = 0;
				if (x1 >= w) x1 = w - 1;
				if (x1 >= x0)
				{
					RECT r;
					r.corner.x = (COORD)x0;
					r.corner.y = (COORD)y;
					r.extent.width = (COORD)(x1 - x0 + 1);
					r.extent.height = (COORD)bh;
					DrawFilledRectangle (&r);
				}
			}
		}
	}
}

static void
uqmFvStrokeLine (void *ctx, double x0, double y0, double x1, double y1,
		double width, FV_Color col)
{
	BYTE thick = (BYTE)floor (width + 0.5);
	(void)ctx;
	if (thick < 1)
		thick = 1;
	SetContextForeGroundColor (BUILD_COLOR_RGBA (col.r, col.g, col.b, col.a));
	drawViewportLine (x0, y0, x1, y1, thick);
}

static void
uqmFvFillCircle (void *ctx, double cx, double cy, double radius, FV_Color col)
{
	int vw, vh;
	(void)ctx;
	getActiveViewportSize (&vw, &vh);
	SetContextForeGroundColor (BUILD_COLOR_RGBA (col.r, col.g, col.b, col.a));
	drawClippedDisc (cx, cy, radius, 0, 0, vw - 1, vh - 1);
}

static uint8_t
mapSisModuleToFv (BYTE m)
{
	switch (m)
	{
		case EMPTY_SLOT:
			return FV_MOD_EMPTY;
		case FUEL_TANK:
		case HIGHEFF_FUELSYS:
			return FV_MOD_FUEL;
		case CREW_POD:
			return FV_MOD_CREW;
		case STORAGE_BAY:
			return FV_MOD_STORAGE;
		case DYNAMO_UNIT:
		case SHIVA_FURNACE:
			return FV_MOD_DYNAMO;
		case GUN_WEAPON:
		case BLASTER_WEAPON:
		case CANNON_WEAPON:
		case TRACKING_SYSTEM:
		case ANTIMISSILE_DEFENSE:
			return FV_MOD_WEAPON;
		default:
			return FV_MOD_OTHER;
	}
}

static double
solarScoopDeployFrac (const ORBITAL_SHIP *fs)
{
	switch (fs->scoop_deploy_state)
	{
		case ORBITAL_SCOOP_DEPLOYING:
			return clampd (fs->scoop_deploy_timer / ORBITAL_SCOOP_DEPLOY_SEC, 0.0, 1.0);
		case ORBITAL_SCOOP_DEPLOYED:
			return 1.0;
		case ORBITAL_SCOOP_UNDEPLOYING:
			return clampd (1.0 - fs->scoop_deploy_timer / ORBITAL_SCOOP_UNDEPLOY_SEC, 0.0, 1.0);
		case ORBITAL_SCOOP_STOWED:
		default:
			return 0.0;
	}
}

/* Draw sleek angled golden-cyan Precursor solar collector vanes extending from
 * the Flagship hull + shimmering solar-plasma intake streaks when DEPLOYED. */
static void
drawSolarScoopVanes (double sx, double sy, double half_len)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double f = solarScoopDeployFrac (fs);
	double hl = half_len;
	BYTE thin = 1;
	int s;

	if (fs->scoop_deploy_state == ORBITAL_SCOOP_STOWED || f <= 0.01)
		return;

	for (s = -1; s <= 1; s += 2)
	{
		double side = (double)s;
		FV_Pt quad[4];
		FV_Color sail_col;
		double rib_x0, rib_y0, rib_x1, rib_y1;

		rotateLocalPt (sx, sy, fs->heading,
				0.18 * hl, side * 0.30 * hl, &quad[0].x, &quad[0].y);
		rotateLocalPt (sx, sy, fs->heading,
				(0.18 + 0.50 * f) * hl, side * (0.30 + 1.15 * f) * hl, &quad[1].x, &quad[1].y);
		rotateLocalPt (sx, sy, fs->heading,
				(-0.34 + 0.14 * f) * hl, side * (0.34 + 0.92 * f) * hl, &quad[2].x, &quad[2].y);
		rotateLocalPt (sx, sy, fs->heading,
				-0.34 * hl, side * 0.34 * hl, &quad[3].x, &quad[3].y);

		if (fs->scoop_deploy_state == ORBITAL_SCOOP_DEPLOYED)
		{
			sail_col.r = 0xFF;
			sail_col.g = 0xC8;
			sail_col.b = 0x48;
			sail_col.a = 148;
		}
		else
		{
			sail_col.r = 0x38;
			sail_col.g = 0xC8;
			sail_col.b = 0xE8;
			sail_col.a = (uint8_t)(72 + (int)(70.0 * f));
		}
		uqmFvFillPoly (NULL, quad, 4, sail_col);

		/* Crisp golden Precursor collector frame */
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xDC, 0x60, 0xFF));
		drawViewportLine (quad[0].x, quad[0].y, quad[1].x, quad[1].y, thin);
		drawViewportLine (quad[1].x, quad[1].y, quad[2].x, quad[2].y, thin);
		drawViewportLine (quad[2].x, quad[2].y, quad[3].x, quad[3].y, thin);

		/* Cyan magnetic emitter spine down center of collector wing */
		rotateLocalPt (sx, sy, fs->heading,
				-0.08 * hl, side * 0.32 * hl, &rib_x0, &rib_y0);
		rotateLocalPt (sx, sy, fs->heading,
				(-0.08 + 0.32 * f) * hl, side * (0.32 + 1.04 * f) * hl, &rib_x1, &rib_y1);
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x58, 0xF0, 0xFF, 0xFF));
		drawViewportLine (rib_x0, rib_y0, rib_x1, rib_y1, thin);
	}
}

static void
drawSolarScoopPlasmaStream (double sx, double sy, double half_len)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double dx, dy, d_sun, ux, uy, px, py;
	int k;

	if (fs->scoop_deploy_state != ORBITAL_SCOOP_DEPLOYED)
		return;

	dx = OrbitalSys.bodies[0].x - fs->x;
	dy = OrbitalSys.bodies[0].y - fs->y;
	d_sun = hypot (dx, dy);
	ux = (d_sun > 1.0) ? (dx / d_sun) : 1.0;
	uy = (d_sun > 1.0) ? (dy / d_sun) : 0.0;
	px = -uy;
	py = ux;

	for (k = 0; k < 5; ++k)
	{
		double ph = fmod ((double)OrbitalView.frame_tick * 0.11 + (double)k * 0.21, 1.0);
		double d0 = half_len * (3.6 - 2.6 * ph);
		double d1 = d0 - half_len * 0.85;
		double lat = ((double)k - 2.0) * half_len * 0.44 * (0.45 + 0.55 * (1.0 - ph));
		double ax = sx + ux * d0 + px * lat;
		double ay = sy + uy * d0 + py * lat;
		double bx = sx + ux * d1 + px * (lat * 0.62);
		double by = sy + uy * d1 + py * (lat * 0.62);
		BYTE alpha = (BYTE)(140 + (int)(105.0 * sin (ph * M_PI)));
		if (k & 1)
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x68, 0xF2, 0xFF, alpha));
		else
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xE0, 0x58, alpha));
		drawViewportLine (ax, ay, bx, by, 1);
	}
}

/* Draws the authentic CAD-accurate vector Precursor Flagship (Vindicator)
 * defined in flagship_vector.h, reflecting installed DriveSlots, JetSlots,
 * all 16 ModuleSlots along the central spine, 3DO/PC reactor color, and live plumes. */
static void
drawVectorFlagship (void)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	FV_Ops ops = { NULL, uqmFvFillPoly, uqmFvStrokeLine, uqmFvFillCircle };
	FV_Params p;
	int sx, sy, slot;

	OrbitalView_WorldToScreen (fs->x, fs->y, &sx, &sy);

	memset (&p, 0, sizeof (p));
	p.cx = (double)sx;
	p.cy = (double)sy;
	p.half_len = flagshipHalfLenPx ();
	p.angle = fs->heading;
	p.is_red_3do = is3DO (optFlagshipColor) ? 1 : 0;
	p.throttle = fs->throttle;
	p.flicker = 0.85 + 0.30 * (double)((OrbitalView.frame_tick * 7) % 5) / 4.0;
	p.rcs_cmd = fs->rcs_cmd;
	p.retro_rcs = fs->retro_rcs_firing ? 1 : 0;
	p.show_bare_hull = 0;

	for (slot = 0; slot < NUM_DRIVE_SLOTS; ++slot)
		if (GLOBAL_SIS (DriveSlots[slot]) == FUSION_THRUSTER)
			++p.num_thrusters;
	for (slot = 0; slot < NUM_JET_SLOTS; ++slot)
		if (GLOBAL_SIS (JetSlots[slot]) == TURNING_JETS)
			++p.num_jets;
	for (slot = 0; slot < NUM_MODULE_SLOTS && slot < 16; ++slot)
		p.modules[slot] = mapSisModuleToFv (GLOBAL_SIS (ModuleSlots[slot]));

	drawSolarScoopVanes (p.cx, p.cy, p.half_len);
	FlagshipVector_Draw (&ops, &p);
	drawSolarScoopPlasmaStream (p.cx, p.cy, p.half_len);
}

static void
drawAlienVessels (void)
{
	int i;
	double u = (double)RES_SCALE (1);
	BYTE thick = (BYTE)RES_SCALE (1);

	for (i = 0; i < ORBITAL_MAX_NPCS; ++i)
	{
		const ORBITAL_NPC_SLOT *slot = &OrbitalSys.npcs[i];
		const ORBITAL_SHIP *npc;
		int sx, sy;

		if (!slot->active)
			continue;
		npc = &slot->ship;
		OrbitalView_WorldToScreen (npc->x, npc->y, &sx, &sy);
		if (sx < -40 || sx > SIS_SCREEN_WIDTH + 40
				|| sy < -40 || sy > SIS_SCREEN_HEIGHT + 40)
			continue;

		/* Engine flare behind vessel when burning */
		if (npc->throttle > 0.1)
		{
			double ex0, ey0, ex1, ey1;
			rotateLocalPt (sx, sy, npc->heading, -4.5 * u, 0.0, &ex0, &ey0);
			rotateLocalPt (sx, sy, npc->heading, -(4.5 + 5.5 * npc->throttle) * u, 0.0, &ex1, &ey1);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x70, 0x30, 0xFF));
			drawViewportLine (ex0, ey0, ex1, ey1, thick);
		}

		/* Use real rotated/tumbling UQM species icon! */
		if (slot->icon_frame)
		{
			STAMP s;
			s.origin.x = (COORD)sx;
			s.origin.y = (COORD)sy;
			s.frame = slot->icon_frame;
			DrawStamp (&s);
		}
		else
		{
			double nx0, ny0, nx1, ny1, nx2, ny2, nx3, ny3;
			rotateLocalPt (sx, sy, npc->heading,  5.0 * u,  0.0,     &nx0, &ny0);
			rotateLocalPt (sx, sy, npc->heading, -3.8 * u, -3.4 * u, &nx1, &ny1);
			rotateLocalPt (sx, sy, npc->heading, -1.6 * u,  0.0,     &nx2, &ny2);
			rotateLocalPt (sx, sy, npc->heading, -3.8 * u,  3.4 * u, &nx3, &ny3);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x50, 0x48, 0xFF));
			drawViewportLine (nx0, ny0, nx1, ny1, thick);
			drawViewportLine (nx1, ny1, nx2, ny2, thick);
			drawViewportLine (nx2, ny2, nx3, ny3, thick);
			drawViewportLine (nx3, ny3, nx0, ny0, thick);
		}
	}
}

/* ============================================================================
 * Top-Right Auto-Zooming PiP Solar Minimap & Full-Screen Tactical Map (M)
 * ============================================================================ */

static void
getMinimapRect (RECT *r)
{
	int margin = RES_SCALE (4);
	if (OrbitalView.full_map_open)
	{
		int pad = RES_SCALE (10);
		int size = (SIS_SCREEN_WIDTH < SIS_SCREEN_HEIGHT
				? SIS_SCREEN_WIDTH : SIS_SCREEN_HEIGHT) - pad * 2;
		r->corner.x = (COORD)((SIS_SCREEN_WIDTH - size) >> 1);
		r->corner.y = (COORD)((SIS_SCREEN_HEIGHT - size) >> 1);
		r->extent.width = (COORD)size;
		r->extent.height = (COORD)size;
	}
	else
	{
		int size = (SIS_SCREEN_WIDTH * 30) / 100;
		r->corner.x = (COORD)(SIS_SCREEN_WIDTH - size - margin);
		r->corner.y = (COORD)margin;
		r->extent.width = (COORD)size;
		r->extent.height = (COORD)size;
	}
}

static void
updateMinimapAutoZoom (void)
{
	double target_cx = 0.0;
	double target_cy = 0.0;
	double target_r = ORBITAL_SYSTEM_RADIUS * 1.06;

	if (!OrbitalView.full_map_open
			&& OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK
			&& OrbitalSys.flagship.orbit_lock_body == 0)
	{
		target_cx = OrbitalSys.bodies[0].x;
		target_cy = OrbitalSys.bodies[0].y;
		target_r = 2400.0;
	}
	else if (!OrbitalView.full_map_open && OrbitalSys.nearest_body >= 1)
	{
		const ORBITAL_BODY *nb = &OrbitalSys.bodies[OrbitalSys.nearest_body];
		const ORBITAL_BODY *parent = (nb->kind == ORBITAL_BODY_MOON && nb->parent_index >= 1)
				? &OrbitalSys.bodies[nb->parent_index]
				: nb;
		BOOLEAN heading_away = FALSE;

		/* If autopilot was engaged toward a different planet (or the Star/rim),
		 * immediately unzoom the PiP minimap to show the full solar system transfer! */
		if (OrbitalSys.flagship.mode == ORBITAL_MODE_AUTOPILOT)
		{
			int tgt = OrbitalSys.flagship.autopilot_target;
			if (tgt == ORBITAL_TARGET_RIM)
			{
				heading_away = TRUE;
			}
			else if (tgt >= 0 && tgt < OrbitalSys.num_bodies)
			{
				const ORBITAL_BODY *tb = &OrbitalSys.bodies[tgt];
				const ORBITAL_BODY *t_parent = (tb->kind == ORBITAL_BODY_MOON && tb->parent_index >= 1)
						? &OrbitalSys.bodies[tb->parent_index]
						: tb;
				if (t_parent->index != parent->index)
					heading_away = TRUE;
			}
			else if (ORBITAL_TARGET_IS_LAGRANGE (tgt))
			{
				const ORBITAL_LAGRANGE_PT *lp =
						&OrbitalSys.lagrange[ORBITAL_TARGET_LAGRANGE_IDX (tgt)];
				if (hypot (lp->x - parent->x, lp->y - parent->y) > 1900.0)
					heading_away = TRUE;
			}
		}

		if (!heading_away)
		{
			double d_planet = hypot (OrbitalSys.flagship.x - parent->x,
					OrbitalSys.flagship.y - parent->y);
			double zoom_start = 4800.0;
			double zoom_end = 1100.0;

			if (d_planet < zoom_start)
			{
				double t = (zoom_start - d_planet) / (zoom_start - zoom_end);
				if (t < 0.0) t = 0.0;
				if (t > 1.0) t = 1.0;
				t = t * t * (3.0 - 2.0 * t);

				target_cx = parent->x * t;
				target_cy = parent->y * t;
				target_r = (ORBITAL_SYSTEM_RADIUS * 1.06) * (1.0 - t) + 2100.0 * t;
			}
		}
	}

	OrbitalView.map_cx += (target_cx - OrbitalView.map_cx) * 0.12;
	OrbitalView.map_cy += (target_cy - OrbitalView.map_cy) * 0.12;
	OrbitalView.map_radius += (target_r - OrbitalView.map_radius) * 0.12;
}

static void
mapWorldToMinimap (const RECT *r, double wx, double wy, int *mx, int *my)
{
	double cx = (double)r->corner.x + (double)r->extent.width * 0.5;
	double cy = (double)r->corner.y + (double)r->extent.height * 0.5;
	double half = (double)r->extent.width * 0.46;
	double sc = half / OrbitalView.map_radius;

	*mx = (int)floor (cx + (wx - OrbitalView.map_cx) * sc + 0.5);
	*my = (int)floor (cy + (wy - OrbitalView.map_cy) * sc + 0.5);
}

static void
mapMinimapToWorld (const RECT *r, int mx, int my, double *wx, double *wy)
{
	double cx = (double)r->corner.x + (double)r->extent.width * 0.5;
	double cy = (double)r->corner.y + (double)r->extent.height * 0.5;
	double half = (double)r->extent.width * 0.46;
	double sc = half / OrbitalView.map_radius;

	*wx = OrbitalView.map_cx + ((double)mx - cx) / sc;
	*wy = OrbitalView.map_cy + ((double)my - cy) / sc;
}

static void
drawMinimap (void)
{
	RECT r;
	int x0, y0, x1, y1, i;
	double half, sc;
	BYTE thin = 1; /* Crisp 1px anti-aliased hairline on tactical minimap */

	if (OrbitalView.map_hidden)
		return;

	getMinimapRect (&r);
	x0 = r.corner.x + 1;
	y0 = r.corner.y + 1;
	x1 = r.corner.x + r.extent.width - 2;
	y1 = r.corner.y + r.extent.height - 2;
	half = (double)r.extent.width * 0.46;
	sc = half / OrbitalView.map_radius;

	/* Semi-opaque dark tactical backdrop */
	SetContextForeGroundColor (BUILD_COLOR_RGBA (0x06, 0x0C, 0x16, 0xDC));
	DrawFilledRectangle (&r);

	SetContextForeGroundColor (BUILD_COLOR_RGBA (0x28, 0x80, 0xA8, 0xFF));
	drawClippedLine (r.corner.x, r.corner.y, r.corner.x + r.extent.width - 1, r.corner.y,
			0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1, thin);
	drawClippedLine (r.corner.x, r.corner.y + r.extent.height - 1,
			r.corner.x + r.extent.width - 1, r.corner.y + r.extent.height - 1,
			0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1, thin);
	drawClippedLine (r.corner.x, r.corner.y, r.corner.x, r.corner.y + r.extent.height - 1,
			0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1, thin);
	drawClippedLine (r.corner.x + r.extent.width - 1, r.corner.y,
			r.corner.x + r.extent.width - 1, r.corner.y + r.extent.height - 1,
			0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1, thin);

	/* Outer system boundary ring */
	{
		int sx, sy;
		mapWorldToMinimap (&r, 0.0, 0.0, &sx, &sy);
		SetContextForeGroundColor (
				OrbitalSys.selected_target == ORBITAL_TARGET_RIM
				? BRIGHT_GREEN_COLOR
				: BUILD_COLOR_RGBA (0x18, 0x38, 0x4E, 0xFF));
		drawClippedCircle ((double)sx, (double)sy, ORBITAL_SYSTEM_RADIUS * sc,
				x0, y0, x1, y1, TRUE, thin);
	}

	/* Orbit rings */
	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		const ORBITAL_BODY *p;
		int px, py;

		if (b->parent_index < 0)
			continue;
		if (b->kind == ORBITAL_BODY_MOON && OrbitalView.map_radius > 9000.0
				&& !OrbitalView.full_map_open)
			continue;

		p = &OrbitalSys.bodies[b->parent_index];
		mapWorldToMinimap (&r, p->x, p->y, &px, &py);
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x1E, 0x3C, 0x52, 0xFF));
		drawClippedCircle ((double)px, (double)py, b->orbit_dist * sc,
				x0, y0, x1, y1, FALSE, thin);
	}

	/* Lagrange L1 / L2 / L4 / L5 Jump pockets */
	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[i];
		BOOLEAN is_trojan = (BOOLEAN)(lp->kind == 4 || lp->kind == 5);
		BOOLEAN is_llocked = (OrbitalSys.flagship.mode == ORBITAL_MODE_LAGRANGE_LOCK
				&& OrbitalSys.flagship.lagrange_lock_idx == i);
		BOOLEAN is_selected = (OrbitalSys.selected_target == ORBITAL_TARGET_MAKE_LAGRANGE (i));
		int lx, ly;

		/* Compact PiP minimap shows ONLY L1/L2 + any currently locked or selected point */
		if (!OrbitalView.full_map_open && is_trojan && !is_llocked && !is_selected)
			continue;

		mapWorldToMinimap (&r, lp->x, lp->y, &lx, &ly);
		if (lx >= x0 && lx <= x1 && ly >= y0 && ly <= y1)
		{
			int sz = (is_llocked || is_selected) ? RES_SCALE (2) : RES_SCALE (1);
			int dx = (is_llocked || is_selected) ? (lx - (sz >> 1)) : lx;
			int dy = (is_llocked || is_selected) ? (ly - (sz >> 1)) : ly;
			RECT dot;

			if (dx < x0) dx = x0;
			if (dy < y0) dy = y0;
			if (dx + sz - 1 > x1) dx = x1 - sz + 1;
			if (dy + sz - 1 > y1) dy = y1 - sz + 1;

			if (is_selected)
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
			else if (is_llocked)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x60, 0xFF, 0xE0, 0xFF));
			else if (is_trojan)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x1E, 0x74, 0x86, 0xFF));
			else
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x28, 0xB8, 0xE0, 0xFF));

			dot.corner.x = (COORD)dx;
			dot.corner.y = (COORD)dy;
			dot.extent.width = (COORD)sz;
			dot.extent.height = (COORD)sz;
			DrawFilledRectangle (&dot);

			if (is_selected)
			{
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
				drawClippedCircle ((double)lx, (double)ly, (double)RES_SCALE (3),
						x0, y0, x1, y1, FALSE, thin);
				if (OrbitalView.full_map_open && ly + RES_SCALE (9) <= y1 - RES_SCALE (2))
				{
					char llabel[48];
					formatLagrangeLabel (i, llabel, sizeof (llabel));
					drawSmallText (lx, ly + RES_SCALE (9), llabel,
							BRIGHT_GREEN_COLOR, ALIGN_CENTER);
				}
			}
		}
	}

	/* Celestial bodies */
	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		int bx, by;
		double mr;

		if (b->kind == ORBITAL_BODY_MOON && OrbitalView.map_radius > 11000.0
				&& !OrbitalView.full_map_open
				&& OrbitalSys.selected_target != i && hovered_body != i)
			continue;

		mapWorldToMinimap (&r, b->x, b->y, &bx, &by);
		if (bx < x0 || bx > x1 || by < y0 || by > y1)
			continue;

		if (b->kind == ORBITAL_BODY_STAR)
			mr = (double)RES_SCALE (3);
		else if (b->kind == ORBITAL_BODY_PLANET)
			mr = (double)RES_SCALE (b->is_gas_giant ? 2 : 1) + (OrbitalView.full_map_open ? RES_SCALE (1) : 0);
		else
			mr = (double)RES_SCALE (1);

		SetContextForeGroundColor (b->fill_color);
		drawClippedDisc ((double)bx, (double)by, mr, x0, y0, x1, y1);

		if (OrbitalSys.flagship.mode == ORBITAL_MODE_MANUAL
				&& OrbitalSys.flagship.assist_body == i)
		{
			BOOLEAN fon = (BOOLEAN)(OrbitalSys.flagship.assist_active
					|| fmod (OrbitalSys.flagship.assist_flash_timer, 0.50) < 0.25);
			if (fon)
			{
				SetContextForeGroundColor (OrbitalSys.flagship.assist_active
						? BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF)
						: BUILD_COLOR_RGBA (0xFF, 0xE8, 0x48, 0xFF));
				drawClippedCircle ((double)bx, (double)by, mr + (double)RES_SCALE (4),
						x0, y0, x1, y1, FALSE, IS_HD ? 2 : thin);
			}
		}
		else if (OrbitalSys.selected_target == i || hovered_body == i)
		{
			SetContextForeGroundColor (OrbitalSys.selected_target == i
					? BRIGHT_GREEN_COLOR
					: BUILD_COLOR_RGBA (0x80, 0xF0, 0xFF, 0xFF));
			drawClippedCircle ((double)bx, (double)by, mr + (double)RES_SCALE (3),
					x0, y0, x1, y1, FALSE, thin);
		}

		if (OrbitalView.full_map_open
				&& (b->kind == ORBITAL_BODY_PLANET || hovered_body == i || OrbitalSys.selected_target == i))
		{
			drawSmallText (bx, by + (int)mr + RES_SCALE (7), b->label,
					OrbitalSys.selected_target == i ? BRIGHT_GREEN_COLOR
					: (hovered_body == i ? WHITE_COLOR : BUILD_COLOR_RGBA (0x80, 0x98, 0xB0, 0xFF)),
					ALIGN_CENTER);
		}
	}

	/* Alien fleets on minimap */
	SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x48, 0x48, 0xFF));
	for (i = 0; i < ORBITAL_MAX_NPCS; ++i)
	{
		int nx, ny;
		if (!OrbitalSys.npcs[i].active)
			continue;
		mapWorldToMinimap (&r, OrbitalSys.npcs[i].ship.x, OrbitalSys.npcs[i].ship.y, &nx, &ny);
		if (nx >= x0 && nx <= x1 && ny >= y0 && ny <= y1)
		{
			RECT dot = { { (COORD)(nx - RES_SCALE (1)), (COORD)(ny - RES_SCALE (1)) },
					{ (COORD)RES_SCALE (2), (COORD)RES_SCALE (2) } };
			DrawFilledRectangle (&dot);
		}
	}

	/* Flagship predicted path & blip on minimap */
	{
		int fx, fy;
		mapWorldToMinimap (&r, OrbitalSys.flagship.x, OrbitalSys.flagship.y, &fx, &fy);

		if (OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK
				&& OrbitalSys.flagship.orbit_lock_body >= 0
				&& OrbitalSys.flagship.orbit_lock_body < OrbitalSys.num_bodies)
		{
			/* Locked in orbit: show only the exact bright-green stable orbit ring */
			const ORBITAL_BODY *lb = &OrbitalSys.bodies[OrbitalSys.flagship.orbit_lock_body];
			int lbx, lby;
			mapWorldToMinimap (&r, lb->x, lb->y, &lbx, &lby);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x40, 0xFF, 0x78, 0xFF));
			drawClippedCircle ((double)lbx, (double)lby, lb->orbit_radius * sc,
					x0, y0, x1, y1, FALSE, thin);
		}
		else if (OrbitalSys.num_predict > 1)
		{
			int px = fx, py = fy;
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x38, 0xA8, 0xC8, 0xFF));
			for (i = 0; i < OrbitalSys.num_predict; ++i)
			{
				int nx, ny;
				mapWorldToMinimap (&r, OrbitalSys.predict[i].x, OrbitalSys.predict[i].y, &nx, &ny);
				if (nx != px || ny != py)
				{
					drawClippedLine (px, py, nx, ny, x0, y0, x1, y1, thin);
					px = nx;
					py = ny;
				}
			}
		}

		/* Full planned cross-space AI dotted trajectory drawn OVER the projected line on minimap */
		if (OrbitalSys.flagship.mode == ORBITAL_MODE_AUTOPILOT
				&& OrbitalSys.plan.valid
				&& OrbitalSys.plan.num_pts > 1)
		{
			const ORBITAL_FLIGHT_PLAN *pl = &OrbitalSys.plan;
			double dot_step = (double)RES_SCALE (1) * 3.8;
			double dash_len = (double)RES_SCALE (1) * 1.6;
			double accum = 0.0;
			double prev_mx = (double)fx, prev_my = (double)fy;
			int dots_drawn = 0;
			int hk;

			for (i = 1; i < pl->num_pts; ++i)
			{
				int nx, ny;
				Color dcol = BUILD_COLOR_RGBA (0x68, 0xFF, 0xD4, 0xFF);

				if (pl->pts[i].t <= pl->elapsed_sec)
					continue;

				mapWorldToMinimap (&r, pl->pts[i].x, pl->pts[i].y, &nx, &ny);

				if (pl->active_hop <= 0 && pl->num_hops >= 1 && !pl->hops[0].passed
						&& pl->pts[i].t <= pl->hops[0].eta)
					dcol = BUILD_COLOR_RGBA (0xFF, 0xD0, 0x48, 0xFF);
				else if (pl->active_hop <= 1 && pl->num_hops >= 2 && !pl->hops[1].passed
						&& pl->pts[i].t <= pl->hops[1].eta)
					dcol = BUILD_COLOR_RGBA (0xFF, 0x98, 0x38, 0xFF);
				SetContextForeGroundColor (dcol);

				drawClippedDashedSegment (prev_mx, prev_my, (double)nx, (double)ny,
						x0, y0, x1, y1, thin, dot_step, dash_len, &accum, &dots_drawn, 220);
				prev_mx = (double)nx;
				prev_my = (double)ny;
			}

			for (hk = pl->active_hop; hk < pl->num_hops; ++hk)
			{
				if (!pl->hops[hk].passed && pl->hops[hk].eta > 0.2)
				{
					int smx, smy;
					mapWorldToMinimap (&r, pl->hops[hk].x, pl->hops[hk].y, &smx, &smy);
					SetContextForeGroundColor ((hk == 0)
							? BUILD_COLOR_RGBA (0xFF, 0xD0, 0x48, 0xFF)
							: BUILD_COLOR_RGBA (0xFF, 0x98, 0x38, 0xFF));
					drawClippedDisc ((double)smx, (double)smy, (double)RES_SCALE (2), x0, y0, x1, y1);
				}
			}
			if ((pl->target_body >= 0 && pl->target_body < OrbitalSys.num_bodies)
					|| ORBITAL_TARGET_IS_LAGRANGE (pl->target_body))
			{
				int imx, imy;
				mapWorldToMinimap (&r, pl->intercept_x, pl->intercept_y, &imx, &imy);
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x68, 0xFF, 0xD4, 0xFF));
				drawClippedCircle ((double)imx, (double)imy, (double)RES_SCALE (3),
						x0, y0, x1, y1, FALSE, thin);
			}
		}

		if (fx >= x0 && fx <= x1 && fy >= y0 && fy <= y1)
		{
			double flen = (double)RES_SCALE (6);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x70, 0xE8, 0xFF, 0xFF));
			drawClippedLine ((double)fx, (double)fy,
					(double)fx + cos (OrbitalSys.flagship.heading) * flen,
					(double)fy + sin (OrbitalSys.flagship.heading) * flen,
					x0, y0, x1, y1, thin);
			SetContextForeGroundColor (WHITE_COLOR);
			drawClippedDisc ((double)fx, (double)fy, (double)RES_SCALE (2), x0, y0, x1, y1);
		}
	}

	drawSmallText (r.corner.x + RES_SCALE (3),
			r.corner.y + r.extent.height - RES_SCALE (2),
			OrbitalView.full_map_open ? "TACTICAL MAP [M] - CLICK TARGET" : "MAP [M]",
			BUILD_COLOR_RGBA (0x60, 0xA8, 0xC8, 0xFF), ALIGN_LEFT);
}

/* ============================================================================
 * Compact Corner HUD Readouts
 * ============================================================================ */

static void
drawHud (void)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	char buf[96];
	char mode_buf[32];
	int x = RES_SCALE (4);
	int y = RES_SCALE (9);
	int line_h = RES_SCALE (9);
	double speed = hypot (fs->vx, fs->vy);
	const char *mode_str;
	Color mode_col;

	switch (fs->mode)
	{
		case ORBITAL_MODE_ORBIT_LOCK:
			if (fs->orbit_lock_body == 0)
			{
				switch (fs->scoop_deploy_state)
				{
					case ORBITAL_SCOOP_DEPLOYING:
						mode_str = "SCOOP DEPLOYING";
						mode_col = BUILD_COLOR_RGBA (0xFF, 0xC8, 0x48, 0xFF);
						break;
					case ORBITAL_SCOOP_DEPLOYED:
						mode_str = "SOLAR SCOOPING";
						mode_col = BUILD_COLOR_RGBA (0xFF, 0xE8, 0x58, 0xFF);
						break;
					case ORBITAL_SCOOP_UNDEPLOYING:
						mode_str = "SCOOP RETRACTING";
						mode_col = BUILD_COLOR_RGBA (0xFF, 0xB8, 0x40, 0xFF);
						break;
					case ORBITAL_SCOOP_STOWED:
					default:
						mode_str = "SOLAR ORBIT";
						mode_col = BRIGHT_GREEN_COLOR;
						break;
				}
			}
			else
			{
				mode_str = fs->orbit_settled ? "STABLE ORBIT" : "ORBIT INSERTION";
				mode_col = BRIGHT_GREEN_COLOR;
			}
			break;
		case ORBITAL_MODE_LAGRANGE_LOCK:
			if (fs->lagrange_lock_idx >= 0
					&& fs->lagrange_lock_idx < OrbitalSys.num_lagrange)
			{
				BYTE lkind = OrbitalSys.lagrange[fs->lagrange_lock_idx].kind;
				if (lkind == 1 || lkind == 2 || lkind == 4 || lkind == 5)
				{
					snprintf (mode_buf, sizeof (mode_buf),
							"LAGRANGE LOCK (L%u)", (unsigned int)lkind);
					mode_str = mode_buf;
				}
				else
					mode_str = "LAGRANGE LOCK";
			}
			else
			{
				mode_str = "LAGRANGE LOCK";
			}
			mode_col = BUILD_COLOR_RGBA (0x50, 0xFF, 0xE0, 0xFF);
			break;
		case ORBITAL_MODE_AUTOPILOT:
			mode_str = "AUTOPILOT";
			mode_col = BUILD_COLOR_RGBA (0x60, 0xFF, 0xA0, 0xFF);
			break;
		case ORBITAL_MODE_RETRO_BRAKE:
			if (fs->retro_rcs_firing)
			{
				mode_str = "RETRO JETS";
				mode_col = BUILD_COLOR_RGBA (0x70, 0xE8, 0xFF, 0xFF);
			}
			else
			{
				mode_str = fs->retro_holding ? "STATION HOLD" : "RETRO BRAKE";
				mode_col = BUILD_COLOR_RGBA (0xFF, 0xC8, 0x48, 0xFF);
			}
			break;
		case ORBITAL_MODE_MANUAL:
		default:
			if (fs->assist_body >= 0 && fs->assist_body < OrbitalSys.num_bodies)
			{
				mode_str = fs->assist_active ? "ORBIT ASSIST" : "ASSIST LOCKING";
				mode_col = fs->assist_active
						? BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF)
						: BUILD_COLOR_RGBA (0xFF, 0xE0, 0x48, 0xFF);
			}
			else
			{
				mode_str = "MANUAL";
				mode_col = BUILD_COLOR_RGBA (0x88, 0xD8, 0xFF, 0xFF);
			}
			break;
	}

	drawSmallText (x, y, mode_str, mode_col, ALIGN_LEFT);
	y += line_h;

	if (OrbitalSys.scoop_active)
	{
		double scoop_gauge = (OrbitalSys.scoop_rate > 0.0)
				? (OrbitalSys.scoop_rate / (double)FUEL_TANK_SCALE) : 0.0;
		Color vel_col = (OrbitalSys.scoop_rate >= 10.0)
				? BUILD_COLOR_RGBA (0xFF, 0xE0, 0x68, 0xFF)
				: BUILD_COLOR_RGBA (0xB0, 0xC8, 0xDC, 0xFF);
		snprintf (buf, sizeof (buf), "VEL %.0f [SCOOP +%.2f/s]",
				speed, scoop_gauge);
		drawSmallText (x, y, buf, vel_col, ALIGN_LEFT);
	}
	else
	{
		snprintf (buf, sizeof (buf), "VEL %.0f", speed);
		drawSmallText (x, y, buf, BUILD_COLOR_RGBA (0xB0, 0xC8, 0xDC, 0xFF), ALIGN_LEFT);
	}
	y += line_h;

	if (OrbitalSys.selected_target == ORBITAL_TARGET_RIM)
	{
		snprintf (buf, sizeof (buf), "TGT: SYSTEM RIM%s",
				OrbitalSys.boresight_mode ? " [BEAM]" : "");
		drawSmallText (x, y, buf,
				BUILD_COLOR_RGBA (0x80, 0xD0, 0xA0, 0xFF), ALIGN_LEFT);
	}
	else if (OrbitalSys.selected_target >= 0
			&& OrbitalSys.selected_target < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *tb = &OrbitalSys.bodies[OrbitalSys.selected_target];
		double d = hypot (fs->x - tb->x, fs->y - tb->y);
		snprintf (buf, sizeof (buf), "TGT: %s (%.0f)%s", tb->label, d,
				OrbitalSys.boresight_mode ? " [BEAM]" : "");
		drawSmallText (x, y, buf, BUILD_COLOR_RGBA (0x80, 0xD8, 0x98, 0xFF), ALIGN_LEFT);
	}
	else if (ORBITAL_TARGET_IS_LAGRANGE (OrbitalSys.selected_target))
	{
		int lidx = ORBITAL_TARGET_LAGRANGE_IDX (OrbitalSys.selected_target);
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[lidx];
		double d = hypot (fs->x - lp->x, fs->y - lp->y);
		char llabel[48];
		formatLagrangeLabel (lidx, llabel, sizeof (llabel));
		snprintf (buf, sizeof (buf), "TGT: %s (%.0f)%s", llabel, d,
				OrbitalSys.boresight_mode ? " [BEAM]" : "");
		drawSmallText (x, y, buf, BUILD_COLOR_RGBA (0x80, 0xD8, 0x98, 0xFF), ALIGN_LEFT);
	}
	else if (OrbitalSys.boresight_mode)
	{
		drawSmallText (x, y, "TGT: BEAM SCAN [T]",
				BUILD_COLOR_RGBA (0x48, 0xD8, 0xF8, 0xFF), ALIGN_LEFT);
	}

	if (!OrbitalView.bridge_view && fabs (OrbitalView.zoom_mod - 1.0) > 0.02)
	{
		y += line_h;
		if (OrbitalView.zoom_mod >= 10.0)
			snprintf (buf, sizeof (buf), "ZOOM %.0fx [0:AUTO]", OrbitalView.zoom_mod);
		else if (OrbitalView.zoom_mod >= 1.0)
			snprintf (buf, sizeof (buf), "ZOOM %.1fx [0:AUTO]", OrbitalView.zoom_mod);
		else
			snprintf (buf, sizeof (buf), "ZOOM %.2fx [0:AUTO]", OrbitalView.zoom_mod);
		drawSmallText (x, y, buf, BUILD_COLOR_RGBA (0x78, 0xC8, 0xF0, 0xFF), ALIGN_LEFT);
	}

	{
		int by = SIS_SCREEN_HEIGHT - (OrbitalView.bridge_view ? RES_SCALE (20) : RES_SCALE (5));
		if (OrbitalView.bridge_view && fs->scoop_deploy_state != ORBITAL_SCOOP_STOWED)
			by -= RES_SCALE (5);

		if (fs->mode == ORBITAL_MODE_ORBIT_LOCK && fs->orbit_lock_body == 0)
		{
			if (fs->scoop_deploy_state == ORBITAL_SCOOP_DEPLOYING)
			{
				double rem = ORBITAL_SCOOP_DEPLOY_SEC - fs->scoop_deploy_timer;
				if (rem < 0.0) rem = 0.0;
				snprintf (buf, sizeof (buf),
						"DEPLOYING SOLAR SCOOP %.1fs - ORBIT LOCKED", rem);
				drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
						BUILD_COLOR_RGBA (0xFF, 0xC8, 0x48, 0xFF), ALIGN_CENTER);
			}
			else if (fs->scoop_deploy_state == ORBITAL_SCOOP_DEPLOYED)
			{
				if (GLOBAL_SIS (FuelOnBoard) >= GetFuelTankCapacity ())
				{
					drawSmallText (SIS_SCREEN_WIDTH >> 1, by,
							"TANKS FULL - ENTER: UNDEPLOY SCOOP (15s)",
							BUILD_COLOR_RGBA (0x60, 0xFF, 0xA0, 0xFF), ALIGN_CENTER);
				}
				else
				{
					double scoop_gauge = (OrbitalSys.scoop_rate > 0.0)
							? (OrbitalSys.scoop_rate / (double)FUEL_TANK_SCALE) : 0.0;
					snprintf (buf, sizeof (buf),
							"DEDICATED SOLAR SCOOP (+%.2f/s) - ENTER: UNDEPLOY (15s)",
							scoop_gauge);
					drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
							BUILD_COLOR_RGBA (0xFF, 0xE8, 0x58, 0xFF), ALIGN_CENTER);
				}
			}
			else if (fs->scoop_deploy_state == ORBITAL_SCOOP_UNDEPLOYING)
			{
				double rem = ORBITAL_SCOOP_UNDEPLOY_SEC - fs->scoop_deploy_timer;
				if (rem < 0.0) rem = 0.0;
				if (!optInfiniteFuel
						&& GLOBAL_SIS (FuelOnBoard) >= GetFuelTankCapacity ())
				{
					snprintf (buf, sizeof (buf),
							"TANKS FULL - RETRACTING SCOOP %.1fs (ORBIT LOCKED)",
							rem);
					drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
							BUILD_COLOR_RGBA (0x60, 0xFF, 0xA0, 0xFF), ALIGN_CENTER);
				}
				else
				{
					snprintf (buf, sizeof (buf),
							"RETRACTING SOLAR SCOOP %.1fs - ORBIT LOCKED", rem);
					drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
							BUILD_COLOR_RGBA (0xFF, 0xB8, 0x40, 0xFF), ALIGN_CENTER);
				}
			}
			else if (OrbitalSys.selected_target == 0)
			{
				if (!optInfiniteFuel
						&& GLOBAL_SIS (FuelOnBoard) >= GetFuelTankCapacity ())
				{
					drawSmallText (SIS_SCREEN_WIDTH >> 1, by,
							"SOLAR ORBIT (STAR) - TANKS FULL / TAB: NEXT",
							BUILD_COLOR_RGBA (0x60, 0xFF, 0xA0, 0xFF), ALIGN_CENTER);
				}
				else
				{
					drawSmallText (SIS_SCREEN_WIDTH >> 1, by,
							"SOLAR ORBIT (STAR) - ENTER: DEPLOY SCOOP (10s) / TAB: NEXT",
							BRIGHT_GREEN_COLOR, ALIGN_CENTER);
				}
			}
			else
			{
				char tgt_buf[48];
				const char *tgt_name;
				if (OrbitalSys.selected_target == ORBITAL_TARGET_RIM)
					tgt_name = "SYSTEM RIM";
				else if (OrbitalSys.selected_target >= 0
						&& OrbitalSys.selected_target < OrbitalSys.num_bodies)
					tgt_name = OrbitalSys.bodies[OrbitalSys.selected_target].label;
				else if (ORBITAL_TARGET_IS_LAGRANGE (OrbitalSys.selected_target))
				{
					formatLagrangeLabel (ORBITAL_TARGET_LAGRANGE_IDX (OrbitalSys.selected_target),
							tgt_buf, sizeof (tgt_buf));
					tgt_name = tgt_buf;
				}
				else
					tgt_name = "TARGET";
				snprintf (buf, sizeof (buf), "SOLAR ORBIT (STAR) - ENTER: AUTOPILOT -> %s",
						tgt_name);
				drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
						BUILD_COLOR_RGBA (0x80, 0xF0, 0xB8, 0xFF), ALIGN_CENTER);
			}
			by -= line_h;
		}
		else if (Orbital_CanEnterOrbit ())
		{
			const ORBITAL_BODY *lb = &OrbitalSys.bodies[fs->orbit_lock_body];
			snprintf (buf, sizeof (buf), "ORBIT (%s) - ENTER: SCAN / TAB: NEXT", lb->label);
			drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
					BRIGHT_GREEN_COLOR, ALIGN_CENTER);
			by -= line_h;
		}
		else if (Orbital_GetLockedBody () >= 1)
		{
			const ORBITAL_BODY *lb = &OrbitalSys.bodies[fs->orbit_lock_body];
			char tgt_buf[48];
			const char *tgt_name;
			if (OrbitalSys.selected_target == ORBITAL_TARGET_RIM)
				tgt_name = "SYSTEM RIM";
			else if (OrbitalSys.selected_target >= 0
					&& OrbitalSys.selected_target < OrbitalSys.num_bodies)
				tgt_name = OrbitalSys.bodies[OrbitalSys.selected_target].label;
			else if (ORBITAL_TARGET_IS_LAGRANGE (OrbitalSys.selected_target))
			{
				formatLagrangeLabel (ORBITAL_TARGET_LAGRANGE_IDX (OrbitalSys.selected_target),
						tgt_buf, sizeof (tgt_buf));
				tgt_name = tgt_buf;
			}
			else
				tgt_name = "TARGET";
			snprintf (buf, sizeof (buf), "ORBIT (%s) - ENTER: AUTOPILOT -> %s",
					lb->label, tgt_name);
			drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
					BUILD_COLOR_RGBA (0x80, 0xF0, 0xB8, 0xFF), ALIGN_CENTER);
			by -= line_h;
		}

		else if (fs->mode == ORBITAL_MODE_AUTOPILOT && OrbitalSys.plan.valid)
		{
			const ORBITAL_FLIGHT_PLAN *pl = &OrbitalSys.plan;
			char tgt_buf[48];
			const char *tgt_name;
			double rem_eta = pl->eta_sec - pl->elapsed_sec;
			if (pl->target_body == ORBITAL_TARGET_RIM)
				tgt_name = "SYSTEM RIM";
			else if (pl->target_body >= 0 && pl->target_body < OrbitalSys.num_bodies)
				tgt_name = OrbitalSys.bodies[pl->target_body].label;
			else if (ORBITAL_TARGET_IS_LAGRANGE (pl->target_body))
			{
				formatLagrangeLabel (ORBITAL_TARGET_LAGRANGE_IDX (pl->target_body),
						tgt_buf, sizeof (tgt_buf));
				tgt_name = tgt_buf;
			}
			else
				tgt_name = "TARGET";
			if (rem_eta < 0.0)
				rem_eta = 0.0;
			if (pl->num_hops >= 2 && pl->active_hop == 0
					&& pl->hops[0].body_idx >= 0 && pl->hops[0].body_idx < OrbitalSys.num_bodies
					&& pl->hops[1].body_idx >= 0 && pl->hops[1].body_idx < OrbitalSys.num_bodies)
			{
				snprintf (buf, sizeof (buf), "AP -> %s [MGA: %s -> %s] ETA %.0fs",
						tgt_name,
						OrbitalSys.bodies[pl->hops[0].body_idx].label,
						OrbitalSys.bodies[pl->hops[1].body_idx].label,
						rem_eta);
				drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
						BUILD_COLOR_RGBA (0xFF, 0xD0, 0x48, 0xFF), ALIGN_CENTER);
			}
			else if (pl->slingshot_body >= 0 && pl->slingshot_body < OrbitalSys.num_bodies
					&& !pl->slingshot_passed)
			{
				snprintf (buf, sizeof (buf), "AP -> %s [SLINGSHOT: %s] ETA %.0fs",
						tgt_name, OrbitalSys.bodies[pl->slingshot_body].label, rem_eta);
				drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
						BUILD_COLOR_RGBA (0xFF, 0xD4, 0x60, 0xFF), ALIGN_CENTER);
			}
			else
			{
				snprintf (buf, sizeof (buf), "AP -> %s  ETA %.0fs", tgt_name, rem_eta);
				drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
						BUILD_COLOR_RGBA (0x68, 0xFF, 0xD4, 0xFF), ALIGN_CENTER);
			}
			by -= line_h;
		}
		else if (fs->mode == ORBITAL_MODE_MANUAL
				&& fs->assist_body >= 0
				&& fs->assist_body < OrbitalSys.num_bodies)
		{
			const ORBITAL_BODY *ab = &OrbitalSys.bodies[fs->assist_body];
			if (fs->assist_active)
			{
				snprintf (buf, sizeof (buf), "ORBIT INSERTION ASSIST (%s) - STEER TO CANCEL",
						ab->label);
				drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
						BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF), ALIGN_CENTER);
			}
			else
			{
				int flash_num = (int)(fs->assist_flash_timer / 0.50) + 1;
				if (flash_num > 3) flash_num = 3;
				snprintf (buf, sizeof (buf), "APPROACH DETECTED (%s) [%d/3] - STEER TO CANCEL",
						ab->label, flash_num);
				drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
						BUILD_COLOR_RGBA (0xFF, 0xE0, 0x48, 0xFF), ALIGN_CENTER);
			}
			by -= line_h;
		}

		if (OrbitalSys.jump_available)
		{
			drawSmallText (SIS_SCREEN_WIDTH >> 1, by,
					"JUMP AVAILABLE - [J/ALT]: HYPERSPACE",
					BUILD_COLOR_RGBA (0x50, 0xF0, 0xFF, 0xFF), ALIGN_CENTER);
		}
	}
}

/* ============================================================================
 * First-Person Precursor Bridge / Cockpit View (V)
 * Classic Frontier/Elite-style 3D perspective projection over the 2D orbital
 * plane: 360-degree yawing starfield, depth-sorted HD planets/shadows/rings,
 * 3D perspective orbit rings & dotted Lambert/MGA autopilot highway,
 * prograde/retrograde canopy markers, heading compass tape, and clickable view.
 * ============================================================================ */

typedef struct
{
	double fx, fy;       /* Forward unit vector (along camera look direction) */
	double rx, ry;       /* Right unit vector (screen +X direction) */
	double cam_x, cam_y; /* World position of bridge camera */
	double cam_elev;     /* Elevation above the ecliptic plane (OU) */
	double cos_p, sin_p; /* Gentle downward pitch angle */
	double cos_r, sin_r; /* Subtle dynamic roll angle when turning */
	double focal;        /* Perspective focal length (pixels) */
	double cx, cy;       /* Horizon vanishing point (pixels) */
	double near_z;       /* Near clip plane (OU) */
	double look_heading; /* World yaw angle this camera looks toward */
	int view_w, view_h;  /* Active viewport dimensions (pixels) */
	BOOLEAN is_rear;     /* TRUE for compact aft rear-view deck monitor */
	BOOLEAN mirror_x;    /* TRUE for horizontal mirror orientation (port=left) */
} BRIDGE_CAM;

static void
getBridgeRearViewRect (RECT *r)
{
	int w = SIS_SCREEN_WIDTH;
	int h = SIS_SCREEN_HEIGHT;
	int rv_w = (w * 58) / 100;
	int rv_y1 = h - RES_SCALE (38);
	int min_y0 = (int)(h * 0.56);
	int rv_h = (h * 24) / 100;
	int rv_y0 = rv_y1 - rv_h;

	if (rv_y0 < min_y0)
	{
		rv_y0 = min_y0;
		rv_h = rv_y1 - rv_y0;
	}
	if (rv_h < RES_SCALE (24))
	{
		rv_h = RES_SCALE (24);
		rv_y0 = rv_y1 - rv_h;
	}
	r->corner.x = (COORD)((w - rv_w) >> 1);
	r->corner.y = (COORD)rv_y0;
	r->extent.width = (COORD)rv_w;
	r->extent.height = (COORD)rv_h;
}

static void
setupBridgeCamera (BRIDGE_CAM *bc)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double w = (double)SIS_SCREEN_WIDTH;
	double h = (double)SIS_SCREEN_HEIGHT;
	double elev = 58.0;
	double pitch = 0.058;
	double zoom_scale = 1.0;

	/* Lower bridge elevation slightly when orbiting close to a small moon/station
	 * so its horizon & curvature fill the canopy naturally. */
	if (fs->mode == ORBITAL_MODE_ORBIT_LOCK
			&& fs->orbit_lock_body >= 0
			&& fs->orbit_lock_body < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *lb = &OrbitalSys.bodies[fs->orbit_lock_body];
		if (lb->kind == ORBITAL_BODY_STAR)
		{
			elev = 54.0;
			pitch = 0.048;
		}
		else
		{
			elev = (lb->kind == ORBITAL_BODY_MOON) ? 26.0 : 42.0;
			pitch = 0.045;
		}
	}
	else if (OrbitalSys.nearest_dist < 400.0)
	{
		double t = OrbitalSys.nearest_dist / 400.0;
		elev = 28.0 + 30.0 * t;
	}

	/* Allow 0/-/= zoom modifier to act as bridge telephoto / wide-FOV optics */
	if (OrbitalView.zoom_mod > 1e-6)
	{
		zoom_scale = pow (OrbitalView.zoom_mod, 0.42);
		if (zoom_scale < 0.55) zoom_scale = 0.55;
		if (zoom_scale > 3.60) zoom_scale = 3.60;
	}

	bc->fx = cos (fs->heading);
	bc->fy = sin (fs->heading);
	bc->rx = -bc->fy;
	bc->ry = bc->fx;
	bc->cam_x = fs->x;
	bc->cam_y = fs->y;
	bc->cam_elev = elev;
	bc->cos_p = cos (pitch);
	bc->sin_p = sin (pitch);
	bc->cos_r = cos (OrbitalView.bridge_roll);
	bc->sin_r = sin (OrbitalView.bridge_roll);
	/* ~78 deg base horizontal FOV */
	bc->focal = (w * 0.5 / 0.81) * zoom_scale;
	bc->cx = w * 0.5;
	bc->cy = h * 0.435;
	bc->near_z = 5.0;
	bc->look_heading = fs->heading;
	bc->view_w = SIS_SCREEN_WIDTH;
	bc->view_h = SIS_SCREEN_HEIGHT;
	bc->is_rear = FALSE;
	bc->mirror_x = FALSE;
}

static void
setupBridgeRearCamera (BRIDGE_CAM *rc, const BRIDGE_CAM *fwd_bc, int rv_w, int rv_h)
{
	double rear_zoom = 1.0;

	if (OrbitalView.zoom_mod > 1e-6)
	{
		double z = pow (OrbitalView.zoom_mod, 0.42);
		rear_zoom = 1.0 + (z - 1.0) * 0.25;
		if (rear_zoom < 0.85) rear_zoom = 0.85;
		if (rear_zoom > 1.50) rear_zoom = 1.50;
	}

	/* Mirrored aft camera: looking 180 deg behind ship with port on left &
	 * starboard on right so steering left/right shifts the prograde marker
	 * left/right naturally during flip-and-burn deceleration. */
	rc->fx = -fwd_bc->fx;
	rc->fy = -fwd_bc->fy;
	rc->rx = fwd_bc->rx;
	rc->ry = fwd_bc->ry;
	rc->cam_x = fwd_bc->cam_x;
	rc->cam_y = fwd_bc->cam_y;
	rc->cam_elev = fwd_bc->cam_elev;
	rc->cos_p = fwd_bc->cos_p;
	rc->sin_p = fwd_bc->sin_p;
	rc->cos_r = fwd_bc->cos_r;
	rc->sin_r = fwd_bc->sin_r;
	/* Wide ~91 deg aft situational FOV */
	rc->focal = ((double)rv_w * 0.5 / 1.02) * rear_zoom;
	rc->cx = (double)rv_w * 0.5;
	rc->cy = (double)rv_h * 0.46;
	rc->near_z = 5.0;
	rc->look_heading = Orbital_WrapAngle (OrbitalSys.flagship.heading + M_PI);
	rc->view_w = rv_w;
	rc->view_h = rv_h;
	rc->is_rear = TRUE;
	rc->mirror_x = TRUE;
}

static void
bridgeWorldToCam (const BRIDGE_CAM *bc, double wx, double wy, double wz,
		double *ox, double *oy, double *oz)
{
	double dx = wx - bc->cam_x;
	double dy = wy - bc->cam_y;
	double fwd = dx * bc->fx + dy * bc->fy;
	double right = dx * bc->rx + dy * bc->ry;
	double down = bc->cam_elev - wz;

	*ox = right;
	*oy = down * bc->cos_p - fwd * bc->sin_p;
	*oz = fwd * bc->cos_p + down * bc->sin_p;
}

static BOOLEAN
bridgeProjectCam (const BRIDGE_CAM *bc, double px, double py, double pz,
		double *sx, double *sy)
{
	double inv_z, rx, ry;
	if (pz <= bc->near_z)
		return FALSE;
	inv_z = bc->focal / pz;
	rx = (px * bc->cos_r - py * bc->sin_r) * inv_z;
	ry = (px * bc->sin_r + py * bc->cos_r) * inv_z;
	*sx = bc->cx + rx;
	*sy = bc->cy + ry;
	return TRUE;
}

static BOOLEAN
bridgeProjectWorld (const BRIDGE_CAM *bc, double wx, double wy, double wz,
		double *sx, double *sy, double *out_z)
{
	double px, py, pz;
	bridgeWorldToCam (bc, wx, wy, wz, &px, &py, &pz);
	if (out_z)
		*out_z = pz;
	return bridgeProjectCam (bc, px, py, pz, sx, sy);
}

static BOOLEAN
bridgeClipSegment3D (const BRIDGE_CAM *bc,
		double ax, double ay, double az,
		double bx, double by, double bz,
		double *sx0, double *sy0, double *sx1, double *sy1)
{
	double x0, y0, z0, x1, y1, z1;
	bridgeWorldToCam (bc, ax, ay, az, &x0, &y0, &z0);
	bridgeWorldToCam (bc, bx, by, bz, &x1, &y1, &z1);

	if (z0 <= bc->near_z && z1 <= bc->near_z)
		return FALSE;

	if (z0 <= bc->near_z)
	{
		double t = (bc->near_z + 0.01 - z0) / (z1 - z0);
		x0 += (x1 - x0) * t;
		y0 += (y1 - y0) * t;
		z0 = bc->near_z + 0.01;
	}
	else if (z1 <= bc->near_z)
	{
		double t = (bc->near_z + 0.01 - z1) / (z0 - z1);
		x1 += (x0 - x1) * t;
		y1 += (y0 - y1) * t;
		z1 = bc->near_z + 0.01;
	}

	return (BOOLEAN)(bridgeProjectCam (bc, x0, y0, z0, sx0, sy0)
			&& bridgeProjectCam (bc, x1, y1, z1, sx1, sy1));
}

static void
drawBridgeSegment3D (const BRIDGE_CAM *bc,
		double ax, double ay, double az,
		double bx, double by, double bz, BYTE thickness)
{
	double sx0, sy0, sx1, sy1;
	if (bridgeClipSegment3D (bc, ax, ay, az, bx, by, bz, &sx0, &sy0, &sx1, &sy1))
		drawViewportLine (sx0, sy0, sx1, sy1, thickness);
}

static void
drawBridgeCircle3D (const BRIDGE_CAM *bc, double cx, double cy, double r,
		int segs, BOOLEAN dashed, BYTE thickness)
{
	int i;
	double step;
	if (r < 2.0 || segs < 12)
		return;
	step = (2.0 * M_PI) / (double)segs;
	for (i = 0; i < segs; ++i)
	{
		double a0, a1;
		if (dashed && (i & 1))
			continue;
		a0 = (double)i * step;
		a1 = a0 + step;
		drawBridgeSegment3D (bc,
				cx + cos (a0) * r, cy + sin (a0) * r, 0.0,
				cx + cos (a1) * r, cy + sin (a1) * r, 0.0,
				thickness);
	}
}

static void
drawBridgeStarfield (const BRIDGE_CAM *bc)
{
	int w = bc->view_w;
	int h = bc->view_h;
	int num_stars = bc->is_rear ? 96 : 180;
	RECT bg = { { 0, 0 }, { (COORD)w, (COORD)h } };
	int i;

	SetContextForeGroundColor (bc->is_rear
			? BUILD_COLOR_RGBA (0x03, 0x09, 0x13, 0xF0)
			: BUILD_COLOR_RGBA (0x02, 0x04, 0x0A, 0xFF));
	DrawFilledRectangle (&bg);

	/* Deterministic stars distributed across the full 360-degree celestial dome */
	for (i = 0; i < num_stars; ++i)
	{
		unsigned int h1 = (unsigned int)(i * 2654435761u + 137u);
		unsigned int h2 = (unsigned int)(i * 2246822519u + 911u);
		double az = ((double)(h1 & 0xFFFF) / 65536.0) * (2.0 * M_PI);
		double el = (((double)(h2 & 0xFFFF) / 65536.0) - 0.5) * 1.45;
		double d_az = Orbital_WrapAngle (az - bc->look_heading);
		double fwd = cos (el) * cos (d_az);
		double right = cos (el) * sin (d_az);
		double down = -sin (el);
		double px, py, pz, sx, sy;

		if (bc->mirror_x)
			right = -right;

		if (fwd <= 0.12)
			continue;

		px = right;
		py = down * bc->cos_p - fwd * bc->sin_p;
		pz = fwd * bc->cos_p + down * bc->sin_p;
		if (pz <= 0.10)
			continue;

		sx = bc->cx + (px * bc->cos_r - py * bc->sin_r) * (bc->focal / pz);
		sy = bc->cy + (px * bc->sin_r + py * bc->cos_r) * (bc->focal / pz);
		if (sx >= 1.0 && sx < (double)(w - 2) && sy >= 1.0 && sy < (double)(h - 2))
		{
			BYTE br = (BYTE)(95 + (h1 >> 24) % 155);
			int sz = ((h2 & 15) == 0 && IS_HD) ? 2 : 1;
			RECT dot;
			if ((h1 & 7) == 0)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (br, (BYTE)(br * 7 / 8), 0xFF, 0xFF));
			else if ((h1 & 7) == 1)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, (BYTE)(br * 7 / 8), (BYTE)(br * 3 / 4), 0xFF));
			else
				SetContextForeGroundColor (BUILD_COLOR_RGBA (br, br, br, 0xFF));
			dot.corner.x = (COORD)floor (sx);
			dot.corner.y = (COORD)floor (sy);
			dot.extent.width = (COORD)sz;
			dot.extent.height = (COORD)sz;
			DrawFilledRectangle (&dot);
		}
	}

	/* Faint ecliptic horizon line across the canopy */
	{
		double lx = -bc->cos_r * (double)w;
		double ly = -bc->sin_r * (double)w;
		double hy = bc->cy - bc->sin_p * bc->focal;
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x10, 0x26, 0x36, 0xFF));
		drawViewportLine (bc->cx + lx, hy + ly, bc->cx - lx, hy - ly, 1);
	}
}

static void
drawBridgeWorldAndPaths (const BRIDGE_CAM *bc)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	int w = bc->view_w - 1;
	int h = bc->view_h - 1;
	BYTE thin = 1;
	BYTE traj_w = (BYTE)((IS_HD && !bc->is_rear) ? 2 : 1);
	int order[ORBITAL_MAX_BODIES];
	double depth[ORBITAL_MAX_BODIES];
	int i, j, n_vis = 0;

	/* 1. 3D Perspective Planet & Moon Orbit Rings */
	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		const ORBITAL_BODY *p;
		double dist_to_parent;

		if (b->parent_index < 0)
			continue;
		p = &OrbitalSys.bodies[b->parent_index];
		dist_to_parent = hypot (fs->x - p->x, fs->y - p->y);
		if (b->kind == ORBITAL_BODY_MOON
				&& dist_to_parent > (bc->is_rear ? 1400.0 : 2600.0)
				&& OrbitalSys.selected_target != i
				&& hovered_body != i)
			continue;

		SetContextForeGroundColor (b->orbit_color);
		drawBridgeCircle3D (bc, p->x, p->y, b->orbit_dist,
				(b->kind == ORBITAL_BODY_MOON)
					? (bc->is_rear ? 24 : 36)
					: (bc->is_rear ? 48 : 72),
				TRUE, thin);
	}

	/* 1b. Locked Stable Orbit Ring (drawn unconditionally so it remains visible
	 * even when spinning on the bridge deck while the body's center is off-axis) */
	if (fs->mode == ORBITAL_MODE_ORBIT_LOCK
			&& fs->orbit_lock_body >= 0
			&& fs->orbit_lock_body < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *lb = &OrbitalSys.bodies[fs->orbit_lock_body];
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x40, 0xFF, 0x70, 0xFF));
		drawBridgeCircle3D (bc, lb->x, lb->y, lb->orbit_radius, 48, FALSE, thin);
	}

	/* 2. 3D Perspective Lagrange L1 / L2 / L4 / L5 Beacons */
	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[i];
		int kind = (lp->kind == 1 || lp->kind == 2 || lp->kind == 4 || lp->kind == 5)
				? (int)lp->kind : 1;
		BOOLEAN is_trojan = (BOOLEAN)(kind == 4 || kind == 5);
		BOOLEAN is_llocked = (fs->mode == ORBITAL_MODE_LAGRANGE_LOCK
				&& fs->lagrange_lock_idx == i);
		BOOLEAN is_selected = (OrbitalSys.selected_target == ORBITAL_TARGET_MAKE_LAGRANGE (i));
		double sx, sy, pz;

		if (!bridgeProjectWorld (bc, lp->x, lp->y, 0.0, &sx, &sy, &pz))
			continue;
		if (!is_llocked && !is_selected)
		{
			if (!is_trojan && pz >= 4500.0)
				continue;
			if (is_trojan && pz >= 5500.0)
				continue;
		}
		if (sx >= -20.0 && sx <= (double)(w + 20) && sy >= -20.0 && sy <= (double)(h + 20))
		{
			BOOLEAN show_label;
			double marker_r;
			if (is_trojan)
			{
				BOOLEAN is_close = (BOOLEAN)(pz < 1800.0);
				double r = (is_llocked || is_selected || is_close)
						? ((double)RES_SCALE (1) * 3.5)
						: ((double)RES_SCALE (1) * 2.2);
				double tx0 = sx;
				double ty0 = sy - r;
				double tx1 = sx + r * 0.866;
				double ty1 = sy + r * 0.5;
				double tx2 = sx - r * 0.866;
				double ty2 = sy + r * 0.5;
				marker_r = r;

				if (is_selected)
					SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
				else if (is_llocked)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x60, 0xFF, 0xE0, 0xFF));
				else if (is_close)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x38, 0xC0, 0xCC, 0xFF));
				else
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x1C, 0x62, 0x74, 0xFF));

				drawViewportLine (tx0, ty0, tx1, ty1, thin);
				drawViewportLine (tx1, ty1, tx2, ty2, thin);
				drawViewportLine (tx2, ty2, tx0, ty0, thin);
				show_label = (BOOLEAN)(is_llocked || is_selected
						|| (!bc->is_rear && is_close && sy < (double)(bc->view_h - RES_SCALE (24))));
			}
			else
			{
				double dm = (double)RES_SCALE (3);
				marker_r = dm;
				if (is_selected)
					SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
				else if (is_llocked)
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x60, 0xFF, 0xE0, 0xFF));
				else
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x28, 0xA8, 0xC8, 0xFF));
				drawViewportLine (sx, sy - dm, sx + dm, sy, thin);
				drawViewportLine (sx + dm, sy, sx, sy + dm, thin);
				drawViewportLine (sx, sy + dm, sx - dm, sy, thin);
				drawViewportLine (sx - dm, sy, sx, sy - dm, thin);
				show_label = (BOOLEAN)(is_llocked || is_selected
						|| (!bc->is_rear && pz < 1400.0 && sy < (double)(bc->view_h - RES_SCALE (24))));
			}

			if (is_selected)
			{
				int bx = (int)floor (sx + 0.5);
				int by = (int)floor (sy + 0.5);
				int br = (int)ceil (marker_r) + RES_SCALE (4);
				int arm = RES_SCALE (4);
				BYTE b_thick = IS_HD ? 2 : thin;
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
				drawViewportLine (bx - br, by - br, bx - br + arm, by - br, b_thick);
				drawViewportLine (bx - br, by - br, bx - br, by - br + arm, b_thick);
				drawViewportLine (bx + br, by - br, bx + br - arm, by - br, b_thick);
				drawViewportLine (bx + br, by - br, bx + br, by - br + arm, b_thick);
				drawViewportLine (bx - br, by + br, bx - br + arm, by + br, b_thick);
				drawViewportLine (bx - br, by + br, bx - br, by + br - arm, b_thick);
				drawViewportLine (bx + br, by + br, bx + br - arm, by + br, b_thick);
				drawViewportLine (bx + br, by + br, bx + br, by + br - arm, b_thick);
			}

			if (show_label)
			{
				char ltag[64];
				int max_label_y = bc->is_rear
						? (bc->view_h - RES_SCALE (4))
						: (bc->view_h - RES_SCALE (32) - 1);
				int min_label_y = bc->is_rear ? RES_SCALE (13) : RES_SCALE (22);
				int label_y = (int)sy + (is_selected
						? ((int)ceil (marker_r) + RES_SCALE (11))
						: RES_SCALE (9));
				Color lcol = (is_selected || is_llocked) ? BRIGHT_GREEN_COLOR
						: (is_trojan
							? BUILD_COLOR_RGBA (0x44, 0xB8, 0xC8, 0xFF)
							: BUILD_COLOR_RGBA (0x48, 0xCC, 0xE8, 0xFF));

				if (label_y > max_label_y)
					label_y = max_label_y;
				if (label_y < min_label_y)
					label_y = min_label_y;

				if (is_selected)
				{
					char llabel[48];
					double d_world = hypot (fs->x - lp->x, fs->y - lp->y);
					formatLagrangeLabel (i, llabel, sizeof (llabel));
					snprintf (ltag, sizeof (ltag), "%s (%.0f)", llabel, d_world);
				}
				else if (is_llocked)
					snprintf (ltag, sizeof (ltag), "L%d LOCKED", kind);
				else
					snprintf (ltag, sizeof (ltag), "L%d", kind);
				drawSmallText ((int)sx, label_y, ltag, lcol, ALIGN_CENTER);
			}
		}
	}

	/* 3. Depth-Sort Celestial Bodies (Painter's Algorithm: farthest -> nearest) */
	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		double px, py, pz;
		bridgeWorldToCam (bc, OrbitalSys.bodies[i].x, OrbitalSys.bodies[i].y, 0.0,
				&px, &py, &pz);
		if (pz > bc->near_z)
		{
			order[n_vis] = i;
			depth[n_vis] = pz;
			n_vis++;
		}
	}
	for (i = 1; i < n_vis; ++i)
	{
		int key_o = order[i];
		double key_d = depth[i];
		j = i - 1;
		while (j >= 0 && depth[j] < key_d)
		{
			order[j + 1] = order[j];
			depth[j + 1] = depth[j];
			--j;
		}
		order[j + 1] = key_o;
		depth[j + 1] = key_d;
	}

	for (i = 0; i < n_vis; ++i)
	{
		int b_idx = order[i];
		ORBITAL_BODY *b = &OrbitalSys.bodies[b_idx];
		double sx_d, sy_d, pz;
		int bx, by;
		double scale_at_b, sr;
		BOOLEAN is_locked = (fs->mode == ORBITAL_MODE_ORBIT_LOCK
				&& fs->orbit_lock_body == b_idx);
		BOOLEAN is_assist = (fs->mode == ORBITAL_MODE_MANUAL
				&& fs->assist_body == b_idx);
		BOOLEAN assist_flash_on = (BOOLEAN)(is_assist
				&& (fs->assist_active || fmod (fs->assist_flash_timer, 0.50) < 0.25));
		BOOLEAN is_selected = (OrbitalSys.selected_target == b_idx);
		BOOLEAN is_hovered = (hovered_body == b_idx);

		if (!bridgeProjectWorld (bc, b->x, b->y, 0.0, &sx_d, &sy_d, &pz))
			continue;

		scale_at_b = bc->focal / pz;
		sr = b->surf_radius * scale_at_b;
		bx = (int)floor (sx_d + 0.5);
		by = (int)floor (sy_d + 0.5);

		if (bx + (int)sr + 220 < 0 || bx - (int)sr - 220 > w
				|| by + (int)sr + 220 < 0 || by - (int)sr - 220 > h)
			continue;

		/* Capture orbit ring around nearby / targeted bodies (locked ring already drawn in 1b) */
		if (!is_locked
				&& ((b_idx >= 1 && (pz < 2200.0 || is_selected || is_hovered || is_assist))
					|| (b_idx == 0 && (is_selected || is_hovered || is_assist))))
		{
			if (is_assist)
				SetContextForeGroundColor (fs->assist_active
						? BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF)
						: (assist_flash_on
							? BUILD_COLOR_RGBA (0xFF, 0xE0, 0x40, 0xFF)
							: BUILD_COLOR_RGBA (0x68, 0x58, 0x20, 0xFF)));
			else if (is_selected || is_hovered)
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x58, 0xD8, 0x98, 0xFF));
			else
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x24, 0x48, 0x5C, 0xFF));

			drawBridgeCircle3D (bc, b->x, b->y, b->orbit_radius, 40,
					(BOOLEAN)(!assist_flash_on), thin);
		}

		if (b->kind == ORBITAL_BODY_STAR)
		{
			FRAME best_sun = getBestNativeSunFrame ();
			double draw_sr = (sr > (double)RES_SCALE (3)) ? sr : (double)RES_SCALE (3);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (
					b->fill_color.r, b->fill_color.g, b->fill_color.b, 42));
			drawClippedDisc ((double)bx, (double)by, draw_sr * 1.25, 0, 0, w, h);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (
					b->fill_color.r, b->fill_color.g, b->fill_color.b, 80));
			drawClippedDisc ((double)bx, (double)by, draw_sr * 0.96, 0, 0, w, h);
			if (best_sun && draw_sr >= (double)RES_SCALE (4))
				drawScaledStamp (best_sun, bx, by, draw_sr * 2.05);
			else
			{
				SetContextForeGroundColor (b->fill_color);
				drawClippedDisc ((double)bx, (double)by, draw_sr, 0, 0, w, h);
			}
		}
		else if (b->is_special)
		{
			double draw_sr = (sr > (double)RES_SCALE (2)) ? sr : (double)RES_SCALE (2);
			if (b->desc_copy.data_index == HIERARCHY_STARBASE
					|| b->desc_copy.data_index == PRECURSOR_STARBASE
					|| b->desc_copy.data_index == DESTROYED_STARBASE)
			{
				double dist_sun = hypot (b->x, b->y);
				double sw_x = (dist_sun > 1.0) ? (-b->x / dist_sun) : 1.0;
				double sw_y = (dist_sun > 1.0) ? (-b->y / dist_sun) : 0.0;
				double vx_b = b->x - bc->cam_x;
				double vy_b = b->y - bc->cam_y;
				double h_len = hypot (vx_b, vy_b);
				double v_len = sqrt (h_len * h_len + bc->cam_elev * bc->cam_elev);
				double ux = (h_len > 1e-4) ? (vx_b / h_len) : bc->fx;
				double uy = (h_len > 1e-4) ? (vy_b / h_len) : bc->fy;
				double cos_a = (v_len > 1e-4) ? (h_len / v_len) : 1.0;
				double sin_a = (v_len > 1e-4) ? (bc->cam_elev / v_len) : 0.0;
				double fwd_l = sw_x * ux + sw_y * uy;
				double right_l = sw_x * (-uy) + sw_y * ux;
				double cy_l = -fwd_l * sin_a;
				double sun_lx, sun_ly, sun_lz;
				double orbit_yaw = atan2 (bc->cam_y - b->y, bc->cam_x - b->x);
				double elev_pitch = atan2 (bc->cam_elev, (h_len > 10.0) ? h_len : 10.0);
				if (bc->mirror_x)
					right_l = -right_l;
				sun_lx = right_l * bc->cos_r - cy_l * bc->sin_r;
				sun_ly = right_l * bc->sin_r + cy_l * bc->cos_r;
				sun_lz = -fwd_l * cos_a;
				if (elev_pitch > 0.45) elev_pitch = 0.45;
				drawVectorStarbase (b, bx, by, draw_sr * 0.92,
						(BOOLEAN)(b->desc_copy.data_index == DESTROYED_STARBASE),
						orbit_yaw, elev_pitch * 0.55 + 0.08, OrbitalView.bridge_roll,
						sun_lx, sun_ly, sun_lz);
			}
			else if (SpaceJunkFrame && draw_sr >= (double)RES_SCALE (3))
			{
				FRAME st_frame = SetAbsFrameIndex (SpaceJunkFrame, b->special_frame_idx);
				drawScaledStamp (st_frame, bx, by, draw_sr * 2.0);
			}
			else
			{
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x80, 0xD8, 0xFF, 0xFF));
				drawClippedDisc ((double)bx, (double)by, draw_sr, 0, 0, w, h);
			}
		}
		else
		{
			FRAME sphere = b->owns_orbit_tex ? b->desc_copy.orbit.SphereFrame : 0;
			FRAME overlay = b->owns_orbit_tex ? b->desc_copy.orbit.ObjectFrame : 0;
			double min_r = (double)RES_SCALE (b->kind == ORBITAL_BODY_PLANET ? 2 : 1);
			double drawn_r = (sr > min_r) ? sr : min_r;
			/* Exact 3D camera-to-body line-of-sight sun light vector (full/gibbous/quarter/crescent/backlit) */
			double dist_sun = hypot (b->x, b->y);
			double sw_x = (dist_sun > 1.0) ? (-b->x / dist_sun) : 1.0;
			double sw_y = (dist_sun > 1.0) ? (-b->y / dist_sun) : 0.0;
			double vx_b = b->x - bc->cam_x;
			double vy_b = b->y - bc->cam_y;
			double h_len = hypot (vx_b, vy_b);
			double v_len = sqrt (h_len * h_len + bc->cam_elev * bc->cam_elev);
			double ux = (h_len > 1e-4) ? (vx_b / h_len) : bc->fx;
			double uy = (h_len > 1e-4) ? (vy_b / h_len) : bc->fy;
			double cos_a = (v_len > 1e-4) ? (h_len / v_len) : 1.0;
			double sin_a = (v_len > 1e-4) ? (bc->cam_elev / v_len) : 0.0;
			double fwd_l = sw_x * ux + sw_y * uy;
			double right_l = sw_x * (-uy) + sw_y * ux;
			double cy_l = -fwd_l * sin_a;
			double sun_lx, sun_ly, sun_lz;
			double cam_rx = bc->mirror_x ? uy : -uy;
			double cam_ry = bc->mirror_x ? -ux : ux;
			if (bc->mirror_x)
				right_l = -right_l;
			sun_lx = right_l * bc->cos_r - cy_l * bc->sin_r;
			sun_ly = right_l * bc->sin_r + cy_l * bc->cos_r;
			sun_lz = -fwd_l * cos_a;

			if (sphere && sr >= (double)RES_SCALE (3))
			{
				RECT sfr;
				GetFrameRect (sphere, &sfr);
				drawn_r = drawScaledStamp (sphere, bx, by, sr * 2.02);
				if (drawn_r < min_r)
					drawn_r = sr;
				if (drawn_r >= (double)RES_SCALE (4))
					drawDirectionalShadowAndEclipse (b, bx, by, drawn_r, scale_at_b,
							sun_lx, sun_ly, sun_lz, TRUE, cam_rx, cam_ry);
				if (overlay && sfr.extent.width > 0)
				{
					RECT ofr;
					int omax;
					GetFrameRect (overlay, &ofr);
					omax = (ofr.extent.width > ofr.extent.height)
							? ofr.extent.width : ofr.extent.height;
					drawScaledStamp (overlay, bx, by,
							(double)omax * (drawn_r * 2.0) / (double)sfr.extent.width);
				}
			}
			else
			{
				SetContextForeGroundColor (b->fill_color);
				drawClippedDisc ((double)bx, (double)by, drawn_r, 0, 0, w, h);
				if (drawn_r >= (double)RES_SCALE (4))
					drawDirectionalShadowAndEclipse (b, bx, by, drawn_r, scale_at_b,
							sun_lx, sun_ly, sun_lz, TRUE, cam_rx, cam_ry);
			}

			if (b->is_shielded)
				drawSlaveShieldRing ((double)bx, (double)by, drawn_r * 1.07, 0, 0, w, h);
		}

		/* Selection / hover / orbit-assist brackets & range tag */
		if (b_idx >= 0 && (is_selected || is_hovered || is_assist))
		{
			int br = (int)floor (((sr > (double)RES_SCALE (3)) ? sr : (double)RES_SCALE (3))
					+ RES_SCALE (5));
			int arm = RES_SCALE (5);
			BYTE b_thick = (IS_HD && (is_selected || assist_flash_on)) ? 2 : thin;
			if (is_assist)
				SetContextForeGroundColor (fs->assist_active
						? BUILD_COLOR_RGBA (0x50, 0xFF, 0xD8, 0xFF)
						: (assist_flash_on
							? BUILD_COLOR_RGBA (0xFF, 0xE8, 0x48, 0xFF)
							: BUILD_COLOR_RGBA (0x80, 0x6A, 0x24, 0xFF)));
			else
				SetContextForeGroundColor (is_selected
						? BRIGHT_GREEN_COLOR
						: BUILD_COLOR_RGBA (0x80, 0xF0, 0xFF, 0xFF));

			drawViewportLine (bx - br, by - br, bx - br + arm, by - br, b_thick);
			drawViewportLine (bx - br, by - br, bx - br, by - br + arm, b_thick);
			drawViewportLine (bx + br, by - br, bx + br - arm, by - br, b_thick);
			drawViewportLine (bx + br, by - br, bx + br, by - br + arm, b_thick);
			drawViewportLine (bx - br, by + br, bx - br + arm, by + br, b_thick);
			drawViewportLine (bx - br, by + br, bx - br, by + br - arm, b_thick);
			drawViewportLine (bx + br, by + br, bx + br - arm, by + br, b_thick);
			drawViewportLine (bx + br, by + br, bx + br, by + br - arm, b_thick);
		}

		if ((b_idx == 0 && (is_selected || is_hovered || is_locked || is_assist))
				|| (b_idx >= 1 && (is_selected || is_hovered || is_locked || is_assist
					|| (b->kind == ORBITAL_BODY_PLANET && pz < (bc->is_rear ? 8000.0 : 18000.0))
					|| (b->kind == ORBITAL_BODY_MOON && pz < (bc->is_rear ? 1200.0 : 2200.0)))))
		{
			char tag[48];
			double d_world = hypot (fs->x - b->x, fs->y - b->y);
			int loff = (int)sr;
			int label_y;
			int min_label_y = bc->is_rear ? RES_SCALE (13) : RES_SCALE (22);
			int max_label_y;
			if (bc->is_rear)
			{
				max_label_y = bc->view_h - RES_SCALE (4);
			}
			else
			{
				RECT rv;
				getBridgeRearViewRect (&rv);
				max_label_y = (!OrbitalView.full_map_open)
						? (rv.corner.y - RES_SCALE (3))
						: (bc->view_h - RES_SCALE (34));
			}
			if (loff < RES_SCALE (5))
				loff = RES_SCALE (5);
			if (loff > RES_SCALE (bc->is_rear ? 22 : 52))
				loff = RES_SCALE (bc->is_rear ? 22 : 52);
			label_y = by + loff + RES_SCALE (9);
			if (label_y > max_label_y)
				label_y = max_label_y;
			if (label_y < min_label_y)
				label_y = min_label_y;
			if (is_selected || is_hovered || is_assist)
				snprintf (tag, sizeof (tag), "%s (%.0f)", b->label, d_world);
			else
				snprintf (tag, sizeof (tag), "%s", b->label);
			if (!(is_locked && label_y >= max_label_y - RES_SCALE (4)))
			{
				drawSmallText (bx, label_y, tag,
						is_selected ? BRIGHT_GREEN_COLOR
						: (is_hovered ? WHITE_COLOR : BUILD_COLOR_RGBA (0x8C, 0xB0, 0xCC, 0xFF)),
						ALIGN_CENTER);
			}
		}
	}

	/* 4. Alien NPC Vessels in 3D Perspective */
	for (i = 0; i < ORBITAL_MAX_NPCS; ++i)
	{
		const ORBITAL_NPC_SLOT *slot = &OrbitalSys.npcs[i];
		double sx, sy, pz;
		if (!slot->active)
			continue;
		if (!bridgeProjectWorld (bc, slot->ship.x, slot->ship.y, 0.0, &sx, &sy, &pz))
			continue;
		if (sx >= -24.0 && sx <= (double)(w + 24) && sy >= -24.0 && sy <= (double)(h + 24))
		{
			double r_npc = (22.0 / pz) * bc->focal;
			if (r_npc < (double)RES_SCALE (2)) r_npc = (double)RES_SCALE (2);
			if (r_npc > (double)RES_SCALE (14)) r_npc = (double)RES_SCALE (14);
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x58, 0x48, 0xFF));
			drawViewportLine (sx, sy - r_npc, sx + r_npc, sy, traj_w);
			drawViewportLine (sx + r_npc, sy, sx, sy + r_npc, traj_w);
			drawViewportLine (sx, sy + r_npc, sx - r_npc, sy, traj_w);
			drawViewportLine (sx - r_npc, sy, sx, sy - r_npc, traj_w);
		}
	}

	/* 5. 3D Gravity-Projected Trajectory Ribbon (hidden when locked in stable orbit) */
	if (OrbitalSys.num_predict > 1 && fs->mode != ORBITAL_MODE_ORBIT_LOCK)
	{
		double px = fs->x, py = fs->y;
		for (i = 0; i < OrbitalSys.num_predict; ++i)
		{
			Color seg_col;
			double nx = OrbitalSys.predict[i].x;
			double ny = OrbitalSys.predict[i].y;

			if (OrbitalSys.predict[i].will_collide)
				seg_col = BUILD_COLOR_RGBA (0xFF, 0x48, 0x38, 0xFF);
			else if (OrbitalSys.predict[i].in_capture_band)
				seg_col = BUILD_COLOR_RGBA (0x38, 0xFF, 0x78, 0xFF);
			else
			{
				int fade = 210 - (i * 150) / ORBITAL_MAX_PREDICT_PTS;
				if (fade < 45) fade = 45;
				seg_col = BUILD_COLOR_RGBA (0x24, (BYTE)(fade * 3 / 4), (BYTE)fade, 0xFF);
			}
			SetContextForeGroundColor (seg_col);
			drawBridgeSegment3D (bc, px, py, 0.0, nx, ny, 0.0, traj_w);
			px = nx;
			py = ny;
		}
	}

	/* 6. 3D Dotted Lambert/MGA Autopilot Highway drawn OVER projected trajectory */
	if (fs->mode == ORBITAL_MODE_AUTOPILOT
			&& OrbitalSys.plan.valid
			&& OrbitalSys.plan.num_pts > 1)
	{
		const ORBITAL_FLIGHT_PLAN *pl = &OrbitalSys.plan;
		double dot_step = (double)RES_SCALE (6);
		double dash_len = (double)RES_SCALE (1) * 2.4;
		double accum = 0.0;
		double prev_wx = fs->x, prev_wy = fs->y;
		int dots_drawn = 0;
		int hk;

		for (i = 1; i < pl->num_pts; ++i)
		{
			double sx0, sy0, sx1, sy1;
			Color dot_col = BUILD_COLOR_RGBA (0x68, 0xFF, 0xD4, 0xFF);

			if (pl->pts[i].t <= pl->elapsed_sec)
				continue;

			if (pl->active_hop <= 0 && pl->num_hops >= 1 && !pl->hops[0].passed
					&& pl->pts[i].t <= pl->hops[0].eta)
				dot_col = BUILD_COLOR_RGBA (0xFF, 0xD0, 0x48, 0xFF);
			else if (pl->active_hop <= 1 && pl->num_hops >= 2 && !pl->hops[1].passed
					&& pl->pts[i].t <= pl->hops[1].eta)
				dot_col = BUILD_COLOR_RGBA (0xFF, 0x98, 0x38, 0xFF);

			if (bridgeClipSegment3D (bc, prev_wx, prev_wy, 0.0,
					pl->pts[i].x, pl->pts[i].y, 0.0, &sx0, &sy0, &sx1, &sy1))
			{
				SetContextForeGroundColor (dot_col);
				drawClippedDashedSegment (sx0, sy0, sx1, sy1,
						0, 0, w, h, traj_w, dot_step, dash_len,
						&accum, &dots_drawn, 260);
			}
			prev_wx = pl->pts[i].x;
			prev_wy = pl->pts[i].y;
		}

		/* Slingshot periapsis diamonds in 3D */
		for (hk = pl->active_hop; hk < pl->num_hops; ++hk)
		{
			double mx, my, pz;
			if (!pl->hops[hk].passed && pl->hops[hk].eta > 0.2
					&& bridgeProjectWorld (bc, pl->hops[hk].x, pl->hops[hk].y, 0.0,
						&mx, &my, &pz))
			{
				double r_dm = (double)RES_SCALE (5);
				Color mcol = (hk == 0)
						? BUILD_COLOR_RGBA (0xFF, 0xD0, 0x48, 0xFF)
						: BUILD_COLOR_RGBA (0xFF, 0x98, 0x38, 0xFF);
				if (mx >= -30.0 && mx <= (double)(w + 30)
						&& my >= -30.0 && my <= (double)(h + 30))
				{
					const char *tag = (pl->num_hops > 1)
							? ((hk == 0) ? "SLING 1" : "SLING 2")
							: "SLINGSHOT";
					SetContextForeGroundColor (mcol);
					drawViewportLine (mx, my - r_dm, mx + r_dm, my, thin);
					drawViewportLine (mx + r_dm, my, mx, my + r_dm, thin);
					drawViewportLine (mx, my + r_dm, mx - r_dm, my, thin);
					drawViewportLine (mx - r_dm, my, mx, my - r_dm, thin);
					drawSmallText ((int)mx, (int)my - RES_SCALE (7), tag, mcol, ALIGN_CENTER);
				}
			}
		}

		/* Predicted target intercept ring in 3D */
		if ((pl->target_body >= 0 && pl->target_body < OrbitalSys.num_bodies)
				|| ORBITAL_TARGET_IS_LAGRANGE (pl->target_body))
		{
			double target_r = ORBITAL_TARGET_IS_LAGRANGE (pl->target_body)
					? ORBITAL_LAGRANGE_SNAP_RADIUS
					: OrbitalSys.bodies[pl->target_body].orbit_radius;
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x68, 0xFF, 0xD4, 0xFF));
			drawBridgeCircle3D (bc, pl->intercept_x, pl->intercept_y,
					target_r, 36, TRUE, thin);
		}
	}
}

static void
drawBridgeCanopyHud (const BRIDGE_CAM *bc)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	int w = SIS_SCREEN_WIDTH;
	int h = SIS_SCREEN_HEIGHT;
	BYTE thin = 1;
	BYTE med = (BYTE)(IS_HD ? 2 : 1);
	double speed = hypot (fs->vx, fs->vy);
	double cx = bc->cx;
	double cy = bc->cy;

	/* 1. Prograde (-o- green) & Retrograde (-x- amber) canopy flight-path markers */
	if (speed > 8.0)
	{
		double v_ang = atan2 (fs->vy, fs->vx);
		double d_pro = Orbital_WrapAngle (v_ang - fs->heading);
		double d_ret = Orbital_WrapAngle (v_ang + M_PI - fs->heading);
		double mr = (double)RES_SCALE (3);

		if (fabs (d_pro) < 1.15)
		{
			double px = cx + tan (d_pro) * bc->focal * bc->cos_r;
			double py = cy + tan (d_pro) * bc->focal * bc->sin_r;
			if (px >= 8.0 && px <= (double)(w - 8) && py >= 12.0 && py <= (double)(h - 24))
			{
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x48, 0xFF, 0x98, 0xFF));
				drawClippedCircle (px, py, mr, 0, 0, w - 1, h - 1, FALSE, thin);
				drawViewportLine (px - mr * 1.9, py, px - mr, py, thin);
				drawViewportLine (px + mr, py, px + mr * 1.9, py, thin);
				drawViewportLine (px, py - mr * 1.8, px, py - mr, thin);
			}
		}

		if (fabs (d_ret) < 1.15)
		{
			double rx = cx + tan (d_ret) * bc->focal * bc->cos_r;
			double ry = cy + tan (d_ret) * bc->focal * bc->sin_r;
			if (rx >= 8.0 && rx <= (double)(w - 8) && ry >= 12.0 && ry <= (double)(h - 24))
			{
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xB8, 0x38, 0xFF));
				drawViewportLine (rx - mr, ry - mr, rx + mr, ry + mr, med);
				drawViewportLine (rx + mr, ry - mr, rx - mr, ry + mr, med);
				drawViewportLine (rx - mr * 1.8, ry, rx - mr, ry, thin);
				drawViewportLine (rx + mr, ry, rx + mr * 1.8, ry, thin);
			}
		}
	}

	/* 2. Center Bore-Sight Reticle + Fly-By-Wire Target Heading Cue */
	{
		double r_in = (double)RES_SCALE (3);
		double r_out = (double)RES_SCALE (8);
		double h_err = Orbital_WrapAngle (fs->target_heading - fs->heading);

		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x60, 0xD8, 0xF8, 0xFF));
		drawViewportLine (cx - r_out, cy, cx - r_in, cy, thin);
		drawViewportLine (cx + r_in, cy, cx + r_out, cy, thin);
		drawViewportLine (cx, cy - r_out * 0.7, cx, cy - r_in, thin);
		drawViewportLine (cx, cy + r_in, cx, cy + r_out * 0.7, thin);

		if (OrbitalSys.boresight_mode)
		{
			int bs_hit = Orbital_FindBodyAlongHeading (0.095);
			BOOLEAN locked_now = (BOOLEAN)((bs_hit >= 0 && bs_hit < OrbitalSys.num_bodies)
					|| ORBITAL_TARGET_IS_LAGRANGE (bs_hit));
			Color bs_col = locked_now
					? BRIGHT_GREEN_COLOR
					: BUILD_COLOR_RGBA (0x48, 0xD8, 0xF8, 0xFF);
			SetContextForeGroundColor (bs_col);
			drawClippedCircle (cx, cy, (double)RES_SCALE (11),
					0, 0, w - 1, h - 1, (BOOLEAN)!locked_now, thin);
			drawSmallText ((int)cx, (int)cy + RES_SCALE (18),
					locked_now ? "BEAM LOCK" : "BEAM SCAN",
					bs_col, ALIGN_CENTER);
		}

		if (fabs (h_err) > 0.03)
		{
			double tx = cx + clampd (tan (clampd (h_err, -1.05, 1.05)) * bc->focal,
					-(double)(w * 0.42), (double)(w * 0.42));
			double d_pip = (double)RES_SCALE (2);
			SetContextForeGroundColor (fs->mode == ORBITAL_MODE_RETRO_BRAKE
					? BUILD_COLOR_RGBA (0xFF, 0xB8, 0x38, 0xFF)
					: BUILD_COLOR_RGBA (0x90, 0xFF, 0xC8, 0xFF));
			drawViewportLine (tx - d_pip, cy - d_pip, tx + d_pip, cy + d_pip, thin);
			drawViewportLine (tx + d_pip, cy - d_pip, tx - d_pip, cy + d_pip, thin);
		}
	}

	/* 3. Off-Screen Target Directional Edge Indicator */
	{
		double tgt_x, tgt_y;
		char tlabel[48];
		if (getSelectedTargetPosAndLabel (&tgt_x, &tgt_y, tlabel, sizeof (tlabel)))
		{
			double sx, sy, pz;
			BOOLEAN on_screen = (BOOLEAN)(bridgeProjectWorld (bc, tgt_x, tgt_y, 0.0, &sx, &sy, &pz)
					&& sx >= 8.0 && sx <= (double)(w - 8)
					&& sy >= 14.0 && sy <= (double)(h - 22));
			if (!on_screen)
			{
				double bear = atan2 (tgt_y - fs->y, tgt_x - fs->x);
				double d_ang = Orbital_WrapAngle (bear - fs->heading);
				double d_world = hypot (tgt_x - fs->x, tgt_y - fs->y);
				char ebuf[64];
				int ey = (int)cy;
				if (d_ang < 0.0)
				{
					snprintf (ebuf, sizeof (ebuf), "<< %s (%.0f)", tlabel, d_world);
					drawSmallText (RES_SCALE (6), ey, ebuf, BRIGHT_GREEN_COLOR, ALIGN_LEFT);
				}
				else
				{
					snprintf (ebuf, sizeof (ebuf), "%s (%.0f) >>", tlabel, d_world);
					drawSmallText (w - RES_SCALE (6), ey, ebuf, BRIGHT_GREEN_COLOR, ALIGN_RIGHT);
				}
			}
		}
	}

	/* 4. Top Canopy Heading Compass Tape (0..359 deg + Target Bearing Notch) */
	{
		int tape_y = RES_SCALE (9);
		int tape_half = RES_SCALE (54);
		int tape_x0 = (w >> 1) - tape_half;
		int tape_x1 = (w >> 1) + tape_half;
		double h_deg = fmod (fs->heading * (180.0 / M_PI) + 450.0, 360.0);
		int base_tick = ((int)floor (h_deg / 15.0)) * 15;
		int k;

		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x08, 0x12, 0x1E, 0xB8));
		{
			RECT tb = { { (COORD)(tape_x0 - RES_SCALE (4)), (COORD)RES_SCALE (2) },
					{ (COORD)(tape_half * 2 + RES_SCALE (8)), (COORD)RES_SCALE (11) } };
			DrawFilledRectangle (&tb);
		}
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x28, 0x60, 0x80, 0xFF));
		drawViewportLine (tape_x0, tape_y, tape_x1, tape_y, thin);

		for (k = -4; k <= 4; ++k)
		{
			int deg = (base_tick + k * 15 + 360) % 360;
			double diff = (double)(base_tick + k * 15) - h_deg;
			double tx = (double)(w >> 1) + diff * ((double)tape_half / 60.0);
			if (tx >= (double)tape_x0 && tx <= (double)tape_x1)
			{
				int tick_h = ((deg % 45) == 0) ? RES_SCALE (3) : RES_SCALE (2);
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x58, 0xA8, 0xCC, 0xFF));
				drawViewportLine (tx, tape_y - tick_h, tx, tape_y, thin);
				if ((deg % 90) == 0)
				{
					const char *card = (deg == 0) ? "N" : ((deg == 90) ? "E" : ((deg == 180) ? "S" : "W"));
					drawSmallText ((int)tx, tape_y - RES_SCALE (3), card,
							BUILD_COLOR_RGBA (0x90, 0xE0, 0xFF, 0xFF), ALIGN_CENTER);
				}
			}
		}

		/* Selected target bearing notch on compass tape */
		{
			double tgt_x, tgt_y;
			if (getSelectedTargetPosAndLabel (&tgt_x, &tgt_y, NULL, 0))
			{
				double bear = atan2 (tgt_y - fs->y, tgt_x - fs->x);
				double d_deg = Orbital_WrapAngle (bear - fs->heading) * (180.0 / M_PI);
				double tx = (double)(w >> 1) + clampd (d_deg, -60.0, 60.0) * ((double)tape_half / 60.0);
				SetContextForeGroundColor (BRIGHT_GREEN_COLOR);
				drawViewportLine (tx, tape_y, tx - RES_SCALE (2), tape_y + RES_SCALE (3), thin);
				drawViewportLine (tx, tape_y, tx + RES_SCALE (2), tape_y + RES_SCALE (3), thin);
			}
		}

		/* Center lubber triangle */
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xD8, 0x58, 0xFF));
		drawViewportLine ((w >> 1), tape_y, (w >> 1) - RES_SCALE (2), tape_y + RES_SCALE (3), thin);
		drawViewportLine ((w >> 1), tape_y, (w >> 1) + RES_SCALE (2), tape_y + RES_SCALE (3), thin);
	}

	/* 5. Subtle Precursor Bridge Canopy Struts & Sleek Single-Row Bottom Flight Console */
	{
		int strut_x = RES_SCALE (24);
		int strut_top = RES_SCALE (14);
		int console_h = RES_SCALE (15);
		int console_y = h - console_h;
		int text_y = console_y + RES_SCALE (11);
		RECT bar = { { 0, (COORD)console_y }, { (COORD)w, (COORD)console_h } };

		/* Angled Precursor canopy corner frame lines */
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x1C, 0x34, 0x48, 0xFF));
		drawViewportLine (0, strut_top, strut_x, 0, med);
		drawViewportLine (w - 1, strut_top, w - 1 - strut_x, 0, med);
		drawViewportLine (0, console_y - RES_SCALE (18), RES_SCALE (14), console_y, med);
		drawViewportLine (w - 1, console_y - RES_SCALE (18), w - 1 - RES_SCALE (14), console_y, med);

		/* Translucent console deck at very bottom */
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x06, 0x0E, 0x18, 0xDC));
		DrawFilledRectangle (&bar);
		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x2E, 0x6A, 0x90, 0xFF));
		drawViewportLine (0, console_y, w - 1, console_y, thin);

		/* Sleek golden-amber Dedicated Solar Scoop deploy / active / retract bar */
		if (fs->scoop_deploy_state != ORBITAL_SCOOP_STOWED)
		{
			double f = solarScoopDeployFrac (fs);
			int sw = RES_SCALE (120);
			int sh = RES_SCALE (3);
			int sx0 = (w - sw) >> 1;
			int sy0 = console_y - sh - RES_SCALE (2);
			int fill_w = (int)floor ((double)sw * f + 0.5);
			RECT sbg = { { (COORD)sx0, (COORD)sy0 }, { (COORD)sw, (COORD)sh } };

			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x14, 0x1C, 0x26, 0xD0));
			DrawFilledRectangle (&sbg);
			if (fill_w > 0)
			{
				RECT sfg = { { (COORD)sx0, (COORD)sy0 }, { (COORD)fill_w, (COORD)sh } };
				if (fs->scoop_deploy_state == ORBITAL_SCOOP_DEPLOYED)
				{
					double pulse = 0.5 + 0.5 * sin ((double)OrbitalView.frame_tick * 0.25);
					BYTE g_ch = (BYTE)(0xD0 + (int)(0x28 * pulse));
					BYTE b_ch = (BYTE)(0x48 + (int)(0x38 * pulse));
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, g_ch, b_ch, 0xFF));
				}
				else
				{
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xC4, 0x44, 0xFF));
				}
				DrawFilledRectangle (&sfg);
			}
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0xDC, 0x68, 0xC0));
			drawViewportLine (sx0, sy0, sx0 + sw, sy0, thin);
			drawViewportLine (sx0, sy0 + sh, sx0 + sw, sy0 + sh, thin);
		}

		/* Throttle / Retro Engine Gauge Bar on Bottom Console */
		{
			int gx = RES_SCALE (4);
			int gy = console_y + RES_SCALE (6);
			int gw = RES_SCALE (44);
			int gh = RES_SCALE (4);
			int fill_w = (int)floor ((double)gw * clampd (fs->throttle, 0.0, 1.0) + 0.5);
			RECT gbg = { { (COORD)gx, (COORD)gy }, { (COORD)gw, (COORD)gh } };
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x10, 0x20, 0x30, 0xFF));
			DrawFilledRectangle (&gbg);
			if (fill_w > 0)
			{
				RECT gfg = { { (COORD)gx, (COORD)gy }, { (COORD)fill_w, (COORD)gh } };
				SetContextForeGroundColor (fs->mode == ORBITAL_MODE_RETRO_BRAKE
						? BUILD_COLOR_RGBA (0xFF, 0xB8, 0x38, 0xFF)
						: BUILD_COLOR_RGBA (0xFF, 0x70, 0x28, 0xFF));
				DrawFilledRectangle (&gfg);
			}
			else if (fs->retro_rcs_firing)
			{
				RECT gfg = { { (COORD)gx, (COORD)gy }, { (COORD)(gw / 3), (COORD)gh } };
				SetContextForeGroundColor (BUILD_COLOR_RGBA (0x58, 0xE8, 0xFF, 0xFF));
				DrawFilledRectangle (&gfg);
			}
			SetContextForeGroundColor (BUILD_COLOR_RGBA (0x38, 0x78, 0x9C, 0xFF));
			drawViewportLine (gx, gy, gx + gw, gy, thin);
			drawViewportLine (gx, gy + gh, gx + gw, gy + gh, thin);

			/* RCS Left / Right indicator pips */
			{
				int rx_l = gx + gw + RES_SCALE (6);
				int rx_r = rx_l + RES_SCALE (10);
				drawSmallText (rx_l, text_y, "L",
						(fs->rcs_cmd > 0) ? BUILD_COLOR_RGBA (0x60, 0xF0, 0xFF, 0xFF)
						: BUILD_COLOR_RGBA (0x2A, 0x48, 0x5C, 0xFF), ALIGN_LEFT);
				drawSmallText (rx_r, text_y, "R",
						(fs->rcs_cmd < 0) ? BUILD_COLOR_RGBA (0x60, 0xF0, 0xFF, 0xFF)
						: BUILD_COLOR_RGBA (0x2A, 0x48, 0x5C, 0xFF), ALIGN_LEFT);
			}
		}

		/* Single-row bottom-right console status (zero vertical overlap) */
		{
			char rbuf[48];
			if (fabs (OrbitalView.zoom_mod - 1.0) > 0.02)
			{
				snprintf (rbuf, sizeof (rbuf), "OPTICS %.1fx [0]  BRIDGE [V]",
						OrbitalView.zoom_mod);
				drawSmallText (w - RES_SCALE (4), text_y, rbuf,
						BUILD_COLOR_RGBA (0x78, 0xC8, 0xF0, 0xFF), ALIGN_RIGHT);
			}
			else
			{
				drawSmallText (w - RES_SCALE (4), text_y,
						"[-/=] OPTICS  BRIDGE [V]",
						BUILD_COLOR_RGBA (0x60, 0xB8, 0xD8, 0xFF), ALIGN_RIGHT);
			}
		}
	}
}

static void
drawBridgeRearView (const BRIDGE_CAM *fwd_bc)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	RECT rv, oldClip, subClip;
	BOOLEAN hadClip;
	BRIDGE_CAM rear_bc;
	double speed = hypot (fs->vx, fs->vy);
	double fwd_dot = (speed > 1e-6)
			? ((fs->vx * fwd_bc->fx + fs->vy * fwd_bc->fy) / speed) : 0.0;
	BOOLEAN retro_flight = (BOOLEAN)((speed > 12.0 && fwd_dot < -0.25)
			|| fs->mode == ORBITAL_MODE_RETRO_BRAKE);
	BOOLEAN decel_burning = (BOOLEAN)(retro_flight && fs->throttle > 0.05);
	BYTE thin = 1;
	BYTE med = (BYTE)(IS_HD ? 2 : 1);

	getBridgeRearViewRect (&rv);
	setupBridgeRearCamera (&rear_bc, fwd_bc,
			(int)rv.extent.width, (int)rv.extent.height);

	hadClip = GetContextClipRect (&oldClip);
	subClip.corner.x = (COORD)(oldClip.corner.x + rv.corner.x);
	subClip.corner.y = (COORD)(oldClip.corner.y + rv.corner.y);
	subClip.extent.width = rv.extent.width;
	subClip.extent.height = rv.extent.height;
	SetContextClipRect (&subClip);

	/* 1. Full 3D aft starfield, planets/shadows/3D Starbase, Lagrange points & trajectories */
	drawBridgeStarfield (&rear_bc);
	drawBridgeWorldAndPaths (&rear_bc);

	/* 2. Aft center ticks & Prograde / Retrograde flight-path markers */
	{
		int rw = rear_bc.view_w;
		int rh = rear_bc.view_h;
		double rcx = rear_bc.cx;
		double rcy = rear_bc.cy;
		double t_in = (double)RES_SCALE (2);
		double t_out = (double)RES_SCALE (5);

		SetContextForeGroundColor (BUILD_COLOR_RGBA (0x2E, 0x70, 0x8E, 0xCC));
		drawViewportLine (rcx - t_out, rcy, rcx - t_in, rcy, thin);
		drawViewportLine (rcx + t_in, rcy, rcx + t_out, rcy, thin);
		drawViewportLine (rcx, rcy - t_out * 0.7, rcx, rcy - t_in, thin);
		drawViewportLine (rcx, rcy + t_in, rcx, rcy + t_out * 0.7, thin);

		if (speed > 8.0)
		{
			double v_ang = atan2 (fs->vy, fs->vx);
			double d_pro = Orbital_WrapAngle (v_ang - rear_bc.look_heading);
			double d_ret = Orbital_WrapAngle (v_ang + M_PI - rear_bc.look_heading);
			double mr = (double)RES_SCALE (3);

			if (fabs (d_pro) < 1.15)
			{
				double d_sc = rear_bc.mirror_x ? -d_pro : d_pro;
				double px = rcx + tan (d_sc) * rear_bc.focal * rear_bc.cos_r;
				double py = rcy + tan (d_sc) * rear_bc.focal * rear_bc.sin_r;
				if (px >= 4.0 && px <= (double)(rw - 4)
						&& py >= 6.0 && py <= (double)(rh - 4))
				{
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0x48, 0xFF, 0x98, 0xFF));
					drawClippedCircle (px, py, mr, 0, 0, rw - 1, rh - 1, FALSE, thin);
					drawViewportLine (px - mr * 1.9, py, px - mr, py, thin);
					drawViewportLine (px + mr, py, px + mr * 1.9, py, thin);
					drawViewportLine (px, py - mr * 1.8, px, py - mr, thin);
				}
			}

			if (fabs (d_ret) < 1.15)
			{
				double d_sc = rear_bc.mirror_x ? -d_ret : d_ret;
				double rx = rcx + tan (d_sc) * rear_bc.focal * rear_bc.cos_r;
				double ry = rcy + tan (d_sc) * rear_bc.focal * rear_bc.sin_r;
				if (rx >= 4.0 && rx <= (double)(rw - 4)
						&& ry >= 6.0 && ry <= (double)(rh - 4))
				{
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0xB8, 0x7E, 0x2C, 0xD0));
					drawViewportLine (rx - mr * 0.85, ry - mr * 0.85,
							rx + mr * 0.85, ry + mr * 0.85, thin);
					drawViewportLine (rx + mr * 0.85, ry - mr * 0.85,
							rx - mr * 0.85, ry + mr * 0.85, thin);
				}
			}
		}

		/* Compact header inside rear monitor */
		drawSmallText (RES_SCALE (4), RES_SCALE (8), "REAR VIEW",
				retro_flight
					? BUILD_COLOR_RGBA (0xFF, 0xD4, 0x60, 0xFF)
					: BUILD_COLOR_RGBA (0x58, 0xA8, 0xCC, 0xFF),
				ALIGN_LEFT);
		if (retro_flight)
		{
			drawSmallText (rw - RES_SCALE (4), RES_SCALE (8),
					decel_burning ? "DECEL" : "RETRO",
					decel_burning
						? BUILD_COLOR_RGBA (0x48, 0xFF, 0x98, 0xFF)
						: BUILD_COLOR_RGBA (0xFF, 0xB8, 0x38, 0xFF),
					ALIGN_RIGHT);
		}
	}

	SetContextClipRect (hadClip ? &oldClip : NULL);

	/* 3. Cockpit Monitor Bezel & Corner Brackets */
	{
		int x0 = (int)rv.corner.x;
		int y0 = (int)rv.corner.y;
		int x1 = x0 + (int)rv.extent.width - 1;
		int y1 = y0 + (int)rv.extent.height - 1;
		int arm = RES_SCALE (6);
		Color frame_col = retro_flight
				? BUILD_COLOR_RGBA (0x98, 0x78, 0x30, 0xFF)
				: BUILD_COLOR_RGBA (0x24, 0x60, 0x82, 0xFF);
		Color corner_col = retro_flight
				? BUILD_COLOR_RGBA (0xFF, 0xC8, 0x48, 0xFF)
				: BUILD_COLOR_RGBA (0x50, 0xC4, 0xE8, 0xFF);

		SetContextForeGroundColor (frame_col);
		drawViewportLine (x0, y0, x1, y0, thin);
		drawViewportLine (x0, y1, x1, y1, thin);
		drawViewportLine (x0, y0, x0, y1, thin);
		drawViewportLine (x1, y0, x1, y1, thin);

		SetContextForeGroundColor (corner_col);
		drawViewportLine (x0, y0, x0 + arm, y0, med);
		drawViewportLine (x0, y0, x0, y0 + arm, med);
		drawViewportLine (x1, y0, x1 - arm, y0, med);
		drawViewportLine (x1, y0, x1, y0 + arm, med);
		drawViewportLine (x0, y1, x0 + arm, y1, med);
		drawViewportLine (x0, y1, x0, y1 - arm, med);
		drawViewportLine (x1, y1, x1 - arm, y1, med);
		drawViewportLine (x1, y1, x1, y1 - arm, med);
	}
}

static int
pickBridgeBodyAtScreenPos (int mx, int my)
{
	BRIDGE_CAM bc, cam;
	RECT rv;
	int i, best = ORBITAL_TARGET_NONE;
	double best_d = (double)RES_SCALE (20);
	double px_in = (double)mx;
	double py_in = (double)my;

	setupBridgeCamera (&bc);
	getBridgeRearViewRect (&rv);
	if (!OrbitalView.full_map_open
			&& mx >= rv.corner.x && mx < rv.corner.x + rv.extent.width
			&& my >= rv.corner.y && my < rv.corner.y + rv.extent.height)
	{
		setupBridgeRearCamera (&cam, &bc,
				(int)rv.extent.width, (int)rv.extent.height);
		px_in = (double)(mx - rv.corner.x);
		py_in = (double)(my - rv.corner.y);
		best_d = (double)RES_SCALE (16);
	}
	else
	{
		cam = bc;
	}

	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		double sx, sy, pz, sr, hit_r, d;
		if (!bridgeProjectWorld (&cam, OrbitalSys.bodies[i].x,
				OrbitalSys.bodies[i].y, 0.0, &sx, &sy, &pz))
			continue;
		sr = (OrbitalSys.bodies[i].surf_radius / pz) * cam.focal;
		hit_r = (sr > (double)RES_SCALE (14)) ? sr : (double)RES_SCALE (14);
		d = hypot (px_in - sx, py_in - sy);
		if (d <= hit_r && d < best_d)
		{
			best_d = d;
			best = i;
		}
	}
	return best;
}

void
OrbitalView_DrawFrame (void)
{
	if (!OrbitalSys.initialized)
		return;

	OrbitalView.frame_tick++;

	/* Smooth logarithmic dynamic zoom + zero-lag velocity-fed camera tracking */
	{
		double desired_zoom, target_cx, target_cy;
		double ease = (fabs (OrbitalView.zoom_mod - 1.0) > 0.01) ? 0.18 : 0.075;
		double target_roll = clampd (-OrbitalSys.flagship.ang_vel * 0.042, -0.16, 0.16);
		double cam_alpha = 0.22;
		computeDesiredCamera (&desired_zoom, &target_cx, &target_cy);
		if (OrbitalView.cam_zoom < 0.0005)
			OrbitalView.cam_zoom = desired_zoom;
		else
			OrbitalView.cam_zoom *= pow (desired_zoom / OrbitalView.cam_zoom, ease);

		/* Feed ship displacement forward so high speed or extreme close-up zoom
		 * NEVER causes the Flagship to lag off the edge of the viewport! */
		if (OrbitalView.cam_zoom >= 0.009)
		{
			OrbitalView.cam_x += OrbitalSys.flagship.vx * (1.0 / 30.0);
			OrbitalView.cam_y += OrbitalSys.flagship.vy * (1.0 / 30.0);
		}
		if (OrbitalView.cam_zoom > ORBITAL_ZOOM_MAX_SD)
		{
			double t_lock = clampd ((OrbitalView.cam_zoom - ORBITAL_ZOOM_MAX_SD) / 1.2, 0.0, 1.0);
			cam_alpha = 0.22 + 0.78 * t_lock;
		}
		OrbitalView.cam_x += (target_cx - OrbitalView.cam_x) * cam_alpha;
		OrbitalView.cam_y += (target_cy - OrbitalView.cam_y) * cam_alpha;
		OrbitalView.bridge_roll += (target_roll - OrbitalView.bridge_roll) * 0.14;
	}

	updateMinimapAutoZoom ();

	/* Scale manual turning sensitivity smoothly when zoomed into Bridge telephoto optics */
	if (OrbitalView.bridge_view && OrbitalView.zoom_mod > 1.0)
	{
		double opt_sc = clampd (pow (OrbitalView.zoom_mod, 0.42), 1.0, 3.60);
		OrbitalSys.manual_turn_optics_scale = opt_sc;
	}
	else
	{
		OrbitalSys.manual_turn_optics_scale = 1.0;
	}

	BatchGraphics ();
	if (OrbitalView.bridge_view)
	{
		BRIDGE_CAM bc;
		setupBridgeCamera (&bc);
		drawBridgeStarfield (&bc);
		drawBridgeWorldAndPaths (&bc);
		drawBridgeCanopyHud (&bc);
		if (!OrbitalView.full_map_open)
			drawBridgeRearView (&bc);
		drawMinimap ();
		drawHud ();
	}
	else
	{
		drawParallaxStars ();
		drawWorldBodies ();
		drawTrajectoryAndGuideline ();
		drawAlienVessels ();
		drawVectorFlagship ();
		drawMinimap ();
		drawHud ();
	}
	UnbatchGraphics ();
}

/* Direct SDL/Canvas mouse targeting — works reliably even when MegaMod's
 * optMouseInput setting is 0 (disabled by default)! */
void
OrbitalView_HandleMouse (void)
{
	RECT clip, map_rect;
	POINT screen_pt, pt;
	Uint32 buttons;
	BOOLEAN left_now, right_now, left_edge, right_edge;
	int picked = ORBITAL_TARGET_NONE;
	BOOLEAN clicked_rim = FALSE;

	if (!OrbitalSys.initialized)
		return;

	GetContextClipDiRect (&clip, SpaceContext);
	screen_pt = ScaleCanvas ();
	buttons = SDL_GetMouseState (NULL, NULL);

	left_now = (BOOLEAN)((buttons & SDL_BUTTON_LMASK) != 0
			|| CurrentInputState.menu[MOUSE_BTN_LEFT]);
	right_now = (BOOLEAN)((buttons & SDL_BUTTON_RMASK) != 0
			|| CurrentInputState.menu[MOUSE_BTN_RIGHT]);
	left_edge = (BOOLEAN)(left_now && !prev_mouse_left);
	right_edge = (BOOLEAN)(right_now && !prev_mouse_right);
	prev_mouse_left = left_now;
	prev_mouse_right = right_now;

	if (!pointWithinRect (clip, screen_pt))
	{
		hovered_body = ORBITAL_TARGET_NONE;
		return;
	}

	pt.x = screen_pt.x - clip.corner.x;
	pt.y = screen_pt.y - clip.corner.y;
	getMinimapRect (&map_rect);

	/* Compute hovered body for responsive visual feedback & clicking */
	if (!OrbitalView.map_hidden && pointWithinRect (map_rect, pt))
	{
		double wx, wy;
		double pick_r = OrbitalView.map_radius * 0.14;
		mapMinimapToWorld (&map_rect, pt.x, pt.y, &wx, &wy);
		picked = Orbital_FindBodyAtWorldPos (wx, wy, pick_r);
		if (picked < 0 && hypot (wx, wy) > ORBITAL_SYSTEM_RADIUS * 0.80)
			clicked_rim = TRUE;
	}
	else if (!OrbitalView.full_map_open)
	{
		if (OrbitalView.bridge_view)
		{
			picked = pickBridgeBodyAtScreenPos (pt.x, pt.y);
		}
		else
		{
			double wx, wy;
			double pick_r = (double)RES_SCALE (18) / OrbitalView_PixelsPerOU ();
			if (pick_r < 75.0)
				pick_r = 75.0;
			OrbitalView_ScreenToWorld (pt.x, pt.y, &wx, &wy);
			picked = Orbital_FindBodyAtWorldPos (wx, wy, pick_r);
		}
	}

	hovered_body = picked;
	UQM_SetCursor (picked >= 0 ? CURSOR_CROSSHAIR_HILITE : CURSOR_CROSSHAIR);

	if (right_edge)
	{
		Orbital_CancelAutopilot ();
		return;
	}

	if (left_edge)
	{
		if (picked >= 0)
		{
			Orbital_SetTarget (picked, TRUE);
		}
		else if (clicked_rim)
		{
			Orbital_SetTarget (ORBITAL_TARGET_RIM, TRUE);
		}
	}
}
