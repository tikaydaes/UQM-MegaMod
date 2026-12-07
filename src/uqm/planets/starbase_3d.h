#ifndef UQM_PLANETS_STARBASE_3D_H_
#define UQM_PLANETS_STARBASE_3D_H_

#include "flagship_vector.h"
#include <math.h>
#include <stdint.h>

/* ============================================================================
 * Authentic 3D Solid-Shaded Earth Starbase Renderer (Star Control II / UQM)
 *
 * Procedurally constructs the iconic multi-tiered Earth Starbase architecture
 * (modeled directly from content/base/ui/starbase-000.png & starbase-001.png):
 *   - Translucent apex command dome with glowing royal-blue core
 *   - Wide beveled steel upper saucer with cyan rim windows & red deck pods
 *   - Upper neck column with red docking band
 *   - Central geodesic habitat dome with glowing cyan portholes & equatorial ring
 *   - 4 twin horizontal docking/sensor booms tipped with red beacon spheres
 *   - Fluted silver-grey engineering core cylinder
 *   - Lower spine with triple red warning stripes
 *   - Red-rimmed lower sensor disc, dark under-dome, and comms antenna spire
 *
 * Supports real-time 3D perspective projection, world-space orbit viewing,
 * backface culling, Painter's depth sorting, live 3D Sun Lambertian + specular
 * shading, emissive glow windows/beacons, and a scorched/breached Destroyed
 * Starbase variant.
 * ============================================================================ */

typedef struct
{
	double cx, cy;          /* Center in screen/canvas pixels */
	double radius_px;       /* Visual half-width (upper saucer outer radius) in px */
	double spin;            /* Axial station spin angle (radians) */
	double view_yaw;        /* Camera orbit azimuth around station (radians) */
	double view_pitch;      /* Camera elevation pitch (>0 looks down from above, rad) */
	double cam_roll;        /* Camera roll angle (radians) */
	double sun_lx, sun_ly, sun_lz; /* Unit 3D sun vector in screen space (+X right, +Y down, +Z toward cam) */
	double sun_intensity;   /* 0.0 = total planetary eclipse umbra, 1.0 = full direct sunlight */
	int destroyed;          /* 0 = intact Earth Starbase, 1 = destroyed/breached hull */
	int strobe_on;          /* 1 = pulsing navigation strobes lit */
} SB3D_Params;

typedef struct
{
	double x, y, z;
} SB3D_Vec3;

typedef struct
{
	int kind; /* 0 = poly, 1 = line, 2 = dot */
	int npts;
	FV_Pt pts[4];
	double radius; /* for dots / line width */
	double depth;  /* view-space Z (+Z toward camera; sort ascending) */
	FV_Color col;
} SB3D_Item;

#define SB3D_SEGS 16
#define SB3D_MAX_ITEMS 560

static inline uint8_t
sb3d_clamp_u8 (double v)
{
	if (v < 0.0) return 0;
	if (v > 255.0) return 255;
	return (uint8_t)(v + 0.5);
}

static inline SB3D_Vec3
sb3d_xform_vec (SB3D_Vec3 v,
		double c_spin, double s_spin,
		double c_tilt, double s_tilt,
		double c_yaw, double s_yaw,
		double c_pitch, double s_pitch,
		double c_roll, double s_roll)
{
	/* 1. Axial spin around station's local Y (up) axis */
	double x1 = v.x * c_spin - v.z * s_spin;
	double y1 = v.y;
	double z1 = v.x * s_spin + v.z * c_spin;

	/* 2. Iconic world-space axial tilt in X-Y plane */
	double x2 = x1 * c_tilt - y1 * s_tilt;
	double y2 = x1 * s_tilt + y1 * c_tilt;
	double z2 = z1;

	/* 3. Camera orbit azimuth (yaw) around world Y axis */
	double x3 = x2 * c_yaw - z2 * s_yaw;
	double y3 = y2;
	double z3 = x2 * s_yaw + z2 * c_yaw;

	/* 4. Camera pitch (positive pitch looks down from above, tipping +Y toward +Z) */
	double x4 = x3;
	double y4 = y3 * c_pitch - z3 * s_pitch;
	double z4 = y3 * s_pitch + z3 * c_pitch;

	/* 5. Convert to screen-space 3D (+X right, +Y down, +Z toward camera) + camera roll */
	double sx = x4;
	double sy = -y4;
	SB3D_Vec3 out;
	out.x = sx * c_roll - sy * s_roll;
	out.y = sx * s_roll + sy * c_roll;
	out.z = z4;
	return out;
}

