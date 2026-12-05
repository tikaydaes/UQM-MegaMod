/*
 *  Precursor Orbital Mechanics Renderer, Textured Planets/Shadows/Eclipses,
 *  Authentic Vector Precursor Flagship, Alien/Station Icons, Minimap & Mouse
 */

#include "orbital_view.h"
#include "flagship_vector.h"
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

/* Three-regime dynamic camera zoom (SD pixels per OU; x4 in 4x HD):
 * 1. Deep interplanetary space: zooms WAY out (down to 0.022 SD px/OU, ~10,300 OU
 *    across!) automatically framing the nearest planet(s) from far away.
 * 2. Planetary neighborhood (NOT locked in orbit): smoothly zooms in to ~0.135-0.165
 *    SD px/OU (~1,450-1,800 OU across) so the planet AND all its moons stay in view.
 * 3. Locked in Orbit (ORBITAL_MODE_ORBIT_LOCK ONLY): zooms all the way in to
 *    0.50-0.64 SD px/OU right above the colossal native-HD planet surface! */
#define ORBITAL_ZOOM_MIN_SD      0.022
#define ORBITAL_ZOOM_APPROACH_SD 0.165
#define ORBITAL_ZOOM_MAX_SD      0.64

double
OrbitalView_MaxPixelsPerOU (void)
{
	return ORBITAL_ZOOM_MAX_SD * (double)RES_SCALE (1);
}

double
OrbitalView_PixelsPerOU (void)
{
	double z = (OrbitalView.cam_zoom > 0.01) ? OrbitalView.cam_zoom : ORBITAL_ZOOM_MIN_SD;
	return z * (double)RES_SCALE (1);
}

