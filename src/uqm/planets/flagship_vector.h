#ifndef UQM_PLANETS_FLAGSHIP_VECTOR_H_
#define UQM_PLANETS_FLAGSHIP_VECTOR_H_

#include <math.h>
#include <stdint.h>

/* ============================================================================
 * Authentic Star Control II Precursor Flagship (Vindicator) Vector Renderer
 *
 * Geometry measured directly from the HD top-down Precursor hull blueprint
 * (content/addons/mm-hd/ui/outfit/outfit-000.png, 967x364 top-down aspect),
 * normalized to half-length R = 1.0 (x in [-1.000, +1.000], y in [-0.376, +0.376]).
 *
 * Renderer-agnostic: uses three simple primitives (fill_poly, stroke_line,
 * fill_circle) so the exact same code renders inside UQM's orbital_view.c
 * and in full-resolution offline inspection renders.
 * ============================================================================ */

typedef struct
{
	uint8_t r, g, b, a;
} FV_Color;

typedef struct
{
	double x, y;
} FV_Pt;

typedef struct
{
	void *ctx;
	void (*fill_poly) (void *ctx, const FV_Pt *pts, int count, FV_Color col);
	void (*stroke_line) (void *ctx, double x0, double y0, double x1, double y1,
			double width, FV_Color col);
	void (*fill_circle) (void *ctx, double cx, double cy, double radius,
			FV_Color col);
} FV_Ops;

/* Module visual categories for the 16 central spine slots */
enum
{
	FV_MOD_EMPTY = 0,
	FV_MOD_FUEL,
	FV_MOD_CREW,
	FV_MOD_STORAGE,
	FV_MOD_WEAPON,
	FV_MOD_DYNAMO,
	FV_MOD_OTHER
};

typedef struct
{
	double cx, cy;          /* Center in screen/canvas pixels */
	double half_len;        /* Half-length R in pixels (total length = 2 * R) */
	double angle;           /* Heading in radians (0 = pointing right +X) */
	int is_red_3do;         /* 0 = classic green aft reactor, 1 = 3DO red reactor */
	int num_thrusters;      /* 0..11 installed Fusion Thrusters on outer rails */
	int num_jets;           /* 0..8 installed Turning Jets in rail circular sockets */
	uint8_t modules[16];    /* FV_MOD_* for each of the 16 central spine slots */
	double throttle;        /* 0.0..1.0 main thruster burn intensity */
	double flicker;         /* 0.8..1.2 plume animation flicker */
	int rcs_cmd;            /* -1 CCW, 0 off, +1 CW rotational RCS jets */
	int retro_rcs;          /* 1 = forward-facing braking jets firing off nacelle noses */
	int show_bare_hull;     /* 1 = draw bare Precursor frame matching outfit-000.png */
} FV_Params;

static inline FV_Color
fv_rgba (uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
	FV_Color c;
	c.r = r; c.g = g; c.b = b; c.a = a;
	return c;
}

static inline FV_Color
fv_rgb (uint8_t r, uint8_t g, uint8_t b)
{
	return fv_rgba (r, g, b, 255);
}

static inline FV_Pt
fv_xform (const FV_Params *p, double c_ang, double s_ang, double lx, double ly)
{
	FV_Pt out;
	double sx = lx * p->half_len;
	double sy = ly * p->half_len;
	out.x = p->cx + sx * c_ang - sy * s_ang;
	out.y = p->cy + sx * s_ang + sy * c_ang;
	return out;
}

static inline void
fv_fill_local_poly (const FV_Ops *ops, const FV_Params *p, double c_ang, double s_ang,
		const double *xy, int count, double y_flip, FV_Color col)
{
	FV_Pt pts[48];
	int i;
	if (count > 48)
		count = 48;
	for (i = 0; i < count; ++i)
		pts[i] = fv_xform (p, c_ang, s_ang, xy[i * 2], xy[i * 2 + 1] * y_flip);
	ops->fill_poly (ops->ctx, pts, count, col);
}

static inline void
fv_stroke_local_poly (const FV_Ops *ops, const FV_Params *p, double c_ang, double s_ang,
		const double *xy, int count, double y_flip, int closed,
		double stroke_w, FV_Color col)
{
	int i, n = closed ? count : (count - 1);
	for (i = 0; i < n; ++i)
	{
		int j = (i + 1) % count;
		FV_Pt a = fv_xform (p, c_ang, s_ang, xy[i * 2], xy[i * 2 + 1] * y_flip);
		FV_Pt b = fv_xform (p, c_ang, s_ang, xy[j * 2], xy[j * 2 + 1] * y_flip);
		ops->stroke_line (ops->ctx, a.x, a.y, b.x, b.y, stroke_w, col);
	}
}