static inline FV_Pt
sb3d_project (SB3D_Vec3 v, double cx, double cy, double r_px)
{
	const double fov_d = 6.2;
	double denom = fov_d - v.z;
	double sc;
	FV_Pt p;
	if (denom < 1.2)
		denom = 1.2;
	sc = (fov_d / denom) * r_px;
	p.x = cx + v.x * sc;
	p.y = cy + v.y * sc;
	return p;
}

static inline FV_Color
sb3d_shade (FV_Color base, SB3D_Vec3 n,
		double sun_lx, double sun_ly, double sun_lz,
		double sun_intensity, int emissive, double spec_strength)
{
	if (emissive)
		return base;

	{
		double ndotl = n.x * sun_lx + n.y * sun_ly + n.z * sun_lz;
		double diffuse = ((ndotl > 0.0) ? ndotl : 0.0) * sun_intensity;
		double ecl = 1.0 - sun_intensity;
		/* Subtle cool ambient on night side, deepening slightly in planetary eclipse umbra */
		double amb = 0.24 - 0.07 * ecl;
		double lit = amb + (1.0 - amb) * diffuse;
		double spec = 0.0;
		FV_Color out;

		if (diffuse > 0.0 && spec_strength > 0.0)
		{
			/* Half-vector between sun L and camera view V = (0, 0, +1) */
			double hx = sun_lx;
			double hy = sun_ly;
			double hz = sun_lz + 1.0;
			double hm = sqrt (hx * hx + hy * hy + hz * hz);
			if (hm > 1e-6)
			{
				double ndoth = (n.x * hx + n.y * hy + n.z * hz) / hm;
				if (ndoth > 0.0)
				{
					double s2 = ndoth * ndoth;
					double s4 = s2 * s2;
					double s8 = s4 * s4;
					spec = spec_strength * sun_intensity * s8 * s4;
				}
			}
		}

		out.r = sb3d_clamp_u8 ((double)base.r * (lit + 0.03 * ecl) + 225.0 * spec);
		out.g = sb3d_clamp_u8 ((double)base.g * lit + 235.0 * spec);
		out.b = sb3d_clamp_u8 ((double)base.b * (lit + 0.04 * (1.0 - diffuse) * sun_intensity) + 255.0 * spec);
		out.a = base.a;
		return out;
	}
}