static void
computeDesiredCamera (double *out_zoom, double *out_cx, double *out_cy)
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

	/* Regime 3: ONLY when locked into orbit, zoom right in above the planet/moon */
	if (fs->mode == ORBITAL_MODE_ORBIT_LOCK
			&& fs->orbit_lock_body >= 1
			&& fs->orbit_lock_body < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *lb = &OrbitalSys.bodies[fs->orbit_lock_body];
		if (lb->is_gas_giant)
			*out_zoom = 0.50;
		else if (lb->kind == ORBITAL_BODY_MOON)
			*out_zoom = 0.64;
		else
			*out_zoom = 0.58;

		/* Frame the Flagship flying right above the towering planet curvature */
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

void
OrbitalView_Init (void)
{
	double z, cx, cy;
	memset (&OrbitalView, 0, sizeof (OrbitalView));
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
	OrbitalView.frame_tick = 0;
	hovered_body = ORBITAL_TARGET_NONE;
	prev_mouse_left = FALSE;
	prev_mouse_right = FALSE;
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
drawViewportLine (double ax, double ay, double bx, double by, BYTE thickness)
{
	drawClippedLine (ax, ay, bx, by,
			0, 0, SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1, thickness);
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

	/* High-resolution smooth circle tessellation (~5px max chord) */
	segs = (int)floor ((2.0 * M_PI * r) / 5.0 + 0.5);
	if (segs < 48) segs = 48;
	if (segs > 220) segs = 220;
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
		rx = (int)floor (cx + half_w + 0.5);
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

/* Draw directional 3D sun terminator shadow + parent-planet lunar eclipse shadow
 * using alpha-blended scanlines directly over a textured planet/moon sphere! */
static void
drawDirectionalShadowAndEclipse (const ORBITAL_BODY *b,
		int bx, int by, double r_px, double scale)
{
	int w = SIS_SCREEN_WIDTH - 1;
	int h = SIS_SCREEN_HEIGHT - 1;
	int iy_start, iy_end, iy;
	int step_y = (r_px > 120.0) ? 4 : ((r_px > 48.0) ? 2 : 1);
	double dist_sun = hypot (b->x, b->y);
	double sun_ux = (dist_sun > 1.0) ? (-b->x / dist_sun) : 1.0;
	double sun_uy = (dist_sun > 1.0) ? (-b->y / dist_sun) : 0.0;

	/* Optional lunar eclipse geometry if this body is a moon */
	BOOLEAN check_eclipse = FALSE;
	double p_x = 0.0, p_y = 0.0, p_rad = 0.0;
	double sh_ux = 1.0, sh_uy = 0.0; /* anti-solar unit axis from star through planet */
	double sh_px = 0.0, sh_py = 1.0; /* perpendicular to shadow axis */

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
		double ny_norm;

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

		/* 1. Directional Sun Night-Side Terminator (smooth 3-band alpha ramp)
		 * Solve nx * sun_ux + ny_norm * sun_uy = thresh on this scanline */
		{
			static const double thresholds[3] = { 0.14, -0.10, -0.34 };
			static const BYTE alphas[3]       = { 68,   92,    112 };
			int band;

			for (band = 0; band < 3; ++band)
			{
				int sx0 = lx, sx1 = rx;
				double thresh = thresholds[band];

				if (fabs (sun_ux) < 1e-4)
				{
					/* Sun directly above or below: entire scanline is either lit or shaded */
					if (ny_norm * sun_uy >= thresh)
						continue;
				}
				else
				{
					double x_split = (double)bx + ((thresh - ny_norm * sun_uy) / sun_ux) * r_px;
					if (sun_ux > 0.0)
					{
						/* Sun is to the right (+X), so shadow is to the LEFT (x < x_split) */
						int split_i = (int)floor (x_split + 0.5);
						if (split_i < sx1) sx1 = split_i;
					}
					else
					{
						/* Sun is to the left (-X), so shadow is to the RIGHT (x > x_split) */
						int split_i = (int)ceil (x_split);
						if (split_i > sx0) sx0 = split_i;
					}
				}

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

		/* 2. Planetary Lunar Eclipse Shadow Cone cast onto this moon
		 * Solved analytically into at most 3 horizontal scanline bands per row
		 * (O(r_px) DCQ commands instead of O(r_px^2) per-cell rectangles!). */
		if (check_eclipse && scale > 1e-6)
		{
			static const double e_rad_mul[3] = { 1.12, 1.01, 0.90 };
			static const BYTE e_alphas[3]    = { 60,   76,   116 };
			double wy = b->y + dy / scale;
			double c_perp = (b->x - p_x) * sh_px + (wy - p_y) * sh_py;
			int eband;

			for (eband = 0; eband < 3; ++eband)
			{
				double rad_lim = p_rad * e_rad_mul[eband];
				int ex0 = lx, ex1 = rx;

				if (fabs (sh_px) < 1e-4)
				{
					if (fabs (c_perp) >= rad_lim)
						continue;
				}
				else
				{
					double u0 = (-rad_lim - c_perp) / sh_px;
					double u1 = ( rad_lim - c_perp) / sh_px;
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
static void
drawVectorStarbase (int cx, int cy, double r_px, BOOLEAN destroyed)
{
	BYTE thick = (BYTE)RES_SCALE (1);
	double rot = (double)OrbitalView.frame_tick * (destroyed ? 0.004 : 0.012);
	int w = SIS_SCREEN_WIDTH - 1;
	int h = SIS_SCREEN_HEIGHT - 1;
	int k;
	Color main_col = destroyed
			? BUILD_COLOR_RGBA (0xA8, 0x64, 0x38, 0xFF)
			: BUILD_COLOR_RGBA (0x60, 0xC8, 0xFF, 0xFF);
	Color accent_col = destroyed
			? BUILD_COLOR_RGBA (0xFF, 0x90, 0x30, 0xFF)
			: BUILD_COLOR_RGBA (0xD8, 0xF4, 0xFF, 0xFF);

	/* Outer octagonal orbital habitat ring */
	SetContextForeGroundColor (main_col);
	for (k = 0; k < 8; ++k)
	{
		double a0, a1;
		if (destroyed && (k == 2 || k == 5))
			continue; /* breached hull sections */
		a0 = rot + (double)k * (M_PI / 4.0);
		a1 = rot + (double)(k + 1) * (M_PI / 4.0);
		drawViewportLine (
				(double)cx + cos (a0) * r_px, (double)cy + sin (a0) * r_px,
				(double)cx + cos (a1) * r_px, (double)cy + sin (a1) * r_px,
				thick);
		drawViewportLine (
				(double)cx + cos (a0) * r_px * 0.78, (double)cy + sin (a0) * r_px * 0.78,
				(double)cx + cos (a1) * r_px * 0.78, (double)cy + sin (a1) * r_px * 0.78,
				thick);
	}

	/* 4 structural docking spokes + docking bay pylons */
	SetContextForeGroundColor (accent_col);
	for (k = 0; k < 4; ++k)
	{
		double a = rot + (double)k * (M_PI * 0.5);
		if (destroyed && k == 1)
			continue;
		drawViewportLine (
				(double)cx + cos (a) * r_px * 0.28, (double)cy + sin (a) * r_px * 0.28,
				(double)cx + cos (a) * r_px * 1.12, (double)cy + sin (a) * r_px * 1.12,
				thick);
	}

	/* Counter-rotating inner sensor hub & glowing Precursor core */
	SetContextForeGroundColor (main_col);
	drawClippedCircle ((double)cx, (double)cy, r_px * 0.42, 0, 0, w, h, FALSE, thick);
	SetContextForeGroundColor (destroyed
			? BUILD_COLOR_RGBA (0xFF, 0x58, 0x20, 0xFF)
			: BUILD_COLOR_RGBA (0x40, 0xFF, 0xD8, 0xFF));
	drawClippedDisc ((double)cx, (double)cy, r_px * 0.18, 0, 0, w, h);

	/* Pulsing docking beacons */
	if (((OrbitalView.frame_tick >> 3) & 1) == 0)
	{
		SetContextForeGroundColor (destroyed
				? BUILD_COLOR_RGBA (0xFF, 0x40, 0x20, 0xFF)
				: BRIGHT_GREEN_COLOR);
		for (k = 0; k < 4; ++k)
		{
			double a = rot + (double)k * (M_PI * 0.5);
			int bx = (int)floor ((double)cx + cos (a) * r_px * 1.14 + 0.5);
			int by = (int)floor ((double)cy + sin (a) * r_px * 1.14 + 0.5);
			drawClippedDisc ((double)bx, (double)by, (double)RES_SCALE (2), 0, 0, w, h);
		}
	}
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

	/* 2. Natural L1 gravitational null ("Lagrange / Jump Pocket") markers */
	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		int lx, ly;
		int d = RES_SCALE (4);
		BOOLEAN is_llocked = (OrbitalSys.flagship.mode == ORBITAL_MODE_LAGRANGE_LOCK
				&& OrbitalSys.flagship.lagrange_lock_idx == i);

		OrbitalView_WorldToScreen (OrbitalSys.lagrange[i].x, OrbitalSys.lagrange[i].y, &lx, &ly);
		if (lx < -40 || lx > w + 40 || ly < -40 || ly > h + 40)
			continue;

		SetContextForeGroundColor (is_llocked
				? BUILD_COLOR_RGBA (0x60, 0xFF, 0xE0, 0xFF)
				: BUILD_COLOR_RGBA (0x28, 0xA8, 0xC8, 0xFF));
		drawViewportLine (lx, ly - d, lx + d, ly, thin);
		drawViewportLine (lx + d, ly, lx, ly + d, thin);
		drawViewportLine (lx, ly + d, lx - d, ly, thin);
		drawViewportLine (lx - d, ly, lx, ly - d, thin);
		drawClippedCircle ((double)lx, (double)ly,
				ORBITAL_LAGRANGE_SNAP_RADIUS * scale,
				0, 0, w, h, TRUE, thin);
		drawSmallText (lx, ly + d + RES_SCALE (8),
				is_llocked ? "L1 LOCKED" : "L1 NULL",
				is_llocked ? BRIGHT_GREEN_COLOR : BUILD_COLOR_RGBA (0x48, 0xCC, 0xE8, 0xFF),
				ALIGN_CENTER);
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
				/* Native HD vector Precursor Starbase (replaces 6x6 blip) or native 1:1 icon */
				if (b->desc_copy.data_index == PRECURSOR_STARBASE
						|| b->desc_copy.data_index == DESTROYED_STARBASE)
				{
					drawVectorStarbase (bx, by, sr * 0.92,
							(BOOLEAN)(b->desc_copy.data_index == DESTROYED_STARBASE));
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

				if (sphere && sr >= (double)RES_SCALE (2))
				{
					RECT sfr;
					GetFrameRect (sphere, &sfr);
					drawn_r = drawScaledStamp (sphere, bx, by, sr * 2.02);
					if (drawn_r < 2.0)
						drawn_r = sr;
					/* Real-time directional sun terminator shadow + lunar eclipse shadow */
					if (drawn_r >= (double)RES_SCALE (3))
						drawDirectionalShadowAndEclipse (b, bx, by, drawn_r, scale);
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
						drawDirectionalShadowAndEclipse (b, bx, by, drawn_r, scale);
				}

				/* Crisp native Slave Shield glow rings scaling smoothly with camera zoom */
				if (b->is_shielded)
				{
					double sh_r = drawn_r * 1.07;
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x28, 0x58, 0xFF));
					drawClippedCircle ((double)bx, (double)by, sh_r, 0, 0, w, h, FALSE,
							(BYTE)RES_SCALE (2));
					SetContextForeGroundColor (BUILD_COLOR_RGBA (0xFF, 0x60, 0x90, 0x80));
					drawClippedCircle ((double)bx, (double)by, sh_r * 1.05, 0, 0, w, h, TRUE, thin);
				}
			}

			/* Target / hover / 3-flash orbit-assist highlight brackets */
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

			if (b->kind != ORBITAL_BODY_MOON
					|| OrbitalView.cam_zoom >= 0.065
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

static void
drawTrajectoryAndGuideline (void)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	int sx, sy, i;
	BYTE thin = 1;
	BYTE traj_w = IS_HD ? 2 : 1;

	OrbitalView_WorldToScreen (fs->x, fs->y, &sx, &sy);

	/* 1. Gravity-projected trajectory spline (hidden when calmly settled in orbit) */
	if (OrbitalSys.num_predict > 1
			&& !(fs->mode == ORBITAL_MODE_ORBIT_LOCK && fs->orbit_settled))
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

		/* Predicted orbital insertion intercept marker at target's future position */
		if (pl->target_body >= 1 && pl->target_body < OrbitalSys.num_bodies)
		{
			const ORBITAL_BODY *tb = &OrbitalSys.bodies[pl->target_body];
			int ix, iy;
			double ir = tb->orbit_radius * OrbitalView_PixelsPerOU ();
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

	/* 2. Target Heading Guideline (dashed aiming ray at continuous 360° target_heading) */
	if (!(fs->mode == ORBITAL_MODE_ORBIT_LOCK && fs->orbit_settled))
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
			double r0 = (double)RES_SCALE (7) + (double)seg * (ray_len * 0.24);
			double r1 = r0 + ray_len * 0.14;
			drawViewportLine (
					(double)sx + tx * r0, (double)sy + ty * r0,
					(double)sx + tx * r1, (double)sy + ty * r1,
					thin);
		}

		{
			double tip_x = (double)sx + tx * (ray_len + (double)RES_SCALE (5));
			double tip_y = (double)sy + ty * (ray_len + (double)RES_SCALE (5));
			double d = (double)RES_SCALE (2);
			drawViewportLine (tip_x - d, tip_y, tip_x + d, tip_y, thin);
			drawViewportLine (tip_x, tip_y - d, tip_x, tip_y + d, thin);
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
	int w = SIS_SCREEN_WIDTH;
	int h = SIS_SCREEN_HEIGHT;
	double min_y = 1e9, max_y = -1e9;
	double xs[64];
	int i, y, yi0, yi1;

	(void)ctx;
	if (count < 3)
		return;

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

	for (y = yi0; y <= yi1; ++y)
	{
		double sy = (double)y + 0.5;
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
				r.extent.height = 1;
				DrawFilledRectangle (&r);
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
	(void)ctx;
	SetContextForeGroundColor (BUILD_COLOR_RGBA (col.r, col.g, col.b, col.a));
	drawClippedDisc (cx, cy, radius, 0, 0,
			SIS_SCREEN_WIDTH - 1, SIS_SCREEN_HEIGHT - 1);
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
	{
		/* Sleek Precursor Flagship (30px zoomed way out -> 44px up close in orbit in 4x HD)
		 * so huge 320-480px planets tower 8x-11x larger right underneath the ship! */
		double lz = log (OrbitalView.cam_zoom / ORBITAL_ZOOM_MIN_SD)
				/ log (ORBITAL_ZOOM_MAX_SD / ORBITAL_ZOOM_MIN_SD);
		if (lz < 0.0) lz = 0.0;
		if (lz > 1.0) lz = 1.0;
		p.half_len = (double)RES_SCALE (1) * (3.75 + 1.75 * lz);
	}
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

	FlagshipVector_Draw (&ops, &p);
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

	if (!OrbitalView.full_map_open && OrbitalSys.nearest_body >= 1)
	{
		const ORBITAL_BODY *nb = &OrbitalSys.bodies[OrbitalSys.nearest_body];
		const ORBITAL_BODY *parent = (nb->kind == ORBITAL_BODY_MOON && nb->parent_index >= 1)
				? &OrbitalSys.bodies[nb->parent_index]
				: nb;
		BOOLEAN heading_away = FALSE;

		/* If autopilot was engaged toward a different planet (or the rim),
		 * immediately unzoom the PiP minimap to show the full solar system transfer! */
		if (OrbitalSys.flagship.mode == ORBITAL_MODE_AUTOPILOT)
		{
			int tgt = OrbitalSys.flagship.autopilot_target;
			if (tgt == ORBITAL_TARGET_RIM)
			{
				heading_away = TRUE;
			}
			else if (tgt >= 1 && tgt < OrbitalSys.num_bodies)
			{
				const ORBITAL_BODY *tb = &OrbitalSys.bodies[tgt];
				const ORBITAL_BODY *t_parent = (tb->kind == ORBITAL_BODY_MOON && tb->parent_index >= 1)
						? &OrbitalSys.bodies[tb->parent_index]
						: tb;
				if (t_parent->index != parent->index)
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

	/* Lagrange L1 Jump pockets */
	SetContextForeGroundColor (BUILD_COLOR_RGBA (0x28, 0xB0, 0xD8, 0xFF));
	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		int lx, ly;
		mapWorldToMinimap (&r, OrbitalSys.lagrange[i].x, OrbitalSys.lagrange[i].y, &lx, &ly);
		if (lx >= x0 && lx <= x1 && ly >= y0 && ly <= y1)
		{
			RECT dot = { { (COORD)lx, (COORD)ly }, { (COORD)RES_SCALE (1), (COORD)RES_SCALE (1) } };
			DrawFilledRectangle (&dot);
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
				&& OrbitalSys.flagship.orbit_settled
				&& OrbitalSys.flagship.orbit_lock_body >= 1
				&& OrbitalSys.flagship.orbit_lock_body < OrbitalSys.num_bodies
				&& hypot (OrbitalSys.bodies[OrbitalSys.flagship.orbit_lock_body].vx,
						OrbitalSys.bodies[OrbitalSys.flagship.orbit_lock_body].vy) < 0.5)
		{
			/* Stationary locked orbit: draw exact bright-green circle aligned with the body */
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
			SetContextForeGroundColor (
					OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK
					? BUILD_COLOR_RGBA (0x40, 0xFF, 0x78, 0xFF)
					: BUILD_COLOR_RGBA (0x38, 0xA8, 0xC8, 0xFF));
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
			if (pl->target_body >= 1 && pl->target_body < OrbitalSys.num_bodies)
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
	int x = RES_SCALE (4);
	int y = RES_SCALE (8);
	int line_h = RES_SCALE (7);
	double speed = hypot (fs->vx, fs->vy);
	const char *mode_str;
	Color mode_col;

	switch (fs->mode)
	{
		case ORBITAL_MODE_ORBIT_LOCK:
			mode_str = fs->orbit_settled ? "STABLE ORBIT" : "ORBIT INSERTION";
			mode_col = BRIGHT_GREEN_COLOR;
			break;
		case ORBITAL_MODE_LAGRANGE_LOCK:
			mode_str = "LAGRANGE LOCK";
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
			if (fs->assist_body >= 1 && fs->assist_body < OrbitalSys.num_bodies)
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

	snprintf (buf, sizeof (buf), "VEL %.0f%s",
			speed,
			OrbitalSys.scoop_active ? " [SCOOP]" : "");
	drawSmallText (x, y, buf, BUILD_COLOR_RGBA (0xB0, 0xC8, 0xDC, 0xFF), ALIGN_LEFT);
	y += line_h;

	if (OrbitalSys.selected_target == ORBITAL_TARGET_RIM)
	{
		drawSmallText (x, y, "TGT: SYSTEM RIM",
				BUILD_COLOR_RGBA (0x80, 0xD0, 0xA0, 0xFF), ALIGN_LEFT);
	}
	else if (OrbitalSys.selected_target >= 1
			&& OrbitalSys.selected_target < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *tb = &OrbitalSys.bodies[OrbitalSys.selected_target];
		double d = hypot (fs->x - tb->x, fs->y - tb->y);
		snprintf (buf, sizeof (buf), "TGT: %s (%.0f)", tb->label, d);
		drawSmallText (x, y, buf, BUILD_COLOR_RGBA (0x80, 0xD8, 0x98, 0xFF), ALIGN_LEFT);
	}

	{
		int by = SIS_SCREEN_HEIGHT - RES_SCALE (5);

		if (Orbital_CanEnterOrbit ())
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
			const char *tgt_name = (OrbitalSys.selected_target == ORBITAL_TARGET_RIM)
					? "SYSTEM RIM"
					: ((OrbitalSys.selected_target >= 1
							&& OrbitalSys.selected_target < OrbitalSys.num_bodies)
						? OrbitalSys.bodies[OrbitalSys.selected_target].label
						: "TARGET");
			snprintf (buf, sizeof (buf), "ORBIT (%s) - ENTER: AUTOPILOT -> %s",
					lb->label, tgt_name);
			drawSmallText (SIS_SCREEN_WIDTH >> 1, by, buf,
					BUILD_COLOR_RGBA (0x80, 0xF0, 0xB8, 0xFF), ALIGN_CENTER);
			by -= line_h;
		}

		else if (fs->mode == ORBITAL_MODE_AUTOPILOT && OrbitalSys.plan.valid)
		{
			const ORBITAL_FLIGHT_PLAN *pl = &OrbitalSys.plan;
			const char *tgt_name = (pl->target_body == ORBITAL_TARGET_RIM)
					? "SYSTEM RIM"
					: ((pl->target_body >= 1 && pl->target_body < OrbitalSys.num_bodies)
						? OrbitalSys.bodies[pl->target_body].label
						: "TARGET");
			double rem_eta = pl->eta_sec - pl->elapsed_sec;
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
				&& fs->assist_body >= 1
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

void
OrbitalView_DrawFrame (void)
{
	if (!OrbitalSys.initialized)
		return;

	OrbitalView.frame_tick++;

	/* Smooth logarithmic dynamic zoom + orbit-framing camera center */
	{
		double desired_zoom, target_cx, target_cy;
		computeDesiredCamera (&desired_zoom, &target_cx, &target_cy);
		if (OrbitalView.cam_zoom < 0.005)
			OrbitalView.cam_zoom = desired_zoom;
		else
			OrbitalView.cam_zoom *= pow (desired_zoom / OrbitalView.cam_zoom, 0.075);
		OrbitalView.cam_x += (target_cx - OrbitalView.cam_x) * 0.22;
		OrbitalView.cam_y += (target_cy - OrbitalView.cam_y) * 0.22;
	}

	updateMinimapAutoZoom ();

	BatchGraphics ();
	drawParallaxStars ();
	drawWorldBodies ();
	drawTrajectoryAndGuideline ();
	drawAlienVessels ();
	drawVectorFlagship ();
	drawMinimap ();
	drawHud ();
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
		if (picked < 1 && hypot (wx, wy) > ORBITAL_SYSTEM_RADIUS * 0.80)
			clicked_rim = TRUE;
	}
	else if (!OrbitalView.full_map_open)
	{
		double wx, wy;
		double pick_r = (double)RES_SCALE (18) / OrbitalView_PixelsPerOU ();
		if (pick_r < 75.0)
			pick_r = 75.0;
		OrbitalView_ScreenToWorld (pt.x, pt.y, &wx, &wy);
		picked = Orbital_FindBodyAtWorldPos (wx, wy, pick_r);
	}

	hovered_body = picked;
	UQM_SetCursor (picked >= 1 ? CURSOR_CROSSHAIR_HILITE : CURSOR_CROSSHAIR);

	if (right_edge)
	{
		Orbital_CancelAutopilot ();
		return;
	}

	if (left_edge)
	{
		if (picked >= 1)
		{
			Orbital_SetTarget (picked, TRUE);
		}
		else if (clicked_rim)
		{
			Orbital_SetTarget (ORBITAL_TARGET_RIM, TRUE);
		}
	}
}