static inline void
fv_line (const FV_Ops *ops, const FV_Params *p, double c_ang, double s_ang,
		double x0, double y0, double x1, double y1, double y_flip,
		double stroke_w, FV_Color col)
{
	FV_Pt a = fv_xform (p, c_ang, s_ang, x0, y0 * y_flip);
	FV_Pt b = fv_xform (p, c_ang, s_ang, x1, y1 * y_flip);
	ops->stroke_line (ops->ctx, a.x, a.y, b.x, b.y, stroke_w, col);
}

static inline void
fv_rect (const FV_Ops *ops, const FV_Params *p, double c_ang, double s_ang,
		double x0, double y0, double x1, double y1, double y_flip, FV_Color col)
{
	double xy[8];
	xy[0] = x0; xy[1] = y0;
	xy[2] = x1; xy[3] = y0;
	xy[4] = x1; xy[5] = y1;
	xy[6] = x0; xy[7] = y1;
	fv_fill_local_poly (ops, p, c_ang, s_ang, xy, 4, y_flip, col);
}

static inline void
fv_circle (const FV_Ops *ops, const FV_Params *p, double c_ang, double s_ang,
		double lx, double ly, double y_flip, double lrad, FV_Color col)
{
	FV_Pt c = fv_xform (p, c_ang, s_ang, lx, ly * y_flip);
	double r = lrad * p->half_len;
	if (r < 0.75)
		r = 0.75;
	ops->fill_circle (ops->ctx, c.x, c.y, r, col);
}

/* Draw a smooth half-elliptical dome from angle -pi/2..+pi/2 around (cx, 0) */
static inline void
fv_fill_aft_dome_shell (const FV_Ops *ops, const FV_Params *p, double c_ang, double s_ang,
		double x_base, double rx, double ry, FV_Color col)
{
	const int segs = 18;
	FV_Pt pts[22];
	int i;
	for (i = 0; i <= segs; ++i)
	{
		double t = -1.5707963267948966 + 3.1415926535897932 * (double)i / (double)segs;
		double lx = x_base - cos (t) * rx;
		double ly = sin (t) * ry;
		pts[i] = fv_xform (p, c_ang, s_ang, lx, ly);
	}
	ops->fill_poly (ops->ctx, pts, segs + 1, col);
}