static void
Starbase3D_Draw (const FV_Ops *ops, const SB3D_Params *p)
{
	typedef struct
	{
		double y0, r0;
		double y1, r1;
		FV_Color col_a;
		FV_Color col_b;
		int emissive;
		double spec;
		int breach_mask; /* bitmask of missing facets when destroyed */
	} SB3D_Band;

	/* Exact vertical lathe sections of the Earth Starbase from apex (+0.85) to bottom (-0.94) */
	static const SB3D_Band intact_bands[] = {
		/* 0: Glowing royal-blue apex command core (peeking through observation cupola) */
		{  0.850, 0.001,  0.795, 0.140, { 0x2A, 0x70, 0xFF, 0xFF }, { 0x1E, 0x5C, 0xEE, 0xFF }, 1, 0.00, 0x0000 },
		{  0.795, 0.140,  0.725, 0.195, { 0x1E, 0x52, 0xD8, 0xFF }, { 0x26, 0x62, 0xF0, 0xFF }, 1, 0.00, 0x0000 },
		/* 2: Upper saucer crown deck (sculpted gunmetal steel with subtle radial hull plates) */
		{  0.725, 0.195,  0.665, 0.575, { 0x4E, 0x5A, 0x66, 0xFF }, { 0x44, 0x4F, 0x5B, 0xFF }, 0, 0.30, 0x0060 },
		{  0.665, 0.575,  0.592, 0.948, { 0x58, 0x65, 0x72, 0xFF }, { 0x4C, 0x58, 0x65, 0xFF }, 0, 0.34, 0x0318 },
		/* 4: Upper saucer beveled bright metallic double-rim + recessed dark groove */
		{  0.592, 0.948,  0.562, 1.025, { 0xA4, 0xB4, 0xC2, 0xFF }, { 0x92, 0xA2, 0xB2, 0xFF }, 0, 0.45, 0x0318 },
		{  0.562, 1.025,  0.534, 0.992, { 0x2A, 0x36, 0x44, 0xFF }, { 0x24, 0x30, 0x3E, 0xFF }, 0, 0.15, 0x0318 },
		{  0.534, 0.992,  0.498, 0.935, { 0x8C, 0x9C, 0xAC, 0xFF }, { 0x7E, 0x8E, 0x9E, 0xFF }, 0, 0.38, 0x0318 },
		/* 7: Concave lower saucer underbelly funnel */
		{  0.498, 0.935,  0.425, 0.465, { 0x66, 0x74, 0x84, 0xFF }, { 0x5A, 0x68, 0x76, 0xFF }, 0, 0.24, 0x0110 },
		{  0.425, 0.465,  0.340, 0.145, { 0x72, 0x80, 0x8E, 0xFF }, { 0x66, 0x74, 0x82, 0xFF }, 0, 0.24, 0x0000 },
		/* 9: Upper neck column with signature red docking band */
		{  0.340, 0.118,  0.265, 0.118, { 0x8C, 0x9C, 0xAC, 0xFF }, { 0x7E, 0x8E, 0x9E, 0xFF }, 0, 0.32, 0x0000 },
		{  0.265, 0.122,  0.228, 0.122, { 0xEC, 0x2E, 0x24, 0xFF }, { 0xD6, 0x26, 0x1E, 0xFF }, 0, 0.18, 0x0000 },
		{  0.228, 0.118,  0.172, 0.118, { 0x8C, 0x9C, 0xAC, 0xFF }, { 0x7E, 0x8E, 0x9E, 0xFF }, 0, 0.32, 0x0000 },
		/* 12: Central habitat geodesic dome */
		{  0.172, 0.130,  0.135, 0.310, { 0x52, 0x60, 0x6E, 0xFF }, { 0x46, 0x54, 0x62, 0xFF }, 0, 0.28, 0x0040 },
		{  0.135, 0.310,  0.055, 0.435, { 0x58, 0x66, 0x74, 0xFF }, { 0x4C, 0x5A, 0x68, 0xFF }, 0, 0.28, 0x00C0 },
		{  0.055, 0.435, -0.022, 0.485, { 0x62, 0x70, 0x80, 0xFF }, { 0x54, 0x62, 0x72, 0xFF }, 0, 0.30, 0x00C0 },
		/* 15: Iconic glowing cyan equatorial strip */
		{ -0.022, 0.502, -0.068, 0.502, { 0x38, 0xFF, 0xFF, 0xFF }, { 0x24, 0xEC, 0xF6, 0xFF }, 1, 0.00, 0x00C0 },
		/* 16: Lower habitat docking collar */
		{ -0.068, 0.490, -0.135, 0.410, { 0x70, 0x7F, 0x8E, 0xFF }, { 0x62, 0x70, 0x7F, 0xFF }, 0, 0.30, 0x0040 },
		{ -0.135, 0.410, -0.172, 0.245, { 0x5E, 0x6C, 0x7A, 0xFF }, { 0x52, 0x60, 0x6E, 0xFF }, 0, 0.22, 0x0000 },
		/* 18: Fluted silver-grey engineering core cylinder */
		{ -0.172, 0.238, -0.425, 0.198, { 0xA2, 0xB4, 0xC0, 0xFF }, { 0x72, 0x84, 0x92, 0xFF }, 0, 0.38, 0x0000 },
		/* 19: Lower spine column with triple red warning stripes */
		{ -0.425, 0.098, -0.485, 0.098, { 0x8A, 0x9A, 0xAA, 0xFF }, { 0x7C, 0x8C, 0x9C, 0xFF }, 0, 0.30, 0x0000 },
		{ -0.485, 0.102, -0.515, 0.102, { 0xEC, 0x2E, 0x24, 0xFF }, { 0xD6, 0x24, 0x1E, 0xFF }, 0, 0.15, 0x0000 },
		{ -0.515, 0.098, -0.558, 0.098, { 0x8A, 0x9A, 0xAA, 0xFF }, { 0x7C, 0x8C, 0x9C, 0xFF }, 0, 0.30, 0x0000 },
		{ -0.558, 0.102, -0.588, 0.102, { 0xEC, 0x2E, 0x24, 0xFF }, { 0xD6, 0x24, 0x1E, 0xFF }, 0, 0.15, 0x0000 },
		{ -0.588, 0.098, -0.635, 0.098, { 0x8A, 0x9A, 0xAA, 0xFF }, { 0x7C, 0x8C, 0x9C, 0xFF }, 0, 0.30, 0x0000 },
		{ -0.635, 0.102, -0.665, 0.102, { 0xEC, 0x2E, 0x24, 0xFF }, { 0xD6, 0x24, 0x1E, 0xFF }, 0, 0.15, 0x0000 },
		{ -0.665, 0.098, -0.705, 0.098, { 0x8A, 0x9A, 0xAA, 0xFF }, { 0x7C, 0x8C, 0x9C, 0xFF }, 0, 0.30, 0x0000 },
		/* 26: Lower red-rimmed sensor disc + dark lower hemisphere */
		{ -0.705, 0.102, -0.752, 0.365, { 0x88, 0x98, 0xA8, 0xFF }, { 0x78, 0x88, 0x98, 0xFF }, 0, 0.32, 0x0000 },
		{ -0.752, 0.375, -0.788, 0.345, { 0xDE, 0x3E, 0x34, 0xFF }, { 0xC6, 0x32, 0x2A, 0xFF }, 0, 0.22, 0x0000 },
		{ -0.788, 0.275, -0.875, 0.205, { 0x30, 0x3C, 0x52, 0xFF }, { 0x28, 0x34, 0x48, 0xFF }, 0, 0.18, 0x0000 },
		{ -0.875, 0.205, -0.945, 0.001, { 0x26, 0x30, 0x44, 0xFF }, { 0x20, 0x2A, 0x3C, 0xFF }, 0, 0.16, 0x0000 }
	};
	const int num_bands = (int)(sizeof (intact_bands) / sizeof (intact_bands[0]));

	SB3D_Item items[SB3D_MAX_ITEMS];
	int n_items = 0;
	double tilt = p->destroyed ? -0.54 : -0.22;
	double c_spin = cos (p->spin), s_spin = sin (p->spin);
	double c_tilt = cos (tilt), s_tilt = sin (tilt);
	double c_yaw = cos (-p->view_yaw), s_yaw = sin (-p->view_yaw);
	double c_pitch = cos (p->view_pitch), s_pitch = sin (p->view_pitch);
	double c_roll = cos (p->cam_roll), s_roll = sin (p->cam_roll);
	double sun_lx = p->sun_lx, sun_ly = p->sun_ly, sun_lz = p->sun_lz;
	double sun_int = p->sun_intensity;
	double lmag = sqrt (sun_lx * sun_lx + sun_ly * sun_ly + sun_lz * sun_lz);
	double seg_cos[SB3D_SEGS + 1], seg_sin[SB3D_SEGS + 1];
	int bi, k, i, j;

	if (!ops || !p || p->radius_px < 1.0)
		return;

	if (sun_int < 0.0) sun_int = 0.0;
	if (sun_int > 1.0) sun_int = 1.0;

	if (lmag > 1e-6)
	{
		sun_lx /= lmag;
		sun_ly /= lmag;
		sun_lz /= lmag;
	}
	else
	{
		sun_lx = 0.6;
		sun_ly = -0.3;
		sun_lz = 0.74;
	}

	/* Tiny distant LOD silhouette when station is very small on screen */
	if (p->radius_px < 7.0)
	{
		double rim_lit = 0.30 + 0.70 * sun_int;
		FV_Color rim = p->destroyed
				? (FV_Color){ sb3d_clamp_u8 (0xA8 * rim_lit), sb3d_clamp_u8 (0x64 * rim_lit), sb3d_clamp_u8 (0x38 * rim_lit), 0xFF }
				: (FV_Color){ sb3d_clamp_u8 (0x88 * rim_lit), sb3d_clamp_u8 (0xB8 * rim_lit), sb3d_clamp_u8 (0xD8 * rim_lit), 0xFF };
		FV_Color core = p->destroyed
				? (FV_Color){ 0xFF, 0x64, 0x24, 0xFF }
				: (FV_Color){ 0x38, 0xFF, 0xFF, 0xFF };
		ops->fill_circle (ops->ctx, p->cx, p->cy, p->radius_px * 0.85, rim);
		ops->fill_circle (ops->ctx, p->cx, p->cy, p->radius_px * 0.35, core);
		return;
	}

	for (k = 0; k <= SB3D_SEGS; ++k)
	{
		double a = (double)k * (2.0 * M_PI / (double)SB3D_SEGS);
		seg_cos[k] = cos (a);
		seg_sin[k] = sin (a);
	}

	/* 1. Build revolved 3D solid hull bands with backface culling & 3D Sun shading */
	for (bi = 0; bi < num_bands; ++bi)
	{
		const SB3D_Band *bd = &intact_bands[bi];
		for (k = 0; k < SB3D_SEGS && n_items < SB3D_MAX_ITEMS; ++k)
		{
			SB3D_Vec3 p0, p1, p2, p3;
			SB3D_Vec3 v0, v1, v2, v3;
			SB3D_Vec3 e1, e2, fn;
			double fn_len;
			FV_Color base_col;
			int is_em = bd->emissive;

			if (p->destroyed && ((bd->breach_mask >> k) & 1))
				continue;

			p0 = (SB3D_Vec3){ bd->r0 * seg_cos[k],     bd->y0, bd->r0 * seg_sin[k]     };
			p1 = (SB3D_Vec3){ bd->r0 * seg_cos[k + 1], bd->y0, bd->r0 * seg_sin[k + 1] };
			p2 = (SB3D_Vec3){ bd->r1 * seg_cos[k + 1], bd->y1, bd->r1 * seg_sin[k + 1] };
			p3 = (SB3D_Vec3){ bd->r1 * seg_cos[k],     bd->y1, bd->r1 * seg_sin[k]     };

			v0 = sb3d_xform_vec (p0, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
			v1 = sb3d_xform_vec (p1, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
			v2 = sb3d_xform_vec (p2, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
			v3 = sb3d_xform_vec (p3, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);

			/* Outward geometric normal in screen 3D space (+Z toward camera) */
			e1 = (SB3D_Vec3){ v2.x - v0.x, v2.y - v0.y, v2.z - v0.z };
			e2 = (SB3D_Vec3){ v1.x - v0.x, v1.y - v0.y, v1.z - v0.z };
			fn = (SB3D_Vec3){
				e1.y * e2.z - e1.z * e2.y,
				e1.z * e2.x - e1.x * e2.z,
				e1.x * e2.y - e1.y * e2.x
			};
			/* Check outward sign against radial midpoint relative to center axis */
			fn_len = sqrt (fn.x * fn.x + fn.y * fn.y + fn.z * fn.z);
			if (fn_len < 1e-8)
				continue;
			fn.x /= fn_len;
			fn.y /= fn_len;
			fn.z /= fn_len;

			/* Backface cull (skip faces pointing away from camera; keep tiny tolerance for silhouettes) */
			if (fn.z < -0.06)
				continue;
			if (fn.z < 0.0)
				fn.z = 0.0;

			base_col = (k & 1) ? bd->col_b : bd->col_a;
			if (p->destroyed)
			{
				if (is_em)
				{
					/* Flickering/dead lights on destroyed station */
					if (bi == 15 && p->strobe_on && (k % 3 == 0))
					{
						base_col = (FV_Color){ 0xFF, 0x68, 0x24, 0xFF };
					}
					else
					{
						base_col = (FV_Color){ 0x38, 0x28, 0x24, 0xFF };
						is_em = 0;
					}
				}
				else
				{
					/* Charred bronze/iron scorched tint */
					base_col.r = sb3d_clamp_u8 ((double)base_col.r * 0.78 + 22.0);
					base_col.g = sb3d_clamp_u8 ((double)base_col.g * 0.56 + 6.0);
					base_col.b = sb3d_clamp_u8 ((double)base_col.b * 0.44);
				}
			}

			{
				SB3D_Item *it = &items[n_items++];
				it->kind = 0;
				it->npts = 4;
				it->pts[0] = sb3d_project (v0, p->cx, p->cy, p->radius_px);
				it->pts[1] = sb3d_project (v1, p->cx, p->cy, p->radius_px);
				it->pts[2] = sb3d_project (v2, p->cx, p->cy, p->radius_px);
				it->pts[3] = sb3d_project (v3, p->cx, p->cy, p->radius_px);
				it->depth = 0.25 * (v0.z + v1.z + v2.z + v3.z);
				it->col = sb3d_shade (base_col, fn, sun_lx, sun_ly, sun_lz,
						sun_int, is_em, bd->spec);
			}
		}
	}

	/* 2. Glowing cyan porthole rows on central habitat dome + red deck beacons on upper saucer */
	if (p->radius_px >= 14.0 && !p->destroyed)
	{
		double port_r = p->radius_px * 0.022;
		if (port_r < 1.0) port_r = 1.0;
		for (k = 0; k < SB3D_SEGS; ++k)
		{
			double a = ((double)k + 0.5) * (2.0 * M_PI / (double)SB3D_SEGS);
			double ca = cos (a), sa = sin (a);
			/* Two rows of glowing cyan habitat windows */
			int row;
			for (row = 0; row < 2 && n_items < SB3D_MAX_ITEMS; ++row)
			{
				double ry = (row == 0) ? 0.095 : 0.025;
				double rr = (row == 0) ? 0.395 : 0.472;
				SB3D_Vec3 wp = { rr * ca, ry, rr * sa };
				SB3D_Vec3 wn = { ca, 0.35, sa };
				SB3D_Vec3 vp = sb3d_xform_vec (wp, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
				SB3D_Vec3 vn = sb3d_xform_vec (wn, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
				if (vn.z > 0.12)
				{
					SB3D_Item *it = &items[n_items++];
					it->kind = 2;
					it->pts[0] = sb3d_project (vp, p->cx, p->cy, p->radius_px);
					it->radius = port_r;
					it->depth = vp.z + 0.03;
					it->col = (FV_Color){ 0x48, 0xFF, 0xFF, 0xFF };
				}
			}

			/* 8 crisp cyan rim viewport lights spaced around the upper saucer bevel groove */
			if ((k & 1) == 0 && n_items < SB3D_MAX_ITEMS)
			{
				SB3D_Vec3 wp = { 1.015 * ca, 0.548, 1.015 * sa };
				SB3D_Vec3 wn = { ca, 0.0, sa };
				SB3D_Vec3 vp = sb3d_xform_vec (wp, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
				SB3D_Vec3 vn = sb3d_xform_vec (wn, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
				if (vn.z > 0.10)
				{
					SB3D_Item *it = &items[n_items++];
					it->kind = 2;
					it->pts[0] = sb3d_project (vp, p->cx, p->cy, p->radius_px);
					it->radius = port_r * 1.15;
					it->depth = vp.z + 0.04;
					it->col = (FV_Color){ 0x44, 0xF4, 0xFF, 0xFF };
				}
			}

			/* 8 red navigation beacon pods on top saucer deck */
			if ((k & 1) == 0 && n_items < SB3D_MAX_ITEMS)
			{
				SB3D_Vec3 wp = { 0.78 * ca, 0.630, 0.78 * sa };
				SB3D_Vec3 wn = { 0.2 * ca, 1.0, 0.2 * sa };
				SB3D_Vec3 vp = sb3d_xform_vec (wp, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
				SB3D_Vec3 vn = sb3d_xform_vec (wn, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
				if (vn.z > 0.05)
				{
					SB3D_Item *it = &items[n_items++];
					it->kind = 2;
					it->pts[0] = sb3d_project (vp, p->cx, p->cy, p->radius_px);
					it->radius = port_r * 1.35;
					it->depth = vp.z + 0.04;
					it->col = p->strobe_on
							? (FV_Color){ 0xFF, 0x30, 0x24, 0xFF }
							: (FV_Color){ 0xA8, 0x1E, 0x18, 0xFF };
				}
			}
		}
	}

	/* 3. 4 Twin Horizontal Docking/Sensor Booms with Red Beacon Tips (signature starbase-001 detail!) */
	{
		double lw = p->radius_px * 0.026;
		double tip_r = p->radius_px * 0.038;
		if (lw < 1.0) lw = 1.0;
		if (lw > 3.5) lw = 3.5;
		if (tip_r < 1.3) tip_r = 1.3;

		for (k = 0; k < 4; ++k)
		{
			double base_a = (double)k * (M_PI * 0.5) + 0.25;
			int sub;
			if (p->destroyed && k == 2)
				continue;
			for (sub = 0; sub < 2; ++sub)
			{
				double a = base_a + ((sub == 0) ? -0.10 : 0.10);
				double ca = cos (a), sa = sin (a);
				double y_b = (sub == 0) ? -0.088 : -0.118;
				double r_tip = (p->destroyed && k == 1 && sub == 1) ? 0.62 : 0.86;
				SB3D_Vec3 b0 = { 0.43 * ca, y_b, 0.43 * sa };
				SB3D_Vec3 b1 = { r_tip * ca, y_b, r_tip * sa };
				SB3D_Vec3 v0 = sb3d_xform_vec (b0, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
				SB3D_Vec3 v1 = sb3d_xform_vec (b1, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);

				if (n_items < SB3D_MAX_ITEMS)
				{
					double bl = 0.28 + 0.72 * sun_int;
					SB3D_Item *it = &items[n_items++];
					it->kind = 1;
					it->pts[0] = sb3d_project (v0, p->cx, p->cy, p->radius_px);
					it->pts[1] = sb3d_project (v1, p->cx, p->cy, p->radius_px);
					it->radius = lw;
					it->depth = 0.5 * (v0.z + v1.z);
					it->col = p->destroyed
							? (FV_Color){ sb3d_clamp_u8 (0x7A * bl), sb3d_clamp_u8 (0x56 * bl), sb3d_clamp_u8 (0x44 * bl), 0xFF }
							: (FV_Color){ sb3d_clamp_u8 (0xA8 * bl), sb3d_clamp_u8 (0xB8 * bl), sb3d_clamp_u8 (0xC6 * bl), 0xFF };
				}
				if (n_items < SB3D_MAX_ITEMS && (!p->destroyed || sub == 0))
				{
					SB3D_Item *it = &items[n_items++];
					it->kind = 2;
					it->pts[0] = sb3d_project (v1, p->cx, p->cy, p->radius_px);
					it->radius = tip_r;
					it->depth = v1.z + 0.02;
					it->col = p->destroyed
							? (FV_Color){ 0xC8, 0x42, 0x1C, 0xFF }
							: (p->strobe_on
								? (FV_Color){ 0xFF, 0x28, 0x20, 0xFF }
								: (FV_Color){ 0xC8, 0x1E, 0x18, 0xFF });
				}
			}
		}
	}

	/* 4. Bottom Communications Antenna Spire + Red Strobe Tip */
	{
		SB3D_Vec3 a0 = { 0.0, -0.93, 0.0 };
		SB3D_Vec3 a1 = { 0.0, -1.16, 0.0 };
		SB3D_Vec3 v0 = sb3d_xform_vec (a0, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
		SB3D_Vec3 v1 = sb3d_xform_vec (a1, c_spin, s_spin, c_tilt, s_tilt, c_yaw, s_yaw, c_pitch, s_pitch, c_roll, s_roll);
		double lw = p->radius_px * 0.02;
		if (lw < 1.0) lw = 1.0;

		if (n_items < SB3D_MAX_ITEMS)
		{
			double al = 0.28 + 0.72 * sun_int;
			SB3D_Item *it = &items[n_items++];
			it->kind = 1;
			it->pts[0] = sb3d_project (v0, p->cx, p->cy, p->radius_px);
			it->pts[1] = sb3d_project (v1, p->cx, p->cy, p->radius_px);
			it->radius = lw;
			it->depth = 0.5 * (v0.z + v1.z);
			it->col = (FV_Color){ sb3d_clamp_u8 (0x7A * al), sb3d_clamp_u8 (0x8A * al), sb3d_clamp_u8 (0x9C * al), 0xFF };
		}
		if (n_items < SB3D_MAX_ITEMS && !p->destroyed)
		{
			SB3D_Item *it = &items[n_items++];
			it->kind = 2;
			it->pts[0] = sb3d_project (v1, p->cx, p->cy, p->radius_px);
			it->radius = (p->radius_px * 0.028 > 1.2) ? (p->radius_px * 0.028) : 1.2;
			it->depth = v1.z + 0.02;
			it->col = p->strobe_on
					? (FV_Color){ 0xFF, 0x24, 0x1C, 0xFF }
					: (FV_Color){ 0x88, 0x14, 0x10, 0xFF };
		}
	}

	/* 5. Painter's Depth Sort (ascending Z: farthest -> nearest) */
	for (i = 1; i < n_items; ++i)
	{
		SB3D_Item key = items[i];
		j = i - 1;
		while (j >= 0 && items[j].depth > key.depth)
		{
			items[j + 1] = items[j];
			--j;
		}
		items[j + 1] = key;
	}

	/* 6. Render sorted 3D polygons, booms, and glowing beacons */
	for (i = 0; i < n_items; ++i)
	{
		const SB3D_Item *it = &items[i];
		if (it->kind == 0)
		{
			ops->fill_poly (ops->ctx, it->pts, it->npts, it->col);
		}
		else if (it->kind == 1)
		{
			ops->stroke_line (ops->ctx,
					it->pts[0].x, it->pts[0].y,
					it->pts[1].x, it->pts[1].y,
					it->radius, it->col);
		}
		else
		{
			ops->fill_circle (ops->ctx, it->pts[0].x, it->pts[0].y, it->radius, it->col);
		}
	}
}

#endif /* UQM_PLANETS_STARBASE_3D_H_ */