static inline void
FlagshipVector_Draw (const FV_Ops *ops, const FV_Params *p)
{
	double c_ang = cos (p->angle);
	double s_ang = sin (p->angle);
	double R = p->half_len;
	double sw_thin = (R * 0.0045 > 1.0) ? (R * 0.0045) : 1.0;
	double sw_med  = (R * 0.0080 > 1.2) ? (R * 0.0080) : 1.2;
	int side, i;

	/* Authentic Precursor palette sampled from HD outfit-000.png / outfit-red.png */
	const FV_Color hull_dark   = fv_rgb (0x08, 0x3D, 0x5C);
	const FV_Color hull_mid    = fv_rgb (0x0E, 0x6D, 0x99);
	const FV_Color hull_hi     = fv_rgb (0x1B, 0x93, 0xC4);
	const FV_Color hull_spec   = fv_rgb (0x48, 0xC4, 0xEC);
	const FV_Color hull_outline= fv_rgb (0x04, 0x22, 0x36);

	const FV_Color steel_dark  = fv_rgb (0x2E, 0x34, 0x3C);
	const FV_Color steel_mid   = fv_rgb (0x5E, 0x68, 0x74);
	const FV_Color steel_hi    = fv_rgb (0x92, 0x9C, 0xA8);
	const FV_Color steel_spec  = fv_rgb (0xCC, 0xD4, 0xDE);

	const FV_Color visor_dark  = fv_rgb (0x0D, 0x58, 0x1A);
	const FV_Color visor_mid   = fv_rgb (0x24, 0xC8, 0x38);
	const FV_Color visor_hi    = fv_rgb (0x88, 0xFF, 0x7A);

	const FV_Color dome_outer  = p->is_red_3do ? fv_rgb (0x88, 0x12, 0x06) : fv_rgb (0x0C, 0x6A, 0x10);
	const FV_Color dome_mid    = p->is_red_3do ? fv_rgb (0xD8, 0x32, 0x0E) : fv_rgb (0x1E, 0xB8, 0x24);
	const FV_Color dome_bright = p->is_red_3do ? fv_rgb (0xFF, 0x78, 0x24) : fv_rgb (0x54, 0xF0, 0x48);
	const FV_Color dome_core   = p->is_red_3do ? fv_rgb (0xFF, 0xD8, 0x90) : fv_rgb (0xD0, 0xFF, 0xB8);
	const FV_Color amber_tab   = fv_rgb (0xD8, 0x8C, 0x20);
	const FV_Color amber_hi    = fv_rgb (0xFF, 0xC8, 0x50);

	/* --------------------------------------------------------------------
	 * 0. ACTIVE ENGINE PLUMES & RCS JETS (drawn behind hull)
	 * -------------------------------------------------------------------- */
	if (p->throttle > 0.05)
	{
		double fl = (p->flicker > 0.1) ? p->flicker : 1.0;
		double main_len = (0.28 + 0.55 * p->throttle) * fl;
		double rail_len = (0.18 + 0.36 * p->throttle) * fl;

		/* Central reactor plasma jet */
		{
			double outer_plume[6] = {
				-0.96, -0.075,
				-0.96 - main_len, 0.0,
				-0.96,  0.075
			};
			double inner_plume[6] = {
				-0.97, -0.036,
				-0.97 - main_len * 0.62, 0.0,
				-0.97,  0.036
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, outer_plume, 3, 1.0,
					p->is_red_3do ? fv_rgba (0xFF, 0x60, 0x18, 220)
					              : fv_rgba (0xFF, 0x88, 0x20, 220));
			fv_fill_local_poly (ops, p, c_ang, s_ang, inner_plume, 3, 1.0,
					fv_rgba (0xFF, 0xF4, 0xD0, 245));
		}

		/* Twin outrigger nacelle drive plumes when Fusion Thrusters are installed */
		if (p->num_thrusters > 0)
		{
			double boost = 0.75 + 0.04 * (double)p->num_thrusters;
			for (side = -1; side <= 1; side += 2)
			{
				double rp_out[6] = {
					-0.82, 0.278,
					-0.82 - rail_len * boost, 0.314,
					-0.82, 0.350
				};
				double rp_in[6] = {
					-0.82, 0.296,
					-0.82 - rail_len * boost * 0.58, 0.314,
					-0.82, 0.332
				};
				fv_fill_local_poly (ops, p, c_ang, s_ang, rp_out, 3, (double)side,
						fv_rgba (0xFF, 0x68, 0x18, 210));
				fv_fill_local_poly (ops, p, c_ang, s_ang, rp_in, 3, (double)side,
						fv_rgba (0xFF, 0xF0, 0xC0, 240));
			}
		}
	}

	if (p->rcs_cmd != 0)
	{
		double sdir = (p->rcs_cmd > 0) ? -1.0 : 1.0;
		double puff_len = 0.14;
		/* Forward & aft turning-jet RCS bursts off outer nacelle rails */
		{
			double p_fwd[6] = {
				0.26, 0.362,
				0.29, 0.362 + puff_len,
				0.32, 0.362
			};
			double p_aft[6] = {
				-0.44, 0.362,
				-0.41, 0.362 + puff_len,
				-0.38, 0.362
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, p_fwd, 3, sdir,
					fv_rgba (0x98, 0xF2, 0xFF, 225));
			fv_fill_local_poly (ops, p, c_ang, s_ang, p_aft, 3, -sdir,
					fv_rgba (0x98, 0xF2, 0xFF, 225));
		}
	}

	/* Forward-facing retro braking jets off the front nacelle caps (short Down tap) */
	if (p->retro_rcs)
	{
		double fl = (p->flicker > 0.1) ? p->flicker : 1.0;
		double rlen = 0.30 * fl;
		for (side = -1; side <= 1; side += 2)
		{
			double j_out[6] = {
				0.475, 0.285,
				0.475 + rlen, 0.314,
				0.475, 0.343
			};
			double j_in[6] = {
				0.478, 0.299,
				0.478 + rlen * 0.58, 0.314,
				0.478, 0.329
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, j_out, 3, (double)side,
					fv_rgba (0x70, 0xE8, 0xFF, 225));
			fv_fill_local_poly (ops, p, c_ang, s_ang, j_in, 3, (double)side,
					fv_rgba (0xEE, 0xFC, 0xFF, 245));
		}
	}

	/* --------------------------------------------------------------------
	 * 1. CENTRAL PRECURSOR SPINE (x = -0.865 .. +0.725, 16 modular collar bays)
	 * -------------------------------------------------------------------- */
	/* Dark recessed core shaft */
	fv_rect (ops, p, c_ang, s_ang, -0.865, -0.025, 0.725, 0.025, 1.0, steel_dark);
	/* Brushed silver metallic shaft */
	fv_rect (ops, p, c_ang, s_ang, -0.860, -0.017, 0.722, 0.017, 1.0, steel_mid);
	/* Central specular highlight strip */
	fv_rect (ops, p, c_ang, s_ang, -0.858, -0.006, 0.720, 0.006, 1.0, steel_spec);

	/* 16 segmented spine collars + glowing cyan-green conduit rings */
	{
		const double x_start = -0.832;
		const double x_end   =  0.692;
		const double step    = (x_end - x_start) / 15.0;

		for (i = 0; i < 16; ++i)
		{
			double bx = x_start + (double)i * step;
			/* Forward 3 collars are deeper royal-blue on the canonical hull */
			int is_fwd_blue = (i >= 13);
			FV_Color col_base = is_fwd_blue ? fv_rgb (0x14, 0x38, 0x9C) : hull_mid;
			FV_Color col_hi   = is_fwd_blue ? fv_rgb (0x24, 0x5E, 0xE0) : hull_hi;

			/* Glowing cyan-mint conduit ring between collars */
			if (i < 15)
			{
				double mx = bx + step * 0.5;
				if (i == 0 || i >= 12)
				{
					fv_rect (ops, p, c_ang, s_ang, mx - 0.012, -0.016, mx + 0.012, 0.016, 1.0,
							fv_rgb (0x2C, 0xA8, 0x90));
					fv_rect (ops, p, c_ang, s_ang, mx - 0.007, -0.011, mx + 0.007, 0.011, 1.0,
							fv_rgb (0x80, 0xFF, 0xDC));
				}
				else
				{
					fv_rect (ops, p, c_ang, s_ang, mx - 0.014, -0.014, mx + 0.014, 0.014, 1.0,
							steel_hi);
					fv_rect (ops, p, c_ang, s_ang, mx - 0.008, -0.006, mx + 0.008, 0.006, 1.0,
							fv_rgb (0xB8, 0xD8, 0xC8));
				}
			}

			/* Sculpted rounded collar clamp */
			fv_rect (ops, p, c_ang, s_ang, bx - 0.022, -0.032, bx + 0.022, 0.032, 1.0, hull_dark);
			fv_rect (ops, p, c_ang, s_ang, bx - 0.018, -0.028, bx + 0.018, 0.028, 1.0, col_base);
			fv_rect (ops, p, c_ang, s_ang, bx - 0.014, -0.022, bx + 0.014, 0.008, 1.0, col_hi);
			/* Center locking notch */
			fv_line (ops, p, c_ang, s_ang, bx, -0.030, bx, 0.030, 1.0, sw_thin, hull_outline);

			/* Installed module canister over this spine slot (when not bare hull) */
			if (!p->show_bare_hull && p->modules[i] != FV_MOD_EMPTY)
			{
				uint8_t m = p->modules[i];
				double mw = 0.036;
				double mh = 0.098;
				FV_Color m_body = hull_mid;
				FV_Color m_core = hull_hi;

				if (m == FV_MOD_FUEL)
				{
					m_body = fv_rgb (0x8A, 0x1A, 0x1A);
					m_core = fv_rgb (0xE8, 0x38, 0x2C);
					mh = 0.112;
				}
				else if (m == FV_MOD_CREW)
				{
					m_body = fv_rgb (0x16, 0x52, 0x7A);
					m_core = fv_rgb (0x28, 0xCC, 0x48);
					mh = 0.106;
				}
				else if (m == FV_MOD_STORAGE)
				{
					m_body = fv_rgb (0x14, 0x5E, 0x84);
					m_core = fv_rgb (0xD8, 0x8A, 0x18);
					mh = 0.108;
				}
				else if (m == FV_MOD_WEAPON)
				{
					m_body = fv_rgb (0x4C, 0x24, 0x78);
					m_core = fv_rgb (0xB8, 0x60, 0xFF);
					mh = 0.104;
				}
				else if (m == FV_MOD_DYNAMO)
				{
					m_body = fv_rgb (0x1C, 0x60, 0x80);
					m_core = fv_rgb (0x44, 0xEE, 0xFF);
					mh = 0.100;
				}

				/* Outer armored housing */
				fv_rect (ops, p, c_ang, s_ang, bx - mw, -mh, bx + mw, mh, 1.0, hull_dark);
				fv_rect (ops, p, c_ang, s_ang, bx - mw + 0.005, -mh + 0.008,
						bx + mw - 0.005, mh - 0.008, 1.0, m_body);
				/* Inner module accent core */
				if (m == FV_MOD_CREW)
				{
					fv_circle (ops, p, c_ang, s_ang, bx, 0.0, 1.0, 0.026, m_core);
					fv_circle (ops, p, c_ang, s_ang, bx + 0.004, -0.004, 1.0, 0.011,
							fv_rgb (0x98, 0xFF, 0x98));
				}
				else
				{
					fv_rect (ops, p, c_ang, s_ang, bx - mw * 0.56, -mh * 0.58,
							bx + mw * 0.56, mh * 0.58, 1.0, m_core);
				}
				/* End-cap highlight bar */
				fv_rect (ops, p, c_ang, s_ang, bx - mw * 0.45, -mh,
						bx + mw * 0.45, -mh + 0.010, 1.0, hull_spec);
				fv_rect (ops, p, c_ang, s_ang, bx - mw * 0.45, mh - 0.010,
						bx + mw * 0.45, mh, 1.0, hull_spec);
			}
		}
	}

	/* --------------------------------------------------------------------
	 * 2. TWO LONG PARALLEL OUTRIGGER NACELLE RAILS (y = +/- [0.266..0.366])
	 * -------------------------------------------------------------------- */
	for (side = -1; side <= 1; side += 2)
	{
		double yf = (double)side;

		/* Outer Precursor teal nacelle body (blunt chamfered rear tip + square-chamfered front cap) */
		const double rail_outer[20] = {
			-0.842, 0.300,
			-0.842, 0.328,
			-0.790, 0.358,
			-0.742, 0.366,
			 0.432, 0.366,
			 0.484, 0.344,
			 0.484, 0.286,
			 0.432, 0.266,
			-0.755, 0.266,
			-0.808, 0.278
		};
		/* Bright upper teal bevel strip along outer flank */
		const double rail_hi[14] = {
			-0.836, 0.304,
			-0.836, 0.326,
			-0.786, 0.352,
			-0.740, 0.361,
			 0.430, 0.361,
			 0.478, 0.340,
			 0.430, 0.333
		};
		/* Balanced mid-bright teal bevel along inner flank (matches outfit-000.png) */
		const double rail_inner[12] = {
			-0.750, 0.270,
			 0.430, 0.270,
			 0.478, 0.288,
			 0.430, 0.298,
			-0.750, 0.298,
			-0.800, 0.282
		};

		fv_fill_local_poly (ops, p, c_ang, s_ang, rail_outer, 10, yf, hull_mid);
		fv_fill_local_poly (ops, p, c_ang, s_ang, rail_hi, 7, yf, hull_hi);
		fv_fill_local_poly (ops, p, c_ang, s_ang, rail_inner, 6, yf, hull_mid);

		/* 11 segmented drive-bay notches along outer & inner rail walls */
		{
			double bx0 = -0.715;
			double bstep = (0.360 - bx0) / 10.0;
			int b;
			for (b = 0; b < 11; ++b)
			{
				double rx = bx0 + (double)b * bstep;
				/* Dark recess between drive bay brackets */
				fv_rect (ops, p, c_ang, s_ang, rx - 0.015, 0.344, rx + 0.015, 0.366, yf,
						hull_outline);
				fv_rect (ops, p, c_ang, s_ang, rx - 0.015, 0.266, rx + 0.015, 0.284, yf,
						hull_outline);
				/* Bright specular ridge on bracket teeth (outer + inner) */
				if (b < 10)
				{
					fv_rect (ops, p, c_ang, s_ang, rx + 0.018, 0.354, rx + bstep - 0.018, 0.363, yf,
							hull_spec);
					fv_rect (ops, p, c_ang, s_ang, rx + 0.018, 0.270, rx + bstep - 0.018, 0.279, yf,
							hull_hi);
				}

				/* Installed Fusion Thruster cap along outer rail edge */
				if (!p->show_bare_hull && b < p->num_thrusters)
				{
					fv_rect (ops, p, c_ang, s_ang, rx - 0.023, 0.356, rx + 0.023, 0.386, yf,
							fv_rgb (0xB8, 0x18, 0x18));
					fv_rect (ops, p, c_ang, s_ang, rx - 0.015, 0.364, rx + 0.015, 0.382, yf,
							fv_rgb (0xFF, 0x4E, 0x38));
				}
			}
		}

		/* Long gunmetal-grey structural channel spine down the center of the rail */
		{
			const double ch_outer[12] = {
				-0.780, 0.312,
				-0.735, 0.338,
				 0.415, 0.338,
				 0.440, 0.326,
				 0.415, 0.294,
				-0.755, 0.294
			};
			const double ch_inner[8] = {
				-0.730, 0.303,
				 0.410, 0.303,
				 0.410, 0.328,
				-0.730, 0.328
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, ch_outer, 6, yf, steel_dark);
			fv_fill_local_poly (ops, p, c_ang, s_ang, ch_inner, 4, yf, steel_mid);
			fv_line (ops, p, c_ang, s_ang, -0.745, 0.333, 0.412, 0.333, yf, sw_thin, steel_hi);
			fv_line (ops, p, c_ang, s_ang, -0.745, 0.298, 0.412, 0.298, yf, sw_thin, steel_dark);
		}

		/* Heavy steel cross-clamps where the aft & forward struts anchor */
		fv_rect (ops, p, c_ang, s_ang, -0.568, 0.262, -0.542, 0.369, yf, steel_dark);
		fv_rect (ops, p, c_ang, s_ang, -0.562, 0.264, -0.548, 0.367, yf, steel_hi);
		{
			/* Angled forward strut collar matching outfit-000.png */
			const double fclamp[8] = {
				0.382, 0.263,
				0.408, 0.263,
				0.428, 0.368,
				0.402, 0.368
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, fclamp, 4, yf, steel_dark);
			fv_line (ops, p, c_ang, s_ang, 0.395, 0.265, 0.415, 0.366, yf, sw_med, steel_hi);
		}

		/* 8 circular Turning-Jet sockets evenly spaced along the grey channel */
		{
			double jx0 = -0.408;
			double jstep = (0.312 - jx0) / 7.0;
			int j;
			for (j = 0; j < 8; ++j)
			{
				double jx = jx0 + (double)j * jstep;
				double jy = 0.315;
				fv_circle (ops, p, c_ang, s_ang, jx, jy, yf, 0.020, steel_dark);
				fv_circle (ops, p, c_ang, s_ang, jx, jy, yf, 0.015, steel_hi);
				if (!p->show_bare_hull && j < p->num_jets)
				{
					fv_circle (ops, p, c_ang, s_ang, jx, jy, yf, 0.013, visor_mid);
					fv_circle (ops, p, c_ang, s_ang, jx + 0.002, jy - 0.002, yf, 0.006, visor_hi);
				}
				else
				{
					fv_circle (ops, p, c_ang, s_ang, jx, jy, yf, 0.011, fv_rgb (0x24, 0x28, 0x2E));
					fv_line (ops, p, c_ang, s_ang, jx - 0.008, jy - 0.008,
							jx + 0.008, jy + 0.008, yf, sw_thin, steel_hi);
					fv_line (ops, p, c_ang, s_ang, jx - 0.008, jy + 0.008,
							jx + 0.008, jy - 0.008, yf, sw_thin, steel_hi);
				}
			}
		}

		fv_stroke_local_poly (ops, p, c_ang, s_ang, rail_outer, 10, yf, 1, sw_thin, hull_outline);
	}

	/* --------------------------------------------------------------------
	 * 3. FOUR ICONIC SWEPT DIAGONAL SUPPORT STRUTS (2 Aft + 2 Forward)
	 * -------------------------------------------------------------------- */
	for (side = -1; side <= 1; side += 2)
	{
		double yf = (double)side;

		/* Aft diagonal strut: from aft collar (-0.868, 0.145) to rail clamp (-0.505, 0.316) */
		{
			const double s_aft[8] = {
				-0.870, 0.132,
				-0.500, 0.308,
				-0.518, 0.324,
				-0.870, 0.156
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, s_aft, 4, yf, steel_dark);
			fv_line (ops, p, c_ang, s_ang, -0.868, 0.141, -0.508, 0.314, yf, sw_med, steel_hi);
			fv_line (ops, p, c_ang, s_ang, -0.868, 0.148, -0.512, 0.320, yf, sw_thin, steel_spec);
		}

		/* Forward diagonal strut: from rail clamp (+0.398, 0.315) -> elbow (+0.730, 0.180) -> tucked under nose (+0.795, 0.135) */
		{
			const double s_fwd[12] = {
				0.394, 0.307,
				0.726, 0.172,
				0.792, 0.128,
				0.802, 0.144,
				0.738, 0.188,
				0.404, 0.325
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, s_fwd, 6, yf, steel_dark);
			fv_line (ops, p, c_ang, s_ang, 0.398, 0.315, 0.732, 0.180, yf, sw_med, steel_hi);
			fv_line (ops, p, c_ang, s_ang, 0.732, 0.180, 0.796, 0.136, yf, sw_med, steel_hi);
			fv_line (ops, p, c_ang, s_ang, 0.402, 0.321, 0.736, 0.186, yf, sw_thin, hull_spec);
		}
	}

	/* --------------------------------------------------------------------
	 * 4. AFT GLOWING REACTOR DOME & ARMORED FLANGE COLLAR (x = -1.000..-0.858)
	 * -------------------------------------------------------------------- */
	/* Smooth layered glowing reactor hemisphere */
	fv_fill_aft_dome_shell (ops, p, c_ang, s_ang, -0.892, 0.108, 0.152, dome_outer);
	fv_fill_aft_dome_shell (ops, p, c_ang, s_ang, -0.898, 0.100, 0.134, dome_mid);
	fv_fill_aft_dome_shell (ops, p, c_ang, s_ang, -0.905, 0.088, 0.094, dome_bright);
	fv_fill_aft_dome_shell (ops, p, c_ang, s_ang, -0.935, 0.060, 0.036, dome_core);

	/* Subtle emerald facet ribs radiating from the apex */
	for (i = -2; i <= 2; ++i)
	{
		double ay = (double)i * 0.052;
		fv_line (ops, p, c_ang, s_ang, -0.992, 0.0, -0.916, ay, 1.0, sw_thin, dome_outer);
	}
	/* Sleek central specular needle glint at apex */
	fv_line (ops, p, c_ang, s_ang, -0.998, 0.0, -0.942, 0.0, 1.0, sw_thin, fv_rgb (0xF0, 0xFF, 0xE8));

	/* Smooth curved armored metallic shroud hugging the dome rim */
	{
		const double shroud[22] = {
			-0.904, -0.154,
			-0.880, -0.158,
			-0.878,  0.158,
			-0.904,  0.154,
			-0.922,  0.132,
			-0.934,  0.092,
			-0.940,  0.044,
			-0.940, -0.044,
			-0.934, -0.092,
			-0.922, -0.132,
			-0.904, -0.154
		};
		const double shroud_hi[18] = {
			-0.898, -0.136,
			-0.884, -0.140,
			-0.884,  0.140,
			-0.898,  0.136,
			-0.916,  0.110,
			-0.926,  0.058,
			-0.926, -0.058,
			-0.916, -0.110,
			-0.898, -0.136
		};
		fv_fill_local_poly (ops, p, c_ang, s_ang, shroud, 10, 1.0, steel_mid);
		fv_fill_local_poly (ops, p, c_ang, s_ang, shroud_hi, 8, 1.0, steel_hi);
		fv_stroke_local_poly (ops, p, c_ang, s_ang, shroud, 10, 1.0, 1, sw_thin, steel_dark);

		/* Center white-steel clamp boss on collar */
		fv_rect (ops, p, c_ang, s_ang, -0.924, -0.020, -0.888, 0.020, 1.0, steel_spec);
		/* Twin signature amber indicator tabs on the shroud */
		for (side = -1; side <= 1; side += 2)
		{
			double yf = (double)side;
			const double tab[8] = {
				-0.922, 0.068,
				-0.892, 0.072,
				-0.892, 0.098,
				-0.916, 0.094
			};
			fv_fill_local_poly (ops, p, c_ang, s_ang, tab, 4, yf, amber_tab);
			fv_rect (ops, p, c_ang, s_ang, -0.914, 0.077, -0.897, 0.090, yf, amber_hi);
		}
	}

	/* Vertical aft bulkhead flange plate with rounded pill end-caps */
	fv_rect (ops, p, c_ang, s_ang, -0.882, -0.170, -0.858, 0.170, 1.0, steel_dark);
	fv_circle (ops, p, c_ang, s_ang, -0.870, -0.170, 1.0, 0.012, steel_dark);
	fv_circle (ops, p, c_ang, s_ang, -0.870,  0.170, 1.0, 0.012, steel_dark);
	fv_rect (ops, p, c_ang, s_ang, -0.878, -0.168, -0.862, 0.168, 1.0, steel_mid);
	fv_rect (ops, p, c_ang, s_ang, -0.875, -0.158, -0.868, 0.158, 1.0, steel_spec);

	/* --------------------------------------------------------------------
	 * 5. SCULPTED FORWARD COMMAND NOSECONE / BRIDGE POD (x = +0.715..+1.000)
	 * -------------------------------------------------------------------- */
	{
		/* Authentic plump ovoid Precursor command nosecone with rounded rear shoulders */
		const double nose_outer[42] = {
			0.716, -0.105,
			0.722, -0.145,
			0.738, -0.164,
			0.768, -0.168,
			0.808, -0.162,
			0.856, -0.144,
			0.906, -0.118,
			0.948, -0.086,
			0.978, -0.052,
			0.996, -0.020,
			1.000,  0.000,
			0.996,  0.020,
			0.978,  0.052,
			0.948,  0.086,
			0.906,  0.118,
			0.856,  0.144,
			0.808,  0.162,
			0.768,  0.168,
			0.738,  0.164,
			0.722,  0.145,
			0.716,  0.105
		};
		/* Mid-tone sculpted nose fairing */
		const double nose_mid[30] = {
			0.722, -0.098,
			0.732, -0.136,
			0.768, -0.148,
			0.822, -0.138,
			0.880, -0.114,
			0.934, -0.082,
			0.974, -0.044,
			0.994,  0.000,
			0.974,  0.044,
			0.934,  0.082,
			0.880,  0.114,
			0.822,  0.138,
			0.768,  0.148,
			0.732,  0.136,
			0.722,  0.098
		};
		/* Bright cyan forward nose crown highlight */
		const double nose_crown[22] = {
			0.868, -0.084,
			0.916, -0.068,
			0.958, -0.042,
			0.986, -0.014,
			0.992,  0.000,
			0.986,  0.014,
			0.958,  0.042,
			0.916,  0.068,
			0.868,  0.084,
			0.910,  0.040,
			0.910, -0.040
		};
		/* Signature glowing emerald-green wrap-around cockpit visor arc */
		const double visor_bezel[22] = {
			0.758, -0.098,
			0.825, -0.090,
			0.882, -0.064,
			0.916, -0.028,
			0.926,  0.000,
			0.916,  0.028,
			0.882,  0.064,
			0.825,  0.090,
			0.758,  0.098,
			0.782,  0.060,
			0.782, -0.060
		};
		const double visor_glow[20] = {
			0.774, -0.086,
			0.830, -0.076,
			0.880, -0.052,
			0.908, -0.022,
			0.916,  0.000,
			0.908,  0.022,
			0.880,  0.052,
			0.830,  0.076,
			0.774,  0.086,
			0.858,  0.000
		};
		const double visor_spec[16] = {
			0.820, -0.068,
			0.872, -0.046,
			0.902, -0.018,
			0.910,  0.000,
			0.902,  0.018,
			0.872,  0.046,
			0.820,  0.068,
			0.876,  0.000
		};
		/* Inner teal bridge carapace nestled inside the visor arc */
		const double inner_cap[18] = {
			0.718, -0.088,
			0.770, -0.072,
			0.834, -0.052,
			0.876, -0.024,
			0.888,  0.000,
			0.876,  0.024,
			0.834,  0.052,
			0.770,  0.072,
			0.718,  0.088
		};
		const double inner_cap_hi[14] = {
			0.735, -0.062,
			0.798, -0.046,
			0.856, -0.020,
			0.876,  0.000,
			0.856,  0.020,
			0.798,  0.046,
			0.735,  0.062
		};

		fv_fill_local_poly (ops, p, c_ang, s_ang, nose_outer, 21, 1.0, hull_dark);
		fv_fill_local_poly (ops, p, c_ang, s_ang, nose_mid, 15, 1.0, hull_mid);
		fv_fill_local_poly (ops, p, c_ang, s_ang, nose_crown, 11, 1.0, hull_hi);

		/* Recessed glowing green wrap-around visor */
		fv_fill_local_poly (ops, p, c_ang, s_ang, visor_bezel, 11, 1.0, visor_dark);
		fv_fill_local_poly (ops, p, c_ang, s_ang, visor_glow, 10, 1.0, visor_mid);
		fv_fill_local_poly (ops, p, c_ang, s_ang, visor_spec, 8, 1.0, visor_hi);

		/* Inner armored command dome nested inside the visor */
		fv_fill_local_poly (ops, p, c_ang, s_ang, inner_cap, 9, 1.0, hull_dark);
		fv_fill_local_poly (ops, p, c_ang, s_ang, inner_cap_hi, 7, 1.0, hull_hi);

		/* Recessed circular Precursor command hatch & horizontal spine rib */
		fv_circle (ops, p, c_ang, s_ang, 0.770, 0.0, 1.0, 0.052, hull_outline);
		fv_circle (ops, p, c_ang, s_ang, 0.770, 0.0, 1.0, 0.043, hull_mid);
		fv_circle (ops, p, c_ang, s_ang, 0.770, 0.0, 1.0, 0.030, hull_dark);
		fv_circle (ops, p, c_ang, s_ang, 0.770, 0.0, 1.0, 0.022, hull_hi);
		fv_rect (ops, p, c_ang, s_ang, 0.718, -0.012, 0.834, 0.012, 1.0, hull_dark);
		fv_rect (ops, p, c_ang, s_ang, 0.722, -0.007, 0.830, 0.007, 1.0, hull_spec);

		/* Subtle twin cheek louver vents on rear nose shoulders */
		for (side = -1; side <= 1; side += 2)
		{
			double yf = (double)side;
			fv_line (ops, p, c_ang, s_ang, 0.742, 0.118, 0.748, 0.136, yf, sw_thin, hull_outline);
			fv_line (ops, p, c_ang, s_ang, 0.754, 0.118, 0.760, 0.136, yf, sw_thin, hull_outline);
			fv_line (ops, p, c_ang, s_ang, 0.766, 0.118, 0.772, 0.135, yf, sw_thin, hull_outline);
		}

		/* Crisp nosecone outline */
		fv_stroke_local_poly (ops, p, c_ang, s_ang, nose_outer, 21, 1.0, 1, sw_thin, hull_outline);
	}
}

#endif /* UQM_PLANETS_FLAGSHIP_VECTOR_H_ */
