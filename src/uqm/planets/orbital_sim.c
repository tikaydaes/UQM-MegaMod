/*
 *  Precursor Orbital Mechanics Simulation Core for UQM MegaMod
 */

#include "orbital_sim.h"
#include "../clock.h"
#include "../globdata.h"
#include "../sis.h"
#include "../starmap.h"
#include "../colors.h"
#include "../races.h"
#include "options.h"
#include "libs/mathlib.h"
#include "libs/log.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

ORBITAL_SYSTEM OrbitalSys;

/* Simulation constants tuned for expansive 4x solar systems, huge worlds relative
 * to the ship, calm majestic orbits, and true brachistochrone accel/decel burns */
#define SIM_SUBSTEPS            6
#define JUMP_GRAV_THRESHOLD     2.4    /* |a_grav| OU/s^2 below which intra-system Jump is available */
#define LAGRANGE_SNAP_RADIUS    160.0  /* Auto-stationary Lagrange capture radius (OU) */
#define LAGRANGE_SNAP_MAX_SPEED 240.0  /* Max approach speed for auto Lagrange lock (OU/s) */
#define FUEL_BURN_RATE_PER_SEC  3.2    /* Raw SIS fuel units/sec at full burn */
#define SCOOP_BASE_RATE         1.8    /* Raw SIS fuel units/sec baseline passive scoop */
#define SCOOP_SOLAR_BONUS       4.5    /* Extra raw SIS fuel units/sec near star solar wind */
#define EMERGENCY_THRUST_RATIO  0.35   /* Fallback acceleration when FuelOnBoard == 0 */
#define TARGET_SWEEP_BASE_RATE  1.35   /* Base rad/s heading sweep; scales strongly with Turning Jets */
#define RETRO_ALIGN_TOL         0.24   /* rad tolerance before Down fires main thrusters */
#define AUTOPILOT_ALIGN_TOL     0.42   /* rad tolerance before Autopilot fires main thrusters */
#define AUTOPILOT_MAX_CRUISE    5200.0 /* High cruise cap so maxed thrusters hit blistering speeds */
#define ASSIST_IDLE_DELAY       3.0    /* Seconds of no directional keys before orbit assist arms */
#define ASSIST_FLASH_PERIOD     0.50   /* Seconds per highlight flash cycle (0.25s ON / 0.25s OFF) */
#define ASSIST_FLASH_DURATION   1.50   /* 3 full flashes before micro-adjusting into orbit */
#define BRAKE_FLIP_HOLD_TIME    0.35   /* Hold Down >= 0.35s for flip-and-burn; shorter taps fire front jets */
#define RETRO_JET_MAX_SPEED     340.0  /* Max speed (OU/s) where front retro jets apply; above flips immediately */
#define RETRO_JET_ACCEL_RATIO   0.28   /* Forward retro-jet braking strength relative to main drive */

static const char *const RomanNumerals[] = {
	"I", "II", "III", "IV", "V", "VI", "VII", "VIII",
	"IX", "X", "XI", "XII", "XIII", "XIV", "XV", "XVI"
};

double
Orbital_WrapAngle (double a)
{
	while (a > M_PI)
		a -= 2.0 * M_PI;
	while (a < -M_PI)
		a += 2.0 * M_PI;
	return a;
}

static double
clampd (double v, double lo, double hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

static Color
starFillColor (BYTE starColor)
{
	switch (starColor)
	{
		case BLUE_BODY:   return BUILD_COLOR_RGBA (0x70, 0xA8, 0xFF, 0xFF);
		case GREEN_BODY:  return BUILD_COLOR_RGBA (0x60, 0xF0, 0x90, 0xFF);
		case ORANGE_BODY: return BUILD_COLOR_RGBA (0xFF, 0x98, 0x38, 0xFF);
		case RED_BODY:    return BUILD_COLOR_RGBA (0xFF, 0x48, 0x40, 0xFF);
		case WHITE_BODY:  return BUILD_COLOR_RGBA (0xF4, 0xF8, 0xFF, 0xFF);
		case YELLOW_BODY:
		default:          return BUILD_COLOR_RGBA (0xFF, 0xE8, 0x58, 0xFF);
	}
}

static Color
planetFillColor (const PLANET_DESC *desc)
{
	if (Orbital_IsSpecialStation (desc->data_index))
		return BUILD_COLOR_RGBA (0xD0, 0xE8, 0xFF, 0xFF);

	{
		COUNT idx = desc->data_index & ~PLANET_SHIELDED;
		if (idx < NUMBER_OF_PLANET_TYPES)
		{
			switch (PLANCOLOR (PlanData[idx].Type))
			{
				case BLUE_BODY:   return BUILD_COLOR_RGBA (0x48, 0x88, 0xE8, 0xFF);
				case GREEN_BODY:  return BUILD_COLOR_RGBA (0x48, 0xC8, 0x70, 0xFF);
				case ORANGE_BODY: return BUILD_COLOR_RGBA (0xE0, 0x80, 0x38, 0xFF);
				case RED_BODY:    return BUILD_COLOR_RGBA (0xD8, 0x48, 0x48, 0xFF);
				case WHITE_BODY:  return BUILD_COLOR_RGBA (0xD8, 0xDC, 0xE4, 0xFF);
				case YELLOW_BODY: return BUILD_COLOR_RGBA (0xE0, 0xC8, 0x48, 0xFF);
				case CYAN_BODY:   return BUILD_COLOR_RGBA (0x48, 0xD0, 0xD8, 0xFF);
				case PURPLE_BODY: return BUILD_COLOR_RGBA (0xB0, 0x60, 0xE0, 0xFF);
				case VIOLET_BODY: return BUILD_COLOR_RGBA (0x90, 0x58, 0xD0, 0xFF);
				default:          return BUILD_COLOR_RGBA (0xA0, 0xA8, 0xB4, 0xFF);
			}
		}
	}
	return BUILD_COLOR_RGBA (0xB0, 0xB8, 0xC4, 0xFF);
}

static BYTE
specialFrameForDataIndex (BYTE data_index)
{
	switch (data_index)
	{
		case PRECURSOR_STARBASE: return 23;
		case DESTROYED_STARBASE: return 22;
		case SA_MATRA:           return 19;
		case HIERARCHY_STARBASE:
		default:                 return 16;
	}
}

static void
generateMoonsForPlanet (SOLARSYS_STATE *system, PLANET_DESC *planet)
{
	COUNT i;
	PLANET_DESC *pMoonDesc;

	RandomContext_SeedRandom (SysGenRNG, planet->rand_seed);
	for (i = 0, pMoonDesc = &system->MoonDesc[0];
			i < MAX_GEN_MOONS; ++i, ++pMoonDesc)
	{
		pMoonDesc->pPrevDesc = planet;
		if (i >= planet->NumPlanets)
			continue;
		pMoonDesc->temp_color = planet->temp_color;
		pMoonDesc->frame_offset = (BYTE)~0;
	}
	(*system->genFuncs->generateName) (system, planet);
	(*system->genFuncs->generateMoons) (system, planet);
}

static void
computeLagrangeNulls (void)
{
	int i;
	OrbitalSys.num_lagrange = 0;

	/* Analytical L1 gravitational null point between each body and its parent */
	for (i = 1; i < OrbitalSys.num_bodies
			&& OrbitalSys.num_lagrange < ORBITAL_MAX_LAGRANGE_PTS; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		const ORBITAL_BODY *p;
		double dx, dy, dist, ratio, frac;

		if (b->parent_index < 0 || b->mu <= 1.0)
			continue;
		p = &OrbitalSys.bodies[b->parent_index];
		if (p->mu <= 1.0)
			continue;

		dx = b->x - p->x;
		dy = b->y - p->y;
		dist = hypot (dx, dy);
		if (dist < (p->surf_radius + b->surf_radius + 50.0))
			continue;

		ratio = sqrt (b->mu / p->mu);
		frac = 1.0 / (1.0 + ratio);

		if (dist * frac > p->surf_radius + 20.0
				&& dist * (1.0 - frac) > b->surf_radius + 20.0)
		{
			ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[OrbitalSys.num_lagrange++];
			lp->x = p->x + dx * frac;
			lp->y = p->y + dy * frac;
			lp->body_a = b->parent_index;
			lp->body_b = i;
		}
	}
}

static double
shipHeadingSweepRate (const ORBITAL_SHIP *ship)
{
	return clampd (0.95 + ship->max_ang_accel * 0.28, 1.25, 8.5);
}

void
Orbital_UpdateFlagshipCharacteristics (void)
{
	BYTE i;
	int num_thrusters = 0;
	int num_jets = 0;
	int num_modules = 0;
	double mass;
	double base_accel, base_ang;

	for (i = 0; i < NUM_DRIVE_SLOTS; ++i)
	{
		if (GLOBAL_SIS (DriveSlots[i]) == FUSION_THRUSTER)
			++num_thrusters;
	}
	for (i = 0; i < NUM_JET_SLOTS; ++i)
	{
		if (GLOBAL_SIS (JetSlots[i]) == TURNING_JETS)
			++num_jets;
	}
	for (i = 0; i < NUM_MODULE_SLOTS; ++i)
	{
		if (GLOBAL_SIS (ModuleSlots[i]) != EMPTY_SLOT)
			++num_modules;
	}

	/* Hull weight / inertia gently reflects loaded modules (0.88 .. 1.28) */
	mass = 0.88 + (double)num_modules * 0.025;
	OrbitalSys.flagship.mass_factor = mass;

	/* Steep RPG progression across sold-off -> starter -> maxed Flagship:
	 * - 0/0 (sold off all drives/jets): ~7.2 OU/s^2, ~2x slower than 1/1
	 * - 1/1: ~41 OU/s^2 (~21-23s transfers)
	 * - 2/2 (starter): ~85 OU/s^2 (~15-30s transfers)
	 * - 11/8 (maxed): ~3,354 OU/s^2 (~3-5s blistering transfers) */
	if (num_thrusters == 0)
		base_accel = 6.2;
	else
		base_accel = 14.0 + (double)num_thrusters * 22.0
				+ (double)(num_thrusters * num_thrusters) * 2.5
				+ (double)(num_thrusters * num_thrusters * num_thrusters) * 2.1;

	if (num_jets == 0)
		base_ang = 0.85;
	else
		base_ang = 0.85 + (double)num_jets * 0.95
				+ (double)(num_jets * num_jets) * 0.42;

	OrbitalSys.flagship.max_accel = base_accel / mass;
	OrbitalSys.flagship.max_ang_accel = base_ang / mass;
}

void
Orbital_ComputeGravity (double x, double y, double *ax, double *ay)
{
	int i;
	double gx = 0.0;
	double gy = 0.0;

	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double dx, dy, r2, inv_r3;

		if (b->mu <= 0.0)
			continue;

		dx = b->x - x;
		dy = b->y - y;
		r2 = dx * dx + dy * dy + b->softening * b->softening;
		inv_r3 = b->mu / (r2 * sqrt (r2));
		gx += dx * inv_r3;
		gy += dy * inv_r3;
	}

	*ax = gx;
	*ay = gy;
}

/* Exact circular orbital speed at radius `r` around body `b` under our softened
 * gravity law, so ballistic trajectories coincide cleanly with the orbit ring. */
static double
bodyCircularSpeed (const ORBITAL_BODY *b, double r)
{
	double r2, denom, v2;
	if (!b || b->mu <= 0.0)
		return 8.0;
	if (r < 10.0)
		r = 10.0;
	r2 = r * r + b->softening * b->softening;
	denom = r2 * sqrt (r2);
	v2 = (b->mu * r * r) / denom;
	return (v2 > 64.0) ? sqrt (v2) : 8.0;
}

/* Fly-by-wire PD/bang-bang attitude controller with real rotational inertia. */
static void
stepFlyByWireAttitude (ORBITAL_SHIP *ship, double dt)
{
	double err = Orbital_WrapAngle (ship->target_heading - ship->heading);
	double alpha = ship->max_ang_accel;
	double stop_angle;
	double desired_torque;

	if (alpha < 1.0)
		alpha = 1.0;

	if (fabs (err) < 0.012 && fabs (ship->ang_vel) < 0.08)
	{
		ship->heading = ship->target_heading;
		ship->ang_vel = 0.0;
		ship->rcs_cmd = 0;
		return;
	}

	stop_angle = (ship->ang_vel * fabs (ship->ang_vel)) / (2.0 * alpha);

	if (fabs (err) < 0.18)
	{
		double kp = alpha * 5.0;
		double kd = 2.0 * sqrt (kp);
		desired_torque = clampd (kp * err - kd * ship->ang_vel, -alpha, alpha);
	}
	else
	{
		desired_torque = (err - stop_angle >= 0.0) ? alpha : -alpha;
	}

	ship->ang_vel += desired_torque * dt;
	ship->ang_vel = clampd (ship->ang_vel, -9.0, 9.0);
	ship->heading = Orbital_WrapAngle (ship->heading + ship->ang_vel * dt);

	if (desired_torque > alpha * 0.14)
		ship->rcs_cmd = 1;
	else if (desired_torque < -alpha * 0.14)
		ship->rcs_cmd = -1;
	else
		ship->rcs_cmd = 0;
}

/* Super Melee-style awkward bounce that kicks the ship cleanly outward AND
 * imparts tangential orbital velocity so you rebound toward a stable orbit
 * instead of getting stuck pogo-sticking inside the sun or planet gravity well! */
static void
resolveBodyCollisions (ORBITAL_SHIP *ship)
{
	int i;

	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double dx = ship->x - b->x;
		double dy = ship->y - b->y;
		double dist = hypot (dx, dy);
		double min_dist = b->surf_radius + 14.0;

		if (dist < min_dist)
		{
			double nx, ny, tx, ty, rvx, rvy, dir;
			double v_circ, v_out, v_tan, vn_in;

			if (dist < 1e-4)
			{
				nx = 1.0;
				ny = 0.0;
				dist = 1.0;
			}
			else
			{
				nx = dx / dist;
				ny = dy / dist;
			}

			/* Push cleanly outside surface */
			ship->x = b->x + nx * (min_dist + 4.0);
			ship->y = b->y + ny * (min_dist + 4.0);

			/* Determine grazing tangent direction matching approach angular momentum */
			rvx = ship->vx - b->vx;
			rvy = ship->vy - b->vy;
			dir = ((dx * rvy - dy * rvx) >= 0.0) ? 1.0 : -1.0;
			tx = -ny * dir;
			ty = nx * dir;

			/* Energy required to lift ship radially from min_dist up to b->orbit_radius */
			v_circ = sqrt (b->mu / (b->orbit_radius > 10.0 ? b->orbit_radius : 10.0));
			{
				double lift_sq = 2.0 * b->mu * (1.0 / min_dist - 1.0 / (b->orbit_radius * 1.15));
				v_out = (lift_sq > 0.0) ? sqrt (lift_sq) * 1.18 : 160.0;
			}

			vn_in = -(rvx * nx + rvy * ny);
			if (vn_in > 0.0 && vn_in * 0.75 > v_out)
				v_out = vn_in * 0.75;

			if (b->kind == ORBITAL_BODY_STAR)
			{
				/* Strong solar rebound: fling ship well clear onto a safe wide solar orbit */
				if (v_out < 360.0) v_out = 360.0;
				v_tan = v_circ * 1.18;
			}
			else
			{
				/* Planet/moon rebound: arc smoothly up into the stable orbit capture band */
				if (v_out < 130.0) v_out = 130.0;
				if (v_out > v_circ * 1.45) v_out = v_circ * 1.45;
				v_tan = v_circ * 1.06;
			}

			ship->vx = b->vx + nx * v_out + tx * v_tan;
			ship->vy = b->vy + ny * v_out + ty * v_tan;

			/* Awkward Super Melee angular kick (fly-by-wire RCS recovers smoothly) */
			ship->ang_vel += dir * 2.8;
			ship->bounce_timer = 0.25;
			ship->orbit_lock_body = -1;
			ship->orbit_settled = FALSE;
			ship->lagrange_lock_idx = -1;
			if (ship->mode == ORBITAL_MODE_ORBIT_LOCK
					|| ship->mode == ORBITAL_MODE_LAGRANGE_LOCK)
				ship->mode = ORBITAL_MODE_MANUAL;
		}
	}
}

/* Check whether ship qualifies for Precursor Orbit Lock around target_filter
 * (or any planet/moon if target_filter < 0). */
static int
checkOrbitLockCandidate (const ORBITAL_SHIP *ship, int target_filter, int *out_dir)
{
	int i;
	int best_body = -1;
	double best_err = 1e9;

	if (ship->bounce_timer > 0.0)
		return -1;

	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double dx, dy, dist, nx, ny, tx, ty, v_rad, v_tan, v_circ, speed_ratio;

		if (target_filter >= 1 && i != target_filter)
			continue;

		dx = ship->x - b->x;
		dy = ship->y - b->y;
		dist = hypot (dx, dy);
		if (dist < b->orbit_min || dist > b->orbit_max)
			continue;

		nx = dx / dist;
		ny = dy / dist;
		tx = -ny;
		ty = nx;

		{
			double rvx = ship->vx - b->vx;
			double rvy = ship->vy - b->vy;
			v_rad = rvx * nx + rvy * ny;
			v_tan = rvx * tx + rvy * ty;
		}
		v_circ = bodyCircularSpeed (b, dist);
		speed_ratio = fabs (v_tan) / v_circ;

		/* Require the ship's position & velocity vector to genuinely coincide with
		 * a stable circular orbit before snapping into Orbit Lock (no abrupt jump
		 * from a steep dive or hyperbolic flyby into a circle!). */
		if (fabs (dist - b->orbit_radius) <= b->orbit_radius * 0.16
				&& fabs (v_rad) <= v_circ * 0.22
				&& speed_ratio >= 0.78 && speed_ratio <= 1.24)
		{
			double err = fabs (dist - b->orbit_radius) / b->orbit_radius
					+ fabs (speed_ratio - 1.0)
					+ fabs (v_rad) / v_circ;
			if (err < best_err)
			{
				best_err = err;
				best_body = i;
				if (out_dir)
					*out_dir = (v_tan >= 0.0) ? 1 : -1;
			}
		}
	}

	return best_body;
}

/* Check whether manually flying ship entered a Lagrange L1 null pocket */
static int
checkLagrangeLockCandidate (const ORBITAL_SHIP *ship)
{
	int i;
	double spd;

	if (ship->bounce_timer > 0.0)
		return -1;

	spd = hypot (ship->vx, ship->vy);
	if (spd > LAGRANGE_SNAP_MAX_SPEED)
		return -1;

	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		double d = hypot (ship->x - OrbitalSys.lagrange[i].x,
				ship->y - OrbitalSys.lagrange[i].y);
		if (d < LAGRANGE_SNAP_RADIUS)
			return i;
	}
	return -1;
}

/* Detect when a slowly coasting manual ship has a trajectory aimed mostly toward
 * a planet/moon/station so hands-off orbit assist can highlight, flash 3 times,
 * and then gently micro-adjust attitude/speed for orbit insertion. */
static int
findOrbitAssistCandidate (const ORBITAL_SHIP *ship)
{
	int i, k;
	int best_body = -1;
	double best_score = 1e18;

	if (ship->bounce_timer > 0.0)
		return -1;

	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double dx = b->x - ship->x;
		double dy = b->y - ship->y;
		double dist = hypot (dx, dy);
		double rvx = ship->vx - b->vx;
		double rvy = ship->vy - b->vy;
		double rel_spd = hypot (rvx, rvy);
		double v_circ = bodyCircularSpeed (b, b->orbit_radius);
		double max_range = (b->orbit_max * 7.5 > 1400.0) ? (b->orbit_max * 7.5) : 1400.0;
		double max_spd = (v_circ * 4.5 > 460.0) ? (v_circ * 4.5) : 460.0;
		double cos_ang, min_pred_d = 1e18;

		if (dist <= b->surf_radius + 8.0 || dist > max_range)
			continue;
		if (rel_spd < 15.0 || rel_spd > max_spd)
			continue;

		cos_ang = (rvx * dx + rvy * dy) / (rel_spd * dist);
		if (cos_ang < 0.50 && dist > b->orbit_max * 1.5)
			continue;

		for (k = 0; k < OrbitalSys.num_predict; ++k)
		{
			double t_k = (double)(k + 1) * 0.09;
			double bx = b->x + b->vx * t_k;
			double by = b->y + b->vy * t_k;
			double pd = hypot (OrbitalSys.predict[k].x - bx, OrbitalSys.predict[k].y - by);
			if (pd < min_pred_d)
				min_pred_d = pd;
		}

		if (cos_ang >= 0.78 || min_pred_d <= b->orbit_max * 2.15)
		{
			double score = (min_pred_d < dist ? min_pred_d : dist) / (b->orbit_radius + 1.0)
					+ (1.0 - clampd (cos_ang, 0.0, 1.0)) * 2.0;
			if (score < best_score)
			{
				best_score = score;
				best_body = i;
			}
		}
	}

	return best_body;
}

static double
autopilotClearanceRadius (const ORBITAL_BODY *b, BOOLEAN is_target)
{
	if (is_target)
		return b->surf_radius + 42.0;
	if (b->kind == ORBITAL_BODY_STAR)
		return b->surf_radius + 280.0;
	if (b->is_gas_giant)
		return b->surf_radius + 170.0;
	if (b->kind == ORBITAL_BODY_PLANET)
		return b->surf_radius + 135.0;
	return b->surf_radius + 85.0;
}

/* Shared physical Autopilot controller for reaching a planet/moon orbit,
 * intercepting a moving ship, or flying to the outer system rim — with full
 * multi-body obstacle & gravity-well avoidance and human-rate target heading slew. */
static void
computeAutopilotCommand (ORBITAL_SHIP *ship,
		double aim_x, double aim_y,
		double aim_vx, double aim_vy,
		int target_body_idx,
		double dt,
		double *out_throttle)
{
	double dx = aim_x - ship->x;
	double dy = aim_y - ship->y;
	double dist = hypot (dx, dy);
	double ux, uy;
	double gx, gy;
	double flip_time, v_max_approach, des_vx, des_vy;
	double req_ax, req_ay, req_mag, align_err;
	BOOLEAN avoiding_obstacle = FALSE;
	int iter, j;

	*out_throttle = 0.0;

	if (dist >= 1.0)
	{
		ux = dx / dist;
		uy = dy / dist;
	}
	else
	{
		ux = 0.0;
		uy = 0.0;
	}

	/* Stage 0: Oberth Slingshot Gravity-Well Escape for low-thrust ships (e.g. 0/0).
	 * When bound inside a non-target body's gravity well where local gravity
	 * exceeds or rivals engine thrust, never stall trying to climb radially out —
	 * instead burn prograde around the body (Oberth effect) to build orbital energy,
	 * then time the slingshot ejection burn so the curved exit asymptote flings
	 * the ship straight toward its destination! */
	{
		int well_idx = -1;
		double best_g_ratio = 0.0;
		double best_target_e = 0.0;

		for (j = 0; j < OrbitalSys.num_bodies; ++j)
		{
			const ORBITAL_BODY *wb = &OrbitalSys.bodies[j];
			double rdx, rdy, rd, r2, g_mag, g_ratio;
			double rvx, rvy, v_rel, phi, spec_e, v_circ_w, target_e;

			if (j == target_body_idx || wb->mu <= 1.0)
				continue;

			/* If targeting a moon/station orbiting body `j`, do NOT try to escape
			 * the parent planet unless we are dangerously close to its crust! */
			if (target_body_idx >= 1 && target_body_idx < OrbitalSys.num_bodies
					&& OrbitalSys.bodies[target_body_idx].parent_index == j)
			{
				double pd_check = hypot (ship->x - wb->x, ship->y - wb->y);
				if (pd_check > wb->orbit_max * 1.15)
					continue;
			}

			rdx = ship->x - wb->x;
			rdy = ship->y - wb->y;
			rd = hypot (rdx, rdy);
			if (rd < 1.0)
				continue;

			r2 = rd * rd + wb->softening * wb->softening;
			g_mag = wb->mu * rd / (r2 * sqrt (r2));
			g_ratio = g_mag / (ship->max_accel > 0.5 ? ship->max_accel : 0.5);

			if (g_ratio < 0.72)
				continue;

			rvx = ship->vx - wb->vx;
			rvy = ship->vy - wb->vy;
			v_rel = hypot (rvx, rvy);
			phi = wb->mu / sqrt (r2);
			spec_e = 0.5 * v_rel * v_rel - phi;
			v_circ_w = bodyCircularSpeed (wb, rd);

			/* If we are already inside our target planet/moon's Hill sphere, let
			 * target capture (Stage 0B) handle orbital insertion instead of letting
			 * the distant Star hijack the ship right at periapsis! */
			if (j == 0 && target_body_idx >= 1 && target_body_idx < OrbitalSys.num_bodies)
			{
				const ORBITAL_BODY *tb = &OrbitalSys.bodies[target_body_idx];
				if (hypot (ship->x - tb->x, ship->y - tb->y) < tb->orbit_max * 10.0)
					continue;
			}

			if (j == 0)
			{
				double aim_r = hypot (aim_x - wb->x, aim_y - wb->y);
				double safe_r = wb->orbit_max * 1.25;
				double safe_L = safe_r * bodyCircularSpeed (wb, safe_r) * 1.05;
				double cur_L = fabs (rdx * rvy - rdy * rvx);
				BOOLEAN diving_in = (BOOLEAN)((rdx * rvx + rdy * rvy) < -15.0 * rd && cur_L < safe_L);

				/* Only engage solar spiral-slingshot when Star gravity actually
				 * exceeds engine thrust (deep inner solar well) or diving into Star! */
				if (!diving_in && g_ratio < 1.15)
					continue;
				if (!diving_in && aim_r <= rd * 1.12 && rd > safe_r)
					continue;
				if (aim_r < rd * 1.25)
					aim_r = rd * 1.25;
				target_e = -wb->mu / (rd + aim_r);
				if (target_e > -0.05 * v_circ_w * v_circ_w)
					target_e = -0.05 * v_circ_w * v_circ_w;
				if (diving_in && spec_e >= target_e)
					target_e = spec_e + 1.0;
			}
			else
			{
				if (rd > wb->orbit_max * 4.0)
					continue;
				/* Planet/moon well: build positive hyperbolic escape energy */
				target_e = 0.22 * v_circ_w * v_circ_w;
			}

			if (spec_e < target_e && g_ratio > best_g_ratio)
			{
				best_g_ratio = g_ratio;
				best_target_e = target_e;
				well_idx = j;
			}
		}

		if (well_idx >= 0)
		{
			const ORBITAL_BODY *wb = &OrbitalSys.bodies[well_idx];
			double rdx = ship->x - wb->x;
			double rdy = ship->y - wb->y;
			double rd = hypot (rdx, rdy);
			double rnx = rdx / (rd > 1.0 ? rd : 1.0);
			double rny = rdy / (rd > 1.0 ? rd : 1.0);
			double rvx = ship->vx - wb->vx;
			double rvy = ship->vy - wb->vy;
			double v_rel = hypot (rvx, rvy);
			double r2 = rd * rd + wb->softening * wb->softening;
			double phi = wb->mu / sqrt (r2);
			double spec_e = 0.5 * v_rel * v_rel - phi;
			double v_circ_w = bodyCircularSpeed (wb, rd);
			double ang_mom = rdx * rvy - rdy * rvx;
			double safe_r = (well_idx == 0) ? (wb->orbit_max * 1.25) : (wb->surf_radius + 42.0);
			double safe_L = safe_r * bodyCircularSpeed (wb, safe_r) * 1.05;
			double dir;
			double tx, ty, px, py, burn_x, burn_y;
			double desired_heading, max_slew, slew_err;
			BOOLEAN fire_now = TRUE;

			/* Preserve existing orbit direction if strong; otherwise pick
			 * the tangential spin that flings most directly toward the destination. */
			if (fabs (ang_mom) > safe_L * 0.45)
				dir = (ang_mom >= 0.0) ? 1.0 : -1.0;
			else
				dir = ((-rny * ux + rnx * uy) >= 0.0) ? 1.0 : -1.0;

			tx = -rny * dir;
			ty = rnx * dir;

			if (fabs (ang_mom) < safe_L)
			{
				burn_x = tx * 0.88 + rnx * 0.47;
				burn_y = ty * 0.88 + rny * 0.47;
				px = tx;
				py = ty;
			}
			else if (v_rel > 14.0)
			{
				px = rvx / v_rel;
				py = rvy / v_rel;
				if (rd < safe_r)
				{
					burn_x = tx * 0.78 + rnx * 0.62;
					burn_y = ty * 0.78 + rny * 0.62;
				}
				else
				{
					burn_x = px;
					burn_y = py;
				}
			}
			else
			{
				px = tx;
				py = ty;
				burn_x = tx;
				burn_y = ty;
			}

			/* Near escape threshold around a planet/moon: predict the gravity-bent
			 * slingshot exit asymptote and coast briefly around the far side if
			 * needed so the final burn flings us right toward the target planet! */
			if (well_idx >= 1
					&& fabs (ang_mom) >= safe_L
					&& spec_e >= -0.22 * v_circ_w * v_circ_w
					&& spec_e < best_target_e * 0.65
					&& rd >= safe_r
					&& v_rel >= v_circ_w * 1.02)
			{
				double v_eff = (v_rel > v_circ_w) ? v_rel : v_circ_w;
				double bend = atan2 (wb->mu / (rd * v_eff * v_eff + 1.0), 1.0) * 0.55;
				double cb = cos (dir * bend);
				double sb = sin (dir * bend);
				double ex = px * cb - py * sb;
				double ey = px * sb + py * cb;
				double exit_dot = ex * ux + ey * uy;
				double prog_dot = px * ux + py * uy;

				if (exit_dot < 0.25 && prog_dot < 0.35)
					fire_now = FALSE;
			}

			desired_heading = atan2 (burn_y, burn_x);
			max_slew = shipHeadingSweepRate (ship) * dt;
			slew_err = Orbital_WrapAngle (desired_heading - ship->target_heading);
			ship->target_heading = Orbital_WrapAngle (
					ship->target_heading + clampd (slew_err, -max_slew, max_slew));

			if (fire_now)
			{
				align_err = fabs (Orbital_WrapAngle (desired_heading - ship->heading));
				if (align_err < 1.05)
					*out_throttle = cos (align_err);
			}
			return;
		}
	}

	/* Stage 0B: Low-Thrust Oberth Orbital Capture & Smooth Circularization.
	 * When an ultra-low-thrust ship (e.g. 0/0) arrives at its target planet/moon:
	 * 1. If hyperbolic (spec_e > 0) within orbit_max * 2.8: burn pure retrograde
	 *    (Oberth capture) until bound.
	 * 2. Inside r_orb * 2.2: protect periapsis angular momentum, shed excess speed
	 *    retrograde if > 1.24 * v_circ_loc, else follow a single smooth circularization
	 *    vector field until Orbit Lock engages! */
	if (target_body_idx >= 1 && target_body_idx < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *tb = &OrbitalSys.bodies[target_body_idx];
		double rdx = ship->x - tb->x;
		double rdy = ship->y - tb->y;
		double rd = hypot (rdx, rdy);
		double r_orb = tb->orbit_radius;
		double r2 = rd * rd + tb->softening * tb->softening;
		double g_orb = tb->mu * r_orb
				/ ((r_orb * r_orb + tb->softening * tb->softening)
						* sqrt (r_orb * r_orb + tb->softening * tb->softening));

		double cap_r = r_orb * 2.2;
		double max_r = tb->orbit_max * 2.8;

		if (rd > 1.0 && rd < max_r
				&& g_orb > ship->max_accel * 3.5)
		{
			double rnx = rdx / rd;
			double rny = rdy / rd;
			double rvx = ship->vx - tb->vx;
			double rvy = ship->vy - tb->vy;
			double v_rel = hypot (rvx, rvy);
			double v_circ_t = bodyCircularSpeed (tb, r_orb);
			double v_circ_loc = bodyCircularSpeed (tb, rd);
			double phi_now = tb->mu / sqrt (r2);
			double spec_e = 0.5 * v_rel * v_rel - phi_now;
			double ang_mom = rdx * rvy - rdy * rvx;
			double dir = (ang_mom >= 0.0) ? 1.0 : -1.0;
			double tx = -rny * dir;
			double ty = rnx * dir;
			double target_L = r_orb * v_circ_t;
			double v_rad = rvx * rnx + rvy * rny;
			double burn_x = 0.0, burn_y = 0.0;
			double throttle_scale = 1.0;
			double desired_heading, max_slew, slew_err;
			double gx_ext = 0.0, gy_ext = 0.0;

			if (rd > cap_r && spec_e <= 0.0)
				goto after_stage0b;

			/* External gravity from other bodies (e.g. parent planet when capturing a Moon) */
			{
				double gx_all = 0.0, gy_all = 0.0, g_tb, g_em, g_cap;
				Orbital_ComputeGravity (ship->x, ship->y, &gx_all, &gy_all);
				g_tb = tb->mu * rd / (r2 * sqrt (r2));
				gx_ext = gx_all - (-rnx * g_tb);
				gy_ext = gy_all - (-rny * g_tb);
				g_em = hypot (gx_ext, gy_ext);
				g_cap = ship->max_accel * 0.55;
				if (g_em > g_cap && g_em > 1e-4)
				{
					gx_ext = gx_ext * g_cap / g_em;
					gy_ext = gy_ext * g_cap / g_em;
				}
			}

			if (fabs (ang_mom) < target_L * 0.72 && rd < cap_r && v_rad < -8.0)
			{
				burn_x = tx * 0.85 + rnx * 0.52;
				burn_y = ty * 0.85 + rny * 0.52;
			}
			else if ((spec_e > 0.0 || v_rel > v_circ_loc * 1.24) && v_rel > 8.0)
			{
				burn_x = -rvx / v_rel;
				burn_y = -rvy / v_rel;
				if (rd < r_orb * 0.96)
				{
					burn_x += rnx * 0.35;
					burn_y += rny * 0.35;
				}
			}
			else
			{
				double radial_nudge = clampd ((r_orb - rd) * 0.75, -v_circ_t * 0.32, v_circ_t * 0.32);
				double dvx = (tx * v_circ_loc + rnx * radial_nudge) - rvx;
				double dvy = (ty * v_circ_loc + rny * radial_nudge) - rvy;
				double ax_des = dvx * 1.8 - gx_ext;
				double ay_des = dvy * 1.8 - gy_ext;
				double am = hypot (ax_des, ay_des);
				if (am > 1.2)
				{
					burn_x = ax_des / am;
					burn_y = ay_des / am;
					throttle_scale = clampd (am / (ship->max_accel * 0.95), 0.15, 1.0);
				}
			}

			if (hypot (burn_x, burn_y) > 1e-4)
			{
				desired_heading = atan2 (burn_y, burn_x);
				max_slew = shipHeadingSweepRate (ship) * dt;
				slew_err = Orbital_WrapAngle (desired_heading - ship->target_heading);
				ship->target_heading = Orbital_WrapAngle (
						ship->target_heading + clampd (slew_err, -max_slew, max_slew));

				align_err = fabs (Orbital_WrapAngle (desired_heading - ship->heading));
				if (align_err < 1.20)
					*out_throttle = cos (align_err) * throttle_scale;
			}
			return;
		}
	}
after_stage0b:

	/* Stage A: Multi-body corridor obstacle avoidance (up to 2 passes so dodging
	 * one planet/star doesn't steer straight into another body). */
	for (iter = 0; iter < 2 && dist >= 1.0; ++iter)
	{
		int best_obs = -1;
		double best_t = 1e18;
		double best_ox = 0.0, best_oy = 0.0;
		double best_safe = 0.0;
		double best_px = 0.0, best_py = 0.0, best_perp = 0.0;

		for (j = 0; j < OrbitalSys.num_bodies; ++j)
		{
			const ORBITAL_BODY *b = &OrbitalSys.bodies[j];
			BOOLEAN is_target = (BOOLEAN)(j == target_body_idx);
			double safe_r = autopilotClearanceRadius (b, is_target);
			double t_proj = (b->x - ship->x) * ux + (b->y - ship->y) * uy;
			double t_est = clampd (t_proj / 900.0, 0.0, 2.2);
			double ox = b->x + b->vx * t_est;
			double oy = b->y + b->vy * t_est;
			double tc, px, py, perp;

			t_proj = (ox - ship->x) * ux + (oy - ship->y) * uy;
			if (t_proj <= -safe_r * 0.45 || t_proj >= dist - 8.0)
				continue;

			tc = clampd (t_proj, 0.0, dist);
			px = ship->x + ux * tc - ox;
			py = ship->y + uy * tc - oy;
			perp = hypot (px, py);

			if (perp < safe_r && tc < best_t)
			{
				best_obs = j;
				best_t = tc;
				best_ox = ox;
				best_oy = oy;
				best_safe = safe_r;
				best_px = px;
				best_py = py;
				best_perp = perp;
			}
		}

		if (best_obs < 0)
			break;

		{
			const ORBITAL_BODY *obs = &OrbitalSys.bodies[best_obs];
			double sx, sy;
			double bypass_r = best_safe + 110.0;

			if (best_perp > 14.0)
			{
				sx = best_px / best_perp;
				sy = best_py / best_perp;
			}
			else
			{
				/* Head-on course: pick the tangent flank aligned with current momentum */
				double rx = -uy;
				double ry = ux;
				double rvx = ship->vx - obs->vx;
				double rvy = ship->vy - obs->vy;
				if (rvx * rx + rvy * ry < 0.0)
				{
					rx = -rx;
					ry = -ry;
				}
				sx = rx;
				sy = ry;
			}

			aim_x = best_ox + sx * bypass_r + ux * (best_safe * 0.35);
			aim_y = best_oy + sy * bypass_r + uy * (best_safe * 0.35);
			aim_vx = obs->vx + ux * 420.0;
			aim_vy = obs->vy + uy * 420.0;
			dx = aim_x - ship->x;
			dy = aim_y - ship->y;
			dist = hypot (dx, dy);
			if (dist > 1.0)
			{
				ux = dx / dist;
				uy = dy / dist;
			}
			avoiding_obstacle = TRUE;
		}
	}

	/* Brachistochrone deceleration envelope including human-rate heading slew +
	 * physical flip & attitude-settle time so both base and maxed ships execute
	 * crisp flip-and-burn stops without overshooting the target orbit band. */
	{
		double human_sweep = shipHeadingSweepRate (ship);
		double slew_flip = M_PI / (human_sweep > 0.5 ? human_sweep : 0.5);
		double phys_flip = 2.0 * sqrt (M_PI / (ship->max_ang_accel > 1.0 ? ship->max_ang_accel : 1.0));
		flip_time = ((slew_flip > phys_flip) ? slew_flip : phys_flip) + 0.35;
	}
	{
		double eff_accel = ship->max_accel * 0.62;
		double term = eff_accel * flip_time;
		v_max_approach = -term + sqrt (term * term + 2.0 * eff_accel * dist);
		v_max_approach = clampd (v_max_approach, 0.0, AUTOPILOT_MAX_CRUISE);

		/* Account for gravitational infall speed gain inside the target body's
		 * immediate gravity well so low-thrust ships brake slightly earlier instead
		 * of getting slingshotted past periapsis! */
		if (!avoiding_obstacle && target_body_idx >= 1 && target_body_idx < OrbitalSys.num_bodies)
		{
			const ORBITAL_BODY *tb = &OrbitalSys.bodies[target_body_idx];
			double bd = hypot (ship->x - tb->x, ship->y - tb->y);
			double max_infall_r = (ship->max_accel < 20.0) ? (tb->orbit_radius * 7.5) : (tb->orbit_radius * 4.5);
			if (bd > tb->orbit_radius * 1.40 && bd < max_infall_r && tb->mu > 1.0)
			{
				double s2 = tb->softening * tb->softening;
				double phi_orb = tb->mu / sqrt (tb->orbit_radius * tb->orbit_radius + s2);
				double phi_now = tb->mu / sqrt (bd * bd + s2);
				double dv2_grav = 2.0 * (phi_orb - phi_now);
				if (dv2_grav > 0.0)
				{
					double v_circ_t = bodyCircularSpeed (tb, tb->orbit_radius);
					double dv2_excess = dv2_grav - v_circ_t * v_circ_t * 0.85;
					if (dv2_excess > 0.0)
					{
						double v2_allow = v_max_approach * v_max_approach - dv2_excess;
						double v_crawl = (ship->max_accel < 20.0)
								? clampd (v_circ_t * 0.25, 22.0, 40.0)
								: clampd (v_circ_t * 0.50, 35.0, 70.0);
						v_max_approach = (v2_allow > v_crawl * v_crawl)
								? sqrt (v2_allow)
								: v_crawl;
					}
				}
			}
		}
	}

	/* Don't double-count approach speed on top of an aim_v that already points
	 * along the approach vector (ux, uy) during tangent orbital insertion! */
	{
		double ref_vx = 0.0, ref_vy = 0.0;
		double aim_along, add_approach;
		if (!avoiding_obstacle && target_body_idx >= 1 && target_body_idx < OrbitalSys.num_bodies)
		{
			ref_vx = OrbitalSys.bodies[target_body_idx].vx;
			ref_vy = OrbitalSys.bodies[target_body_idx].vy;
		}
		aim_along = (aim_vx - ref_vx) * ux + (aim_vy - ref_vy) * uy;
		add_approach = (aim_along > 0.0)
				? ((v_max_approach > aim_along) ? (v_max_approach - aim_along) : 0.0)
				: v_max_approach;
		des_vx = aim_vx + ux * add_approach;
		des_vy = aim_vy + uy * add_approach;
	}

	/* Stage B: Short ballistic gravity-curve lookahead — detect if current momentum
	 * plus multi-body gravity will bend us into any body's danger zone within ~1.8s,
	 * and apply smooth outward + tangential deflection before impact. */
	{
		double px = ship->x, py = ship->y;
		double pvx = ship->vx, pvy = ship->vy;
		double step_dt = 0.25;
		int step;
		int hazard_idx = -1;
		double hazard_t = 0.0;

		for (step = 1; step <= 7 && hazard_idx < 0; ++step)
		{
			double lgx, lgy;
			double t = (double)step * step_dt;
			Orbital_ComputeGravity (px, py, &lgx, &lgy);
			pvx += lgx * step_dt;
			pvy += lgy * step_dt;
			px += pvx * step_dt;
			py += pvy * step_dt;

			for (j = 0; j < OrbitalSys.num_bodies; ++j)
			{
				const ORBITAL_BODY *b = &OrbitalSys.bodies[j];
				BOOLEAN is_target = (BOOLEAN)(j == target_body_idx);
				double bx, by, d, warn_r;

				/* Don't sabotage final orbit circularization around our own target unless
				 * we are dangerously close to grazing its crust right now. */
				if (is_target && hypot (ship->x - b->x, ship->y - b->y) > b->surf_radius + 26.0)
					continue;

				bx = b->x + b->vx * t;
				by = b->y + b->vy * t;
				d = hypot (px - bx, py - by);
				warn_r = is_target
						? (b->surf_radius + 16.0)
						: (b->surf_radius + ((j == 0) ? 105.0 : 48.0));

				if (d < warn_r)
				{
					hazard_idx = j;
					hazard_t = t;
					break;
				}
			}
		}

		if (hazard_idx >= 0)
		{
			const ORBITAL_BODY *hb = &OrbitalSys.bodies[hazard_idx];
			double rdx = ship->x - hb->x;
			double rdy = ship->y - hb->y;
			double rd = hypot (rdx, rdy);
			double rnx = (rd > 1.0) ? (rdx / rd) : 1.0;
			double rny = (rd > 1.0) ? (rdy / rd) : 0.0;
			double tnx = -rny;
			double tny = rnx;
			double rvx = ship->vx - hb->vx;
			double rvy = ship->vy - hb->vy;
			double urgency = clampd (1.8 / (hazard_t + 0.35), 0.7, 2.2);
			double push_spd = (hb->kind == ORBITAL_BODY_STAR ? 460.0 : 320.0) * urgency;

			/* Keep tangential swing consistent with current relative motion */
			if (rvx * tnx + rvy * tny < 0.0)
			{
				tnx = -tnx;
				tny = -tny;
			}

			des_vx = hb->vx + rnx * (push_spd * 0.78) + tnx * (push_spd * 0.85);
			des_vy = hb->vy + rny * (push_spd * 0.78) + tny * (push_spd * 0.85);
			avoiding_obstacle = TRUE;
		}
	}

	Orbital_ComputeGravity (ship->x, ship->y, &gx, &gy);
	{
		double gain = avoiding_obstacle
				? 3.2
				: clampd (1.8 + sqrt (ship->max_accel / 120.0), 2.2, 6.0);
		double tol = avoiding_obstacle ? 1.05 : AUTOPILOT_ALIGN_TOL;
		double cent_ax = 0.0, cent_ay = 0.0;
		double grav_comp_x, grav_comp_y, grav_comp_mag, grav_cap;
		double deadband = (ship->max_accel * 0.12 < 6.0) ? (ship->max_accel * 0.12) : 6.0;

		/* When circularizing close to our target body, let the body's own gravity
		 * supply the centripetal acceleration instead of thrusting outward against it,
		 * and allow wider thrust alignment so slow-turning low-jet ships can still
		 * brake cleanly through periapsis! */
		if (!avoiding_obstacle && target_body_idx >= 1 && target_body_idx < OrbitalSys.num_bodies)
		{
			const ORBITAL_BODY *tb = &OrbitalSys.bodies[target_body_idx];
			double bdx = ship->x - tb->x;
			double bdy = ship->y - tb->y;
			double bd = hypot (bdx, bdy);
			if (bd > 10.0 && bd < tb->orbit_radius * 2.5)
			{
				double v_loc = bodyCircularSpeed (tb, bd);
				double w_cent = clampd (1.0 - (bd - tb->orbit_radius * 1.35)
						/ (tb->orbit_radius * 1.15), 0.0, 1.0);
				double a_c = (v_loc * v_loc / bd) * w_cent;
				cent_ax = -(bdx / bd) * a_c;
				cent_ay = -(bdy / bd) * a_c;
				tol = 0.78;
				if (bd < tb->orbit_radius * 1.45 && dist < tb->orbit_radius * 0.75)
				{
					/* Close radial trim onto orbit circle: don't throttle down by full
					 * 180-deg flip_time when we're only nudging radially into the band. */
					double trim_v = clampd (dist * 1.8, 0.0, v_loc * 0.85);
					des_vx = aim_vx + ux * trim_v;
					des_vy = aim_vy + uy * trim_v;
				}
			}
		}

		/* Cap gravity-cancellation feedforward so very low-thrust ships (0/0)
		 * never spend 100% of their engine authority trying to hover against a
		 * planet instead of braking tangentially into orbit. */
		grav_comp_x = cent_ax - gx;
		grav_comp_y = cent_ay - gy;
		grav_comp_mag = hypot (grav_comp_x, grav_comp_y);
		grav_cap = ship->max_accel * 0.65;
		if (grav_comp_mag > grav_cap && grav_comp_mag > 1e-4)
		{
			grav_comp_x = grav_comp_x * grav_cap / grav_comp_mag;
			grav_comp_y = grav_comp_y * grav_cap / grav_comp_mag;
		}

		req_ax = (des_vx - ship->vx) * gain + grav_comp_x;
		req_ay = (des_vy - ship->vy) * gain + grav_comp_y;
		req_mag = hypot (req_ax, req_ay);

		if (req_mag > deadband)
		{
			/* Slew target_heading no faster than a human holding Left/Right */
			double desired_heading = atan2 (req_ay, req_ax);
			double max_slew = shipHeadingSweepRate (ship) * dt;
			double slew_err = Orbital_WrapAngle (desired_heading - ship->target_heading);
			ship->target_heading = Orbital_WrapAngle (
					ship->target_heading + clampd (slew_err, -max_slew, max_slew));

			align_err = fabs (Orbital_WrapAngle (desired_heading - ship->heading));
			if (align_err < tol)
			{
				double t = clampd (req_mag / ship->max_accel, 0.0, 1.0);
				t *= cos (align_err);
				*out_throttle = t;
			}
		}
	}
}

/* Compute an orbital-insertion tangent aim point around body `b`. */
static void
computeOrbitInsertionPoint (const ORBITAL_SHIP *ship, const ORBITAL_BODY *b,
		double *aim_x, double *aim_y, double *aim_vx, double *aim_vy)
{
	double dx = ship->x - b->x;
	double dy = ship->y - b->y;
	double dist = hypot (dx, dy);
	double r_orb = b->orbit_radius;
	double v_circ = bodyCircularSpeed (b, r_orb);
	double dir;

	if (dist < 1e-3)
	{
		*aim_x = b->x + r_orb;
		*aim_y = b->y;
		*aim_vx = b->vx;
		*aim_vy = b->vy + v_circ;
		return;
	}

	dir = ((dx * (ship->vy - b->vy) - dy * (ship->vx - b->vx)) >= 0.0) ? 1.0 : -1.0;

	{
		double rel_spd = hypot (ship->vx - b->vx, ship->vy - b->vy);
		BOOLEAN in_circ_zone = (BOOLEAN)(dist <= r_orb * 1.38
				|| (dist <= r_orb * 2.35 && rel_spd <= v_circ * 1.45));

		if (!in_circ_zone)
		{
			double lead_t = clampd (dist / 850.0, 0.0, 2.2);
			double bx_pred = b->x + b->vx * lead_t;
			double by_pred = b->y + b->vy * lead_t;
			double ldx = ship->x - bx_pred;
			double ldy = ship->y - by_pred;
			double ldist = hypot (ldx, ldy);
			double base_ang = atan2 (ldy, ldx);
			/* Exact Keplerian B-plane impact parameter: preserve target orbital
			 * angular momentum L_circ = r_orb * v_circ so slow/low-thrust approaches
			 * are bent smoothly by gravity onto the tangent of r_orb (v_rad ~ 0)
			 * instead of diving into the planet's surface! */
			double v_ref = (rel_spd > v_circ * 0.55) ? rel_spd : (v_circ * 0.55);
			double b_kepler = r_orb * (v_circ / v_ref);
			double r_aim = (b_kepler > r_orb) ? b_kepler : r_orb;
			double tang_off, pt_ang, tx, ty, blend;

			if (r_aim > ldist * 0.88)
				r_aim = ldist * 0.88;
			if (r_aim < r_orb)
				r_aim = r_orb;

			tang_off = acos (clampd (r_aim / (ldist > r_aim ? ldist : r_aim), -1.0, 1.0));
			pt_ang = base_ang + dir * tang_off;
			tx = -sin (pt_ang) * dir;
			ty = cos (pt_ang) * dir;
			blend = clampd (1.0 - (dist - r_orb * 1.38) / (r_orb * 3.0), 0.0, 1.0);

			*aim_x = bx_pred + cos (pt_ang) * r_aim;
			*aim_y = by_pred + sin (pt_ang) * r_aim;
			*aim_vx = b->vx + tx * v_circ * blend;
			*aim_vy = b->vy + ty * v_circ * blend;
		}
		else
		{
			/* Final circularization: aim directly at the radial point on the exact
			 * orbit circle while matching local circular speed at `dist` so there is
			 * zero outward centrifugal standoff and the live ballistic trajectory
			 * coincides cleanly with the circular orbit before Orbit Lock engages! */
			double nx = dx / dist;
			double ny = dy / dist;
			double tx = -ny * dir;
			double ty = nx * dir;
			double v_local = bodyCircularSpeed (b, dist);

			*aim_x = b->x + nx * r_orb;
			*aim_y = b->y + ny * r_orb;
			*aim_vx = b->vx + tx * v_local;
			*aim_vy = b->vy + ty * v_local;
		}
	}
}

/* Symplectic Velocity Verlet integration step for any ORBITAL_SHIP */
static void
integrateShipVerlet (ORBITAL_SHIP *ship, double thrust_accel, double dt)
{
	double sub_dt = dt / (double)SIM_SUBSTEPS;
	double fx = cos (ship->heading) * thrust_accel;
	double fy = sin (ship->heading) * thrust_accel;
	int s;

	for (s = 0; s < SIM_SUBSTEPS; ++s)
	{
		double gx0, gy0, gx1, gy1;
		double ax0, ay0, ax1, ay1;

		Orbital_ComputeGravity (ship->x, ship->y, &gx0, &gy0);
		ax0 = gx0 + fx;
		ay0 = gy0 + fy;

		ship->x += ship->vx * sub_dt + 0.5 * ax0 * sub_dt * sub_dt;
		ship->y += ship->vy * sub_dt + 0.5 * ay0 * sub_dt * sub_dt;

		Orbital_ComputeGravity (ship->x, ship->y, &gx1, &gy1);
		ax1 = gx1 + fx;
		ay1 = gy1 + fy;

		ship->vx += 0.5 * (ax0 + ax1) * sub_dt;
		ship->vy += 0.5 * (ay0 + ay1) * sub_dt;

		resolveBodyCollisions (ship);
	}
}

/* Truly stable Precursor Orbit Lock:
 * Phase 1 (brief settle): gently trims radius & velocity onto exact circular orbit.
 * Phase 2 (settled): serene Keplerian circular orbit with ZERO continual thrusting
 * and only imperceptible attitude tracking along the orbit tangent! */
static void
stepOrbitLock (ORBITAL_SHIP *ship, double dt)
{
	const ORBITAL_BODY *b;
	double dx, dy, dist, nx, ny, tx, ty;
	double v_circ, radial_err;

	if (ship->orbit_lock_body < 1 || ship->orbit_lock_body >= OrbitalSys.num_bodies)
	{
		ship->mode = ORBITAL_MODE_MANUAL;
		ship->orbit_lock_body = -1;
		ship->orbit_settled = FALSE;
		return;
	}

	b = &OrbitalSys.bodies[ship->orbit_lock_body];
	v_circ = bodyCircularSpeed (b, b->orbit_radius);

	if (ship->orbit_settled)
	{
		/* True stable Keplerian circular orbit around (b->x, b->y) —
		 * zero continual main thruster firing or RCS spam! */
		double omega = (v_circ / b->orbit_radius) * (double)ship->orbit_dir;
		ship->orbit_angle = Orbital_WrapAngle (ship->orbit_angle + omega * dt);

		nx = cos (ship->orbit_angle);
		ny = sin (ship->orbit_angle);
		tx = -ny * (double)ship->orbit_dir;
		ty = nx * (double)ship->orbit_dir;

		ship->x = b->x + nx * b->orbit_radius;
		ship->y = b->y + ny * b->orbit_radius;
		ship->vx = b->vx + tx * v_circ;
		ship->vy = b->vy + ty * v_circ;

		ship->target_heading = atan2 (ty, tx);
		ship->heading = ship->target_heading;
		ship->ang_vel = omega;
		ship->throttle = 0.0;
		ship->rcs_cmd = 0;
		return;
	}

	/* Phase 1: Smooth brief circularization settle onto orbit_radius */
	dx = ship->x - b->x;
	dy = ship->y - b->y;
	dist = hypot (dx, dy);
	if (dist < 1e-3)
	{
		dx = b->orbit_radius;
		dy = 0.0;
		dist = b->orbit_radius;
	}

	nx = dx / dist;
	ny = dy / dist;
	tx = -ny * (double)ship->orbit_dir;
	ty = nx * (double)ship->orbit_dir;
	radial_err = b->orbit_radius - dist;

	{
		double target_vx = b->vx + tx * v_circ
				+ nx * clampd (radial_err * 2.4, -v_circ * 0.45, v_circ * 0.45);
		double target_vy = b->vy + ty * v_circ
				+ ny * clampd (radial_err * 2.4, -v_circ * 0.45, v_circ * 0.45);
		double gx, gy, cent_ax, cent_ay, corr_ax, corr_ay, corr_mag, max_corr;
		double v_err = hypot (target_vx - ship->vx, target_vy - ship->vy);

		ship->target_heading = atan2 (ty, tx);
		stepFlyByWireAttitude (ship, dt);

		Orbital_ComputeGravity (ship->x, ship->y, &gx, &gy);
		cent_ax = -nx * (v_circ * v_circ / b->orbit_radius);
		cent_ay = -ny * (v_circ * v_circ / b->orbit_radius);

		corr_ax = (target_vx - ship->vx) * 4.2 + (cent_ax - gx);
		corr_ay = (target_vy - ship->vy) * 4.2 + (cent_ay - gy);
		max_corr = ship->max_accel * 1.1;
		corr_mag = hypot (corr_ax, corr_ay);
		if (corr_mag > max_corr && corr_mag > 1e-4)
		{
			corr_ax = corr_ax * max_corr / corr_mag;
			corr_ay = corr_ay * max_corr / corr_mag;
		}

		{
			double sub_dt = dt / (double)SIM_SUBSTEPS;
			int s;
			for (s = 0; s < SIM_SUBSTEPS; ++s)
			{
				double gx0, gy0;
				Orbital_ComputeGravity (ship->x, ship->y, &gx0, &gy0);
				ship->vx += (gx0 + corr_ax) * sub_dt;
				ship->vy += (gy0 + corr_ay) * sub_dt;
				ship->x += ship->vx * sub_dt;
				ship->y += ship->vy * sub_dt;
			}
		}

		/* Light micro-adjustment visual only while actively settling */
		ship->throttle = (v_err > 14.0) ? clampd (v_err / 90.0, 0.0, 0.25) : 0.0;

		/* Once close to exact orbit line & speed, lock cleanly into serene stable orbit */
		if (fabs (radial_err) < 3.0 && v_err < 10.0)
		{
			ship->orbit_settled = TRUE;
			ship->orbit_angle = atan2 (ship->y - b->y, ship->x - b->x);
			ship->throttle = 0.0;
			ship->rcs_cmd = 0;
		}
	}
}

/* Auto-stationary Lagrange Point Lock: smoothly damps velocity to zero at L1 null
 * and holds position silently with zero continual thrusting once settled. */
static void
stepLagrangeLock (ORBITAL_SHIP *ship, double dt)
{
	const ORBITAL_LAGRANGE_PT *lp;
	double dx, dy, dist, spd;

	if (ship->lagrange_lock_idx < 0 || ship->lagrange_lock_idx >= OrbitalSys.num_lagrange)
	{
		ship->mode = ORBITAL_MODE_MANUAL;
		ship->lagrange_lock_idx = -1;
		return;
	}

	lp = &OrbitalSys.lagrange[ship->lagrange_lock_idx];
	dx = lp->x - ship->x;
	dy = lp->y - ship->y;
	dist = hypot (dx, dy);
	spd = hypot (ship->vx, ship->vy);

	stepFlyByWireAttitude (ship, dt);

	if (dist < 3.0 && spd < 3.0)
	{
		ship->x = lp->x;
		ship->y = lp->y;
		ship->vx = 0.0;
		ship->vy = 0.0;
		ship->throttle = 0.0;
		ship->rcs_cmd = 0;
		return;
	}

	/* Gentle exponential settle onto the L1 equilibrium point */
	ship->vx += (dx * 3.8 - ship->vx * 5.0) * dt;
	ship->vy += (dy * 3.8 - ship->vy * 5.0) * dt;
	ship->x += ship->vx * dt;
	ship->y += ship->vy * dt;
	ship->throttle = (spd > 15.0) ? 0.15 : 0.0;
}

/* Compute forward gravity-projected trajectory for the HUD guideline */
static void
computeTrajectoryPrediction (void)
{
	double px = OrbitalSys.flagship.x;
	double py = OrbitalSys.flagship.y;
	double pvx = OrbitalSys.flagship.vx;
	double pvy = OrbitalSys.flagship.vy;
	double step_dt = 0.09; /* 180 * 0.09 = 16.2 seconds ahead */
	int i, b_idx;

	OrbitalSys.num_predict = 0;
	OrbitalSys.predict_capture_ready = FALSE;

	if (OrbitalSys.flagship.mode == ORBITAL_MODE_LAGRANGE_LOCK
			&& hypot (pvx, pvy) < 4.0)
		return;

	/* When locked in orbit around a planet/moon, predict the true stabilized
	 * orbital path around that body instead of uncontrolled multi-body drift. */
	if (OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK
			&& OrbitalSys.flagship.orbit_lock_body >= 1
			&& OrbitalSys.flagship.orbit_lock_body < OrbitalSys.num_bodies)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[OrbitalSys.flagship.orbit_lock_body];
		double dx0 = px - b->x;
		double dy0 = py - b->y;
		double r0 = hypot (dx0, dy0);
		double ang0 = OrbitalSys.flagship.orbit_settled
				? OrbitalSys.flagship.orbit_angle
				: atan2 (dy0, dx0);
		double r_target = b->orbit_radius;
		double v_circ = bodyCircularSpeed (b, r_target);
		double omega = (v_circ / (r_target > 10.0 ? r_target : 10.0))
				* (double)OrbitalSys.flagship.orbit_dir;
		/* Cover one full orbit cleanly (or 8.6s for very slow orbits) */
		double period = (fabs (omega) > 1e-5) ? (2.0 * M_PI / fabs (omega)) : 8.6;
		double orb_dt = period / (double)ORBITAL_MAX_PREDICT_PTS;
		if (orb_dt > 0.14)
			orb_dt = 0.14;

		for (i = 0; i < ORBITAL_MAX_PREDICT_PTS; ++i)
		{
			double t = (double)(i + 1) * orb_dt;
			double blend = OrbitalSys.flagship.orbit_settled ? 1.0 : (1.0 - exp (-t * 2.5));
			double r = r0 + (r_target - r0) * blend;
			double ang = ang0 + omega * t;
			double bx = b->x + b->vx * t;
			double by = b->y + b->vy * t;

			OrbitalSys.predict[i].x = bx + cos (ang) * r;
			OrbitalSys.predict[i].y = by + sin (ang) * r;
			OrbitalSys.predict[i].in_capture_band = TRUE;
			OrbitalSys.predict[i].will_collide = FALSE;
		}
		OrbitalSys.num_predict = ORBITAL_MAX_PREDICT_PTS;
		OrbitalSys.predict_capture_ready = TRUE;
		return;
	}

	for (i = 0; i < ORBITAL_MAX_PREDICT_PTS; ++i)
	{
		double gx0, gy0, gx1, gy1;
		BOOLEAN in_band = FALSE;
		BOOLEAN collide = FALSE;

		Orbital_ComputeGravity (px, py, &gx0, &gy0);
		px += pvx * step_dt + 0.5 * gx0 * step_dt * step_dt;
		py += pvy * step_dt + 0.5 * gy0 * step_dt * step_dt;
		Orbital_ComputeGravity (px, py, &gx1, &gy1);
		pvx += 0.5 * (gx0 + gx1) * step_dt;
		pvy += 0.5 * (gy0 + gy1) * step_dt;

		for (b_idx = 0; b_idx < OrbitalSys.num_bodies; ++b_idx)
		{
			const ORBITAL_BODY *b = &OrbitalSys.bodies[b_idx];
			double t_ahead = (double)(i + 1) * step_dt;
			double bx = b->x + b->vx * t_ahead;
			double by = b->y + b->vy * t_ahead;
			double dx = px - bx;
			double dy = py - by;
			double d = hypot (dx, dy);

			if (d < b->surf_radius + 8.0)
			{
				collide = TRUE;
				break;
			}
			if (b_idx >= 1 && fabs (d - b->orbit_radius) <= b->orbit_radius * 0.16)
			{
				double v_circ = bodyCircularSpeed (b, d);
				double nx = dx / d;
				double ny = dy / d;
				double rvx = pvx - b->vx;
				double rvy = pvy - b->vy;
				double v_rad = rvx * nx + rvy * ny;
				double v_tan = -rvx * ny + rvy * nx;
				if (fabs (v_rad) <= v_circ * 0.22
						&& fabs (v_tan) >= v_circ * 0.78
						&& fabs (v_tan) <= v_circ * 1.24)
				{
					in_band = TRUE;
					if (i < 16)
						OrbitalSys.predict_capture_ready = TRUE;
				}
			}
		}

		OrbitalSys.predict[OrbitalSys.num_predict].x = px;
		OrbitalSys.predict[OrbitalSys.num_predict].y = py;
		OrbitalSys.predict[OrbitalSys.num_predict].in_capture_band = in_band;
		OrbitalSys.predict[OrbitalSys.num_predict].will_collide = collide;
		OrbitalSys.num_predict++;

		if (collide)
			break;
	}
}

void
Orbital_AttachBodyTexture (int body_index, PLANET_ORBIT orbit_tex, SIZE diam)
{
	if (body_index < 1 || body_index >= OrbitalSys.num_bodies)
		return;

	if (OrbitalSys.bodies[body_index].owns_orbit_tex)
	{
		DestroyOrbitStruct (&OrbitalSys.bodies[body_index].desc_copy.orbit,
				OrbitalSys.bodies[body_index].moon_diam);
	}
	OrbitalSys.bodies[body_index].desc_copy.orbit = orbit_tex;
	OrbitalSys.bodies[body_index].moon_diam = diam;
	OrbitalSys.bodies[body_index].owns_orbit_tex = TRUE;
}

void
Orbital_InitSystem (BOOLEAN reentry)
{
	COUNT p_idx, m_idx;
	ORBITAL_BODY *sun;
	SYSTEM_INFO sys_info;
	BYTE star_type = STAR_TYPE (CurStarDescPtr->Type);
	BYTE star_color = STAR_COLOR (CurStarDescPtr->Type);

	/* Release any owned moon textures from a prior init */
	Orbital_FreeSystem ();

	memset (&OrbitalSys.bodies, 0, sizeof (OrbitalSys.bodies));
	OrbitalSys.num_bodies = 0;
	OrbitalSys.num_lagrange = 0;
	OrbitalSys.star_ptr = CurStarDescPtr;
	if (!reentry)
		OrbitalSys.sim_time = 0.0;
	OrbitalSys.fuel_accum = 0.0;
	OrbitalSys.scoop_active = FALSE;
	OrbitalSys.scoop_rate = 0.0;
	Orbital_ClearNpcs ();

	/* 0. Star at origin (0, 0) */
	sun = &OrbitalSys.bodies[OrbitalSys.num_bodies++];
	sun->kind = ORBITAL_BODY_STAR;
	sun->index = 0;
	sun->parent_index = -1;
	sun->planet_idx = -1;
	sun->moon_idx = -1;
	sun->x = 0.0;
	sun->y = 0.0;
	sun->orbit_dist = 0.0;
	switch (star_type)
	{
		case SUPER_GIANT_STAR:
			sun->surf_radius = 340.0;
			sun->mu = 1.1e8;
			break;
		case GIANT_STAR:
			sun->surf_radius = 275.0;
			sun->mu = 8.0e7;
			break;
		case DWARF_STAR:
		default:
			sun->surf_radius = 215.0;
			sun->mu = 5.5e7;
			break;
	}
	if (star_color == BLUE_BODY || star_color == WHITE_BODY)
		sun->mu *= 1.15;
	else if (star_color == RED_BODY)
		sun->mu *= 0.85;

	sun->orbit_radius = sun->surf_radius * 2.2;
	sun->orbit_min = sun->surf_radius * 1.7;
	sun->orbit_max = sun->surf_radius * 2.8;
	sun->softening = sun->surf_radius * 0.45;
	sun->fill_color = starFillColor (star_color);
	sun->orbit_color = sun->fill_color;
	sun->pLiveDesc = &pSolarSysState->SunDesc[0];
	sun->desc_copy = pSolarSysState->SunDesc[0];
	snprintf (sun->label, sizeof (sun->label), "STAR");

	/* 1. Planets and their moons (spacious enough for clear moon orbits!) */
	for (p_idx = 0; p_idx < pSolarSysState->SunDesc[0].NumPlanets
			&& OrbitalSys.num_bodies < ORBITAL_MAX_BODIES; ++p_idx)
	{
		PLANET_DESC *pDesc = &pSolarSysState->PlanetDesc[p_idx];
		ORBITAL_BODY *pb = &OrbitalSys.bodies[OrbitalSys.num_bodies++];
		int planet_body_idx = pb - OrbitalSys.bodies;
		double p_rad_stat = 65.0;
		double p_grav_stat = 80.0;

		pb->kind = ORBITAL_BODY_PLANET;
		pb->index = planet_body_idx;
		pb->parent_index = 0;
		pb->planet_idx = (int)p_idx;
		pb->moon_idx = -1;
		pb->x = (double)pDesc->location.x * ORBITAL_WORLD_SCALE;
		pb->y = (double)pDesc->location.y * ORBITAL_WORLD_SCALE;
		pb->vx = 0.0;
		pb->vy = 0.0;
		pb->orbit_dist = (double)pDesc->radius * ORBITAL_WORLD_SCALE;
		pb->base_angle = atan2 (pb->y, pb->x);
		pb->orb_omega = (pDesc->orb_speed != 0.0)
				? clampd (pDesc->orb_speed * (M_PI / 32.0) * 0.035, -0.04, 0.04)
				: (0.03 / pow ((double)pDesc->radius / 512.0 > 0.4 ? (double)pDesc->radius / 512.0 : 0.4, 1.5));
		pb->is_special = Orbital_IsSpecialStation (pDesc->data_index);
		pb->is_shielded = Orbital_IsShieldedPlanet (pDesc->data_index);
		pb->orbit_color = pDesc->temp_color;
		pb->fill_color = planetFillColor (pDesc);
		pb->pLiveDesc = pDesc;
		pb->desc_copy = *pDesc;
		memset (&pb->desc_copy.orbit, 0, sizeof (pb->desc_copy.orbit));
		pb->owns_orbit_tex = FALSE;
		if (pb->is_special)
			pb->special_frame_idx = specialFrameForDataIndex (pDesc->data_index);

		if (!pb->is_special)
		{
			DoPlanetaryAnalysis (&sys_info, pDesc);
			p_rad_stat = (double)sys_info.PlanetInfo.PlanetRadius;
			p_grav_stat = (double)CalcGravity (&sys_info.PlanetInfo);
			pb->is_gas_giant = (BOOLEAN)(
					PLANSIZE (sys_info.PlanetInfo.PlanDataPtr->Type) == GAS_GIANT);
		}

		/* Colossal worlds towering 7x-11x larger than the Flagship with calm orbits */
		if (pb->is_gas_giant)
		{
			pb->surf_radius = clampd (94.0 + p_rad_stat * 0.020, 96.0, 114.0);
			pb->mu = clampd (1.8e6 + p_grav_stat * 6800.0, 2.0e6, 3.8e6);
		}
		else if (pb->is_special)
		{
			pb->surf_radius = 40.0;
			pb->mu = 5.5e5;
		}
		else
		{
			pb->surf_radius = clampd (66.0 + p_rad_stat * 0.30, 68.0, 88.0);
			pb->mu = clampd (7.5e5 + p_grav_stat * 5200.0, 7.5e5, 1.8e6);
		}

		pb->orbit_radius = pb->surf_radius * (pb->is_gas_giant ? 1.66 : 1.76);
		pb->orbit_min = pb->surf_radius * 1.32;
		pb->orbit_max = pb->surf_radius * 2.45;
		pb->softening = pb->surf_radius * 0.48;

		if (p_idx < 16)
			snprintf (pb->label, sizeof (pb->label), "PLANET %s", RomanNumerals[p_idx]);
		else
			snprintf (pb->label, sizeof (pb->label), "PLANET %u", (unsigned)(p_idx + 1));

		if (pDesc->NumPlanets > 0)
		{
			generateMoonsForPlanet (pSolarSysState, pDesc);

			for (m_idx = 0; m_idx < pDesc->NumPlanets
					&& OrbitalSys.num_bodies < ORBITAL_MAX_BODIES; ++m_idx)
			{
				PLANET_DESC *mDesc = &pSolarSysState->MoonDesc[m_idx];
				ORBITAL_BODY *mb = &OrbitalSys.bodies[OrbitalSys.num_bodies++];
				int moon_body_idx = mb - OrbitalSys.bodies;
				double moon_angle;
				double moon_dist;

				mb->kind = ORBITAL_BODY_MOON;
				mb->index = moon_body_idx;
				mb->parent_index = planet_body_idx;
				mb->planet_idx = (int)p_idx;
				mb->moon_idx = (int)m_idx;
				mb->is_special = Orbital_IsSpecialStation (mDesc->data_index);
				mb->is_shielded = Orbital_IsShieldedPlanet (mDesc->data_index);
				mb->orbit_color = pDesc->temp_color;
				mb->fill_color = planetFillColor (mDesc);
				mb->pLiveDesc = NULL;
				mb->desc_copy = *mDesc;
				memset (&mb->desc_copy.orbit, 0, sizeof (mb->desc_copy.orbit));
				mb->owns_orbit_tex = FALSE;

				if (mDesc->location.x != 0 || mDesc->location.y != 0)
					moon_angle = atan2 ((double)mDesc->location.y, (double)mDesc->location.x);
				else
					moon_angle = ((double)mDesc->angle / (double)FULL_CIRCLE) * 2.0 * M_PI;

				/* Expansive moon spacing around giant planets so moon systems breathe */
				moon_dist = pb->orbit_max + 220.0 + (double)m_idx * 260.0;
				mb->orbit_dist = moon_dist;
				mb->base_angle = moon_angle;
				mb->orb_omega = (mDesc->orb_speed != 0.0)
						? clampd (mDesc->orb_speed * (M_PI / 32.0) * 0.035, -0.10, 0.10)
						: (0.08 / (1.0 + (double)m_idx * 0.45));
				mb->x = pb->x + cos (moon_angle) * moon_dist;
				mb->y = pb->y + sin (moon_angle) * moon_dist;
				mb->vx = 0.0;
				mb->vy = 0.0;

				if (mb->is_special)
				{
					mb->surf_radius = 32.0;
					mb->mu = 2.6e5;
					mb->special_frame_idx = specialFrameForDataIndex (mDesc->data_index);
					if (mDesc->data_index == PRECURSOR_STARBASE)
						snprintf (mb->label, sizeof (mb->label), "STARBASE");
					else if (mDesc->data_index == SA_MATRA)
						snprintf (mb->label, sizeof (mb->label), "SA-MATRA");
					else if (mDesc->data_index == DESTROYED_STARBASE)
						snprintf (mb->label, sizeof (mb->label), "RUINED BASE");
					else
						snprintf (mb->label, sizeof (mb->label), "STATION %c",
								(char)('A' + m_idx));
				}
				else
				{
					double m_rad = 28.0;
					double m_grav = 25.0;
					DoPlanetaryAnalysis (&sys_info, mDesc);
					m_rad = (double)sys_info.PlanetInfo.PlanetRadius;
					m_grav = (double)CalcGravity (&sys_info.PlanetInfo);
					mb->surf_radius = clampd (28.0 + m_rad * 0.22, 28.0, 44.0);
					mb->mu = clampd (2.0e5 + m_grav * 3600.0, 2.0e5, 5.2e5);
					if (p_idx < 16)
						snprintf (mb->label, sizeof (mb->label), "%s-%c",
								RomanNumerals[p_idx], (char)('a' + m_idx));
					else
						snprintf (mb->label, sizeof (mb->label), "%u-%c",
								(unsigned)(p_idx + 1), (char)('a' + m_idx));
				}

				mb->orbit_radius = mb->surf_radius * 1.95;
				mb->orbit_min = mb->surf_radius * 1.38;
				mb->orbit_max = mb->surf_radius * 2.85;
				mb->softening = mb->surf_radius * 0.50;
			}
		}
	}

	computeLagrangeNulls ();

	if (reentry && OrbitalSys.saved_valid && OrbitalSys.saved_star == CurStarDescPtr)
	{
		OrbitalSys.flagship = OrbitalSys.saved_flagship;
		OrbitalSys.selected_target = OrbitalSys.saved_selected_target;
		if (OrbitalSys.selected_target >= OrbitalSys.num_bodies)
			OrbitalSys.selected_target = (OrbitalSys.num_bodies > 1) ? 1 : ORBITAL_TARGET_RIM;
	}
	else
	{
		memset (&OrbitalSys.flagship, 0, sizeof (OrbitalSys.flagship));
		OrbitalSys.flagship.x = (double)GLOBAL (ip_location.x) * ORBITAL_WORLD_SCALE;
		OrbitalSys.flagship.y = (double)GLOBAL (ip_location.y) * ORBITAL_WORLD_SCALE;

		{
			double r = hypot (OrbitalSys.flagship.x, OrbitalSys.flagship.y);
			if (r < 500.0 || r > ORBITAL_SYSTEM_RADIUS * 0.94)
			{
				OrbitalSys.flagship.x = 0.0;
				OrbitalSys.flagship.y = ORBITAL_SYSTEM_RADIUS * 0.85;
			}
		}

		OrbitalSys.flagship.heading = atan2 (-OrbitalSys.flagship.y, -OrbitalSys.flagship.x);
		OrbitalSys.flagship.target_heading = OrbitalSys.flagship.heading;
		OrbitalSys.flagship.vx = cos (OrbitalSys.flagship.heading) * 260.0;
		OrbitalSys.flagship.vy = sin (OrbitalSys.flagship.heading) * 260.0;
		OrbitalSys.flagship.mode = ORBITAL_MODE_MANUAL;
		OrbitalSys.flagship.orbit_lock_body = -1;
		OrbitalSys.flagship.orbit_settled = FALSE;
		OrbitalSys.flagship.orbit_dir = 1;
		OrbitalSys.flagship.lagrange_lock_idx = -1;
		OrbitalSys.flagship.autopilot_target = ORBITAL_TARGET_NONE;
		OrbitalSys.flagship.manual_idle_time = 0.0;
		OrbitalSys.flagship.assist_body = -1;
		OrbitalSys.flagship.assist_flash_timer = 0.0;
		OrbitalSys.flagship.assist_active = FALSE;

		OrbitalSys.selected_target = (OrbitalSys.num_bodies > 1) ? 1 : ORBITAL_TARGET_RIM;
	}

	Orbital_UpdateFlagshipCharacteristics ();

	pSolarSysState->pBaseDesc = pSolarSysState->PlanetDesc;
	pSolarSysState->pOrbitalDesc = NULL;
	pSolarSysState->SunDesc[0].radius = MAX_ZOOM_RADIUS;

	OrbitalSys.initialized = TRUE;
	computeTrajectoryPrediction ();
}

void
Orbital_ResetSavedState (void)
{
	OrbitalSys.saved_valid = FALSE;
	OrbitalSys.saved_star = NULL;
	OrbitalSys.exit_orbit_and_cycle = FALSE;
}

void
Orbital_SaveStateForTransition (void)
{
	if (!OrbitalSys.initialized)
		return;
	OrbitalSys.saved_valid = TRUE;
	OrbitalSys.saved_star = OrbitalSys.star_ptr;
	OrbitalSys.saved_flagship = OrbitalSys.flagship;
	OrbitalSys.saved_selected_target = OrbitalSys.selected_target;
}

void
Orbital_FreeSystem (void)
{
	int i;
	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		if (OrbitalSys.bodies[i].cached_frame)
		{
			DestroyDrawable (ReleaseDrawable (OrbitalSys.bodies[i].cached_frame));
			OrbitalSys.bodies[i].cached_frame = 0;
		}
		if (OrbitalSys.bodies[i].cached_overlay)
		{
			DestroyDrawable (ReleaseDrawable (OrbitalSys.bodies[i].cached_overlay));
			OrbitalSys.bodies[i].cached_overlay = 0;
		}
		OrbitalSys.bodies[i].cached_diam = 0;
		if (OrbitalSys.bodies[i].owns_orbit_tex)
		{
			DestroyOrbitStruct (&OrbitalSys.bodies[i].desc_copy.orbit,
					OrbitalSys.bodies[i].moon_diam);
			OrbitalSys.bodies[i].owns_orbit_tex = FALSE;
		}
	}
	OrbitalSys.initialized = FALSE;
	Orbital_ClearNpcs ();
}

void
Orbital_StepBodies (double dt)
{
	int i;

	if (!OrbitalSys.initialized || dt <= 0.0)
		return;

	if (!optOrbitingPlanets)
	{
		for (i = 0; i < OrbitalSys.num_bodies; ++i)
		{
			OrbitalSys.bodies[i].vx = 0.0;
			OrbitalSys.bodies[i].vy = 0.0;
		}
		return;
	}

	OrbitalSys.sim_time += dt;

	{
		BOOLEAN use_calendar = (BOOLEAN)(GLOBAL (GameClock.day_in_ticks) > 0);
		double days = use_calendar ? (double)daysElapsed () : 0.0;
		double rad_per_uqm = (2.0 * M_PI) / (double)FULL_CIRCLE;

		for (i = 1; i < OrbitalSys.num_bodies; ++i)
		{
			ORBITAL_BODY *b = &OrbitalSys.bodies[i];
			double old_x, old_y, ang;

			if (b->kind != ORBITAL_BODY_PLANET)
				continue;

			old_x = b->x;
			old_y = b->y;
			if (use_calendar && b->desc_copy.orb_speed != 0.0)
				ang = b->base_angle + days * b->desc_copy.orb_speed * rad_per_uqm;
			else
				ang = b->base_angle + OrbitalSys.sim_time * b->orb_omega;
			b->x = cos (ang) * b->orbit_dist;
			b->y = sin (ang) * b->orbit_dist;
			b->vx = (b->x - old_x) / dt;
			b->vy = (b->y - old_y) / dt;

			if (b->pLiveDesc)
			{
				b->pLiveDesc->location.x = (COORD)(b->x / ORBITAL_WORLD_SCALE);
				b->pLiveDesc->location.y = (COORD)(b->y / ORBITAL_WORLD_SCALE);
			}
		}

		for (i = 1; i < OrbitalSys.num_bodies; ++i)
		{
			ORBITAL_BODY *b = &OrbitalSys.bodies[i];
			const ORBITAL_BODY *p;
			double old_x, old_y, ang;

			if (b->kind != ORBITAL_BODY_MOON || b->parent_index < 1)
				continue;

			p = &OrbitalSys.bodies[b->parent_index];
			old_x = b->x;
			old_y = b->y;
			if (use_calendar && b->desc_copy.orb_speed != 0.0)
				ang = b->base_angle + days * b->desc_copy.orb_speed * rad_per_uqm;
			else
				ang = b->base_angle + OrbitalSys.sim_time * b->orb_omega;
			b->x = p->x + cos (ang) * b->orbit_dist;
			b->y = p->y + sin (ang) * b->orbit_dist;
			b->vx = (b->x - old_x) / dt;
			b->vy = (b->y - old_y) / dt;
		}
	}

	computeLagrangeNulls ();
}

void
Orbital_StepFlagship (double dt,
		BOOLEAN turn_left, BOOLEAN turn_right,
		BOOLEAN thrust_up, BOOLEAN brake_down)
{
	ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double thrust_accel = 0.0;
	double gx, gy;
	int i;

	if (!OrbitalSys.initialized)
		return;

	Orbital_StepBodies (dt);
	Orbital_UpdateFlagshipCharacteristics ();

	if (fs->bounce_timer > 0.0)
	{
		fs->bounce_timer -= dt;
		if (fs->bounce_timer < 0.0)
			fs->bounce_timer = 0.0;
	}

	/* Track manual directional key inactivity for hands-off orbit insertion assist */
	if (turn_left || turn_right || thrust_up || brake_down)
	{
		fs->manual_idle_time = 0.0;
		fs->assist_body = -1;
		fs->assist_flash_timer = 0.0;
		fs->assist_active = FALSE;
	}
	else if (fs->mode == ORBITAL_MODE_MANUAL)
	{
		fs->manual_idle_time += dt;
	}
	else
	{
		fs->manual_idle_time = 0.0;
		fs->assist_body = -1;
		fs->assist_flash_timer = 0.0;
		fs->assist_active = FALSE;
	}

	/* Any manual flight key cancels Autopilot immediately */
	if ((turn_left || turn_right || thrust_up || brake_down)
			&& fs->mode == ORBITAL_MODE_AUTOPILOT)
	{
		fs->mode = ORBITAL_MODE_MANUAL;
		fs->autopilot_target = ORBITAL_TARGET_NONE;
	}

	/* Thrusting or braking breaks Orbit Lock or Lagrange Lock cleanly */
	if ((thrust_up || brake_down)
			&& (fs->mode == ORBITAL_MODE_ORBIT_LOCK
			|| fs->mode == ORBITAL_MODE_LAGRANGE_LOCK))
	{
		fs->mode = ORBITAL_MODE_MANUAL;
		fs->orbit_lock_body = -1;
		fs->orbit_settled = FALSE;
		fs->lagrange_lock_idx = -1;
	}

	fs->throttle = 0.0;
	fs->rcs_cmd = 0;
	fs->retro_rcs_firing = FALSE;
	fs->retro_holding = FALSE;
	if (!brake_down)
		fs->brake_hold_time = 0.0;

	/* 1. Mode execution */
	if (fs->mode == ORBITAL_MODE_ORBIT_LOCK)
	{
		stepOrbitLock (fs, dt);
	}
	else if (fs->mode == ORBITAL_MODE_LAGRANGE_LOCK)
	{
		double sweep_rate = shipHeadingSweepRate (fs);
		if (turn_left)
			fs->target_heading = Orbital_WrapAngle (fs->target_heading - sweep_rate * dt);
		if (turn_right)
			fs->target_heading = Orbital_WrapAngle (fs->target_heading + sweep_rate * dt);
		stepLagrangeLock (fs, dt);
	}
	else if (fs->mode == ORBITAL_MODE_AUTOPILOT)
	{
		double auto_throttle = 0.0;

		if (fs->autopilot_target == ORBITAL_TARGET_RIM)
		{
			double r = hypot (fs->x, fs->y);
			double rx = (r > 1.0) ? (fs->x / r) : 0.0;
			double ry = (r > 1.0) ? (fs->y / r) : 1.0;
			double rim_x = rx * (ORBITAL_SYSTEM_RADIUS * 1.15);
			double rim_y = ry * (ORBITAL_SYSTEM_RADIUS * 1.15);
			computeAutopilotCommand (fs, rim_x, rim_y, rx * 280.0, ry * 280.0,
					-1, dt, &auto_throttle);
		}
		else if (fs->autopilot_target >= 1 && fs->autopilot_target < OrbitalSys.num_bodies)
		{
			const ORBITAL_BODY *tb = &OrbitalSys.bodies[fs->autopilot_target];
			int lock_dir = 1;
			if (checkOrbitLockCandidate (fs, fs->autopilot_target, &lock_dir)
					== fs->autopilot_target)
			{
				fs->mode = ORBITAL_MODE_ORBIT_LOCK;
				fs->orbit_lock_body = fs->autopilot_target;
				fs->orbit_settled = FALSE;
				fs->orbit_dir = lock_dir;
				fs->autopilot_target = ORBITAL_TARGET_NONE;
				stepOrbitLock (fs, dt);
			}
			else
			{
				double aim_x, aim_y, aim_vx, aim_vy;
				computeOrbitInsertionPoint (fs, tb, &aim_x, &aim_y, &aim_vx, &aim_vy);
				computeAutopilotCommand (fs, aim_x, aim_y, aim_vx, aim_vy,
						fs->autopilot_target, dt, &auto_throttle);
			}
		}
		else
		{
			fs->mode = ORBITAL_MODE_MANUAL;
			fs->autopilot_target = ORBITAL_TARGET_NONE;
		}

		if (fs->mode == ORBITAL_MODE_AUTOPILOT)
		{
			stepFlyByWireAttitude (fs, dt);
			fs->throttle = auto_throttle;
		}
	}
	else
	{
		if (brake_down)
		{
			double speed = hypot (fs->vx, fs->vy);
			double sweep_rate = shipHeadingSweepRate (fs);
			fs->brake_hold_time += dt;
			fs->mode = ORBITAL_MODE_RETRO_BRAKE;

			if (fs->brake_hold_time < BRAKE_FLIP_HOLD_TIME
					&& speed > 12.0 && speed <= RETRO_JET_MAX_SPEED)
			{
				/* Short tap of Down: fire forward-facing retro jets to gently shed speed
				 * WITHOUT flipping the ship around (allow steering if Left/Right held). */
				double retro_a = fs->max_accel * RETRO_JET_ACCEL_RATIO;
				double dv = retro_a * dt;
				if (turn_left)
					fs->target_heading = Orbital_WrapAngle (fs->target_heading - sweep_rate * dt);
				if (turn_right)
					fs->target_heading = Orbital_WrapAngle (fs->target_heading + sweep_rate * dt);
				stepFlyByWireAttitude (fs, dt);

				fs->retro_rcs_firing = TRUE;
				if (speed <= dv)
				{
					fs->vx = 0.0;
					fs->vy = 0.0;
				}
				else
				{
					fs->vx -= (fs->vx / speed) * dv;
					fs->vy -= (fs->vy / speed) * dv;
				}
			}
			else if (speed > 12.0)
			{
				/* Sustained hold of Down: flip 180 deg retrograde and fire main thrusters */
				double desired_retro = atan2 (-fs->vy, -fs->vx);
				double slew_err = Orbital_WrapAngle (desired_retro - fs->target_heading);
				double max_slew = sweep_rate * dt;
				double align_err;

				fs->target_heading = Orbital_WrapAngle (
						fs->target_heading + clampd (slew_err, -max_slew, max_slew));
				stepFlyByWireAttitude (fs, dt);
				align_err = fabs (Orbital_WrapAngle (desired_retro - fs->heading));
				if (align_err < RETRO_ALIGN_TOL)
				{
					fs->throttle = clampd (speed / (fs->max_accel * 0.25), 0.15, 1.0);
				}
			}
			else
			{
				double drift_x, drift_y, drift_mag;
				Orbital_ComputeGravity (fs->x, fs->y, &gx, &gy);
				drift_x = -gx - fs->vx * 5.0;
				drift_y = -gy - fs->vy * 5.0;
				drift_mag = hypot (drift_x, drift_y);
				fs->retro_holding = TRUE;

				stepFlyByWireAttitude (fs, dt);

				if (speed > 4.0 || hypot (gx, gy) > 25.0)
				{
					double align_err;
					fs->target_heading = atan2 (drift_y, drift_x);
					align_err = fabs (Orbital_WrapAngle (fs->target_heading - fs->heading));
					if (align_err < 0.45)
						fs->throttle = clampd (drift_mag / fs->max_accel, 0.0, 0.65);
				}
				else
				{
					fs->vx *= 0.80;
					fs->vy *= 0.80;
					fs->vx -= gx * dt;
					fs->vy -= gy * dt;
				}
			}
		}
		else
		{
			double sweep_rate = shipHeadingSweepRate (fs);

			fs->mode = ORBITAL_MODE_MANUAL;

			if (turn_left)
				fs->target_heading = Orbital_WrapAngle (fs->target_heading - sweep_rate * dt);
			if (turn_right)
				fs->target_heading = Orbital_WrapAngle (fs->target_heading + sweep_rate * dt);

			if (thrust_up)
				fs->throttle = 1.0;

			/* When coasting manually, check auto Orbit Lock, hands-off Orbit Assist
			 * (after 3s of no directional keys + 3 highlight flashes), and Lagrange Lock */
			if (!thrust_up && !brake_down)
			{
				int lock_dir = 1;
				int filter_body = fs->assist_active ? fs->assist_body : -1;
				int cand = checkOrbitLockCandidate (fs, filter_body, &lock_dir);
				if (cand >= 1)
				{
					fs->mode = ORBITAL_MODE_ORBIT_LOCK;
					fs->orbit_lock_body = cand;
					fs->orbit_settled = FALSE;
					fs->orbit_dir = lock_dir;
					fs->autopilot_target = ORBITAL_TARGET_NONE;
					fs->assist_body = -1;
					fs->assist_flash_timer = 0.0;
					fs->assist_active = FALSE;
					OrbitalSys.selected_target = cand;
				}
				else if (fs->assist_active
						&& fs->assist_body >= 1
						&& fs->assist_body < OrbitalSys.num_bodies)
				{
					const ORBITAL_BODY *ab = &OrbitalSys.bodies[fs->assist_body];
					double d_ab = hypot (fs->x - ab->x, fs->y - ab->y);
					double max_keep = (ab->orbit_max * 9.0 > 1800.0)
							? (ab->orbit_max * 9.0) : 1800.0;
					if (d_ab > max_keep)
					{
						fs->assist_body = -1;
						fs->assist_flash_timer = 0.0;
						fs->assist_active = FALSE;
					}
					else
					{
						double aim_x, aim_y, aim_vx, aim_vy, assist_thr = 0.0;
						computeOrbitInsertionPoint (fs, ab, &aim_x, &aim_y, &aim_vx, &aim_vy);
						computeAutopilotCommand (fs, aim_x, aim_y, aim_vx, aim_vy,
								fs->assist_body, dt, &assist_thr);
						/* Gentle micro-adjustment thrust cap for smooth orbit insertion */
						if (assist_thr > 0.48)
							assist_thr = 0.48;
						fs->throttle = assist_thr;
					}
				}
				else
				{
					int lp_idx = checkLagrangeLockCandidate (fs);
					if (lp_idx >= 0)
					{
						fs->mode = ORBITAL_MODE_LAGRANGE_LOCK;
						fs->lagrange_lock_idx = lp_idx;
						fs->autopilot_target = ORBITAL_TARGET_NONE;
						fs->assist_body = -1;
						fs->assist_flash_timer = 0.0;
						fs->assist_active = FALSE;
					}
					else if (fs->manual_idle_time >= ASSIST_IDLE_DELAY)
					{
						int acand = findOrbitAssistCandidate (fs);
						if (acand >= 1)
						{
							if (acand != fs->assist_body)
							{
								fs->assist_body = acand;
								fs->assist_flash_timer = 0.0;
								fs->assist_active = FALSE;
							}
							else
							{
								fs->assist_flash_timer += dt;
								if (fs->assist_flash_timer >= ASSIST_FLASH_DURATION)
									fs->assist_active = TRUE;
							}
						}
						else
						{
							fs->assist_body = -1;
							fs->assist_flash_timer = 0.0;
							fs->assist_active = FALSE;
						}
					}
				}
			}

			if (fs->mode == ORBITAL_MODE_MANUAL)
				stepFlyByWireAttitude (fs, dt);
		}
	}

	/* 2. Fuel consumption & passive solar-wind matter scoops */
	{
		double effective_accel = fs->max_accel;
		double r_star = hypot (fs->x, fs->y);
		DWORD max_fuel = GetFuelTankCapacity ();

		if (!optInfiniteFuel && GLOBAL_SIS (FuelOnBoard) == 0 && fs->throttle > 0.0)
			effective_accel *= EMERGENCY_THRUST_RATIO;

		thrust_accel = fs->throttle * effective_accel;

		if (!optInfiniteFuel && fs->throttle > 0.0 && GLOBAL_SIS (FuelOnBoard) > 0)
			OrbitalSys.fuel_accum -= fs->throttle * FUEL_BURN_RATE_PER_SEC * dt;

		if (!optInfiniteFuel && GLOBAL_SIS (FuelOnBoard) < max_fuel)
		{
			double wind_factor = 1.0 / (1.0 + (r_star / 950.0) * (r_star / 950.0));
			double rate = SCOOP_BASE_RATE + SCOOP_SOLAR_BONUS * wind_factor;
			if (fs->throttle > 0.5)
				rate *= 0.4;
			OrbitalSys.scoop_active = TRUE;
			OrbitalSys.scoop_rate = rate;
			OrbitalSys.fuel_accum += rate * dt;
		}
		else
		{
			OrbitalSys.scoop_active = FALSE;
			OrbitalSys.scoop_rate = 0.0;
		}

		if (fabs (OrbitalSys.fuel_accum) >= 1.0)
		{
			SDWORD delta = (SDWORD)OrbitalSys.fuel_accum;
			OrbitalSys.fuel_accum -= (double)delta;

			if (delta < 0 && (DWORD)(-delta) > GLOBAL_SIS (FuelOnBoard))
				delta = -(SDWORD)GLOBAL_SIS (FuelOnBoard);
			if (delta > 0 && GLOBAL_SIS (FuelOnBoard) + (DWORD)delta > max_fuel)
				delta = (SDWORD)(max_fuel - GLOBAL_SIS (FuelOnBoard));

			if (delta != 0)
				DeltaSISGauges (0, delta, 0);
		}
	}

	/* 3. Integrate position & velocity (when not in Orbit Lock or Lagrange Lock) */
	if (fs->mode != ORBITAL_MODE_ORBIT_LOCK
			&& fs->mode != ORBITAL_MODE_LAGRANGE_LOCK)
	{
		integrateShipVerlet (fs, thrust_accel, dt);
	}

	/* 4. Update nearest body, Jump Available status, and UQM globals */
	OrbitalSys.nearest_body = 0;
	OrbitalSys.nearest_dist = 1e9;
	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		double d = hypot (fs->x - OrbitalSys.bodies[i].x,
				fs->y - OrbitalSys.bodies[i].y);
		if (d < OrbitalSys.nearest_dist)
		{
			OrbitalSys.nearest_dist = d;
			OrbitalSys.nearest_body = i;
		}
	}

	Orbital_ComputeGravity (fs->x, fs->y, &gx, &gy);
	OrbitalSys.local_grav_mag = hypot (gx, gy);
	{
		double r_sys = hypot (fs->x, fs->y);
		OrbitalSys.jump_available = (BOOLEAN)(
				fs->mode == ORBITAL_MODE_LAGRANGE_LOCK
				|| OrbitalSys.local_grav_mag < JUMP_GRAV_THRESHOLD
				|| r_sys > ORBITAL_SYSTEM_RADIUS * 0.92);

		if (r_sys > ORBITAL_SYSTEM_RADIUS * 1.02)
		{
			GLOBAL (CurrentActivity) |= END_INTERPLANETARY;
		}
	}

	GLOBAL (ip_location.x) = (COORD)clampd (
			fs->x / ORBITAL_WORLD_SCALE, -MAX_ZOOM_RADIUS, MAX_ZOOM_RADIUS);
	GLOBAL (ip_location.y) = (COORD)clampd (
			fs->y / ORBITAL_WORLD_SCALE, -MAX_ZOOM_RADIUS, MAX_ZOOM_RADIUS);
	{
		double norm_ang = fs->heading + M_PI / 2.0;
		int facing;
		while (norm_ang < 0.0) norm_ang += 2.0 * M_PI;
		while (norm_ang >= 2.0 * M_PI) norm_ang -= 2.0 * M_PI;
		facing = (int)floor ((norm_ang / (2.0 * M_PI)) * 16.0 + 0.5) & 15;
		GLOBAL (ShipFacing) = (BYTE)(facing + 1);
		if (GLOBAL (ShipStamp.frame))
			GLOBAL (ShipStamp.frame) = SetAbsFrameIndex (GLOBAL (ShipStamp.frame), facing);
	}

	computeTrajectoryPrediction ();
}

void
Orbital_CycleTarget (int direction)
{
	int count = OrbitalSys.num_bodies - 1;
	int cur = OrbitalSys.selected_target;

	if (cur == ORBITAL_TARGET_NONE)
	{
		int locked = Orbital_GetLockedBody ();
		if (locked >= 1)
			cur = locked;
	}

	if (count <= 0)
	{
		OrbitalSys.selected_target = ORBITAL_TARGET_RIM;
		return;
	}

	if (direction >= 0)
	{
		if (cur == ORBITAL_TARGET_NONE || cur == ORBITAL_TARGET_RIM)
			OrbitalSys.selected_target = 1;
		else if (cur + 1 < OrbitalSys.num_bodies)
			OrbitalSys.selected_target = cur + 1;
		else
			OrbitalSys.selected_target = ORBITAL_TARGET_RIM;
	}
	else
	{
		if (cur == ORBITAL_TARGET_NONE || cur == 1)
			OrbitalSys.selected_target = ORBITAL_TARGET_RIM;
		else if (cur == ORBITAL_TARGET_RIM)
			OrbitalSys.selected_target = OrbitalSys.num_bodies - 1;
		else
			OrbitalSys.selected_target = cur - 1;
	}
}

void
Orbital_SetTarget (int body_index, BOOLEAN engage_autopilot)
{
	if (body_index == ORBITAL_TARGET_RIM
			|| (body_index >= 1 && body_index < OrbitalSys.num_bodies))
	{
		OrbitalSys.selected_target = body_index;
		if (engage_autopilot)
			Orbital_EngageAutopilot ();
	}
}

void
Orbital_EngageAutopilot (void)
{
	if (OrbitalSys.selected_target == ORBITAL_TARGET_NONE)
		return;
	if (OrbitalSys.selected_target == OrbitalSys.flagship.orbit_lock_body
			&& OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK)
		return;

	OrbitalSys.flagship.orbit_lock_body = -1;
	OrbitalSys.flagship.orbit_settled = FALSE;
	OrbitalSys.flagship.lagrange_lock_idx = -1;
	OrbitalSys.flagship.autopilot_target = OrbitalSys.selected_target;
	OrbitalSys.flagship.mode = ORBITAL_MODE_AUTOPILOT;
}

void
Orbital_CancelAutopilot (void)
{
	if (OrbitalSys.flagship.mode == ORBITAL_MODE_AUTOPILOT)
	{
		OrbitalSys.flagship.mode = ORBITAL_MODE_MANUAL;
		OrbitalSys.flagship.autopilot_target = ORBITAL_TARGET_NONE;
	}
}

int
Orbital_FindBodyAtWorldPos (double wx, double wy, double pick_radius)
{
	int i;
	int best = ORBITAL_TARGET_NONE;
	double best_d = 1e9;

	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double d = hypot (wx - b->x, wy - b->y);
		double eff_r = (b->surf_radius * 1.6 > pick_radius)
				? (b->surf_radius * 1.6) : pick_radius;
		if (d <= eff_r && d < best_d)
		{
			best_d = d;
			best = i;
		}
	}
	return best;
}

int
Orbital_FindBodyByPlanetMoon (int planet_idx, int moon_idx)
{
	int i;
	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		if (OrbitalSys.bodies[i].planet_idx == planet_idx
				&& OrbitalSys.bodies[i].moon_idx == moon_idx)
			return i;
	}
	return ORBITAL_TARGET_NONE;
}

int
Orbital_GetLockedBody (void)
{
	if (!OrbitalSys.initialized
			|| OrbitalSys.flagship.mode != ORBITAL_MODE_ORBIT_LOCK
			|| OrbitalSys.flagship.orbit_lock_body < 1
			|| OrbitalSys.flagship.orbit_lock_body >= OrbitalSys.num_bodies)
		return ORBITAL_TARGET_NONE;
	return OrbitalSys.flagship.orbit_lock_body;
}

BOOLEAN
Orbital_CanEnterOrbit (void)
{
	int locked = Orbital_GetLockedBody ();
	if (locked < 1)
		return FALSE;
	/* Disable Scan/Orbit entry whenever another body (or system rim) is targeted */
	if (OrbitalSys.selected_target != ORBITAL_TARGET_NONE
			&& OrbitalSys.selected_target != locked)
		return FALSE;
	return TRUE;
}

PLANET_DESC *
Orbital_PrepareOrbitEntry (int body_index)
{
	const ORBITAL_BODY *b;
	PLANET_DESC *parent_planet;

	if (body_index < 1 || body_index >= OrbitalSys.num_bodies)
		return NULL;

	b = &OrbitalSys.bodies[body_index];
	parent_planet = &pSolarSysState->PlanetDesc[b->planet_idx];

	Orbital_SaveStateForTransition ();

	generateMoonsForPlanet (pSolarSysState, parent_planet);
	pSolarSysState->pBaseDesc = pSolarSysState->MoonDesc;
	pSolarSysState->SunDesc[0].location = parent_planet->location;

	if (b->kind == ORBITAL_BODY_MOON && b->moon_idx >= 0
			&& b->moon_idx < MAX_GEN_MOONS)
	{
		pSolarSysState->pOrbitalDesc = &pSolarSysState->MoonDesc[b->moon_idx];
		return pSolarSysState->pOrbitalDesc;
	}
	else
	{
		pSolarSysState->pOrbitalDesc = parent_planet;
		return parent_planet;
	}
}

/* ============================================================================
 * Shared Newtonian AI / Physics for Alien IP Fleets & Probes (ipdisp.c)
 * ============================================================================ */

void
Orbital_ClearNpcs (void)
{
	memset (OrbitalSys.npcs, 0, sizeof (OrbitalSys.npcs));
}

ORBITAL_SHIP *
Orbital_GetOrCreateNpc (void *group_key,
		double init_x, double init_y, double race_speed_scale)
{
	int i;
	int free_slot = -1;

	for (i = 0; i < ORBITAL_MAX_NPCS; ++i)
	{
		if (OrbitalSys.npcs[i].active && OrbitalSys.npcs[i].group_key == group_key)
			return &OrbitalSys.npcs[i].ship;
		if (!OrbitalSys.npcs[i].active && free_slot < 0)
			free_slot = i;
	}

	if (free_slot < 0)
		return NULL;

	OrbitalSys.npcs[free_slot].active = TRUE;
	OrbitalSys.npcs[free_slot].group_key = group_key;
	OrbitalSys.npcs[free_slot].icon_frame = 0;
	OrbitalSys.npcs[free_slot].is_probe = FALSE;
	memset (&OrbitalSys.npcs[free_slot].ship, 0, sizeof (ORBITAL_SHIP));

	{
		ORBITAL_SHIP *s = &OrbitalSys.npcs[free_slot].ship;
		double scale = clampd (race_speed_scale, 0.45, 2.2);

		s->x = init_x;
		s->y = init_y;
		s->heading = atan2 (-init_y, -init_x);
		s->target_heading = s->heading;
		s->mass_factor = 1.0;
		s->max_accel = 540.0 * scale;
		s->max_ang_accel = 7.5 * scale;
		s->mode = ORBITAL_MODE_AUTOPILOT;
		s->orbit_lock_body = -1;
		s->orbit_settled = FALSE;
		s->orbit_dir = 1;
		s->lagrange_lock_idx = -1;
		s->autopilot_target = ORBITAL_TARGET_NONE;
		return s;
	}
}

void
Orbital_SetNpcIcon (void *group_key, FRAME icon_frame, BOOLEAN is_probe)
{
	int i;
	for (i = 0; i < ORBITAL_MAX_NPCS; ++i)
	{
		if (OrbitalSys.npcs[i].active && OrbitalSys.npcs[i].group_key == group_key)
		{
			OrbitalSys.npcs[i].icon_frame = icon_frame;
			OrbitalSys.npcs[i].is_probe = is_probe;
			return;
		}
	}
}

void
Orbital_StepNpcTowardBody (ORBITAL_SHIP *npc, int body_index, double dt)
{
	double throttle = 0.0;
	int lock_dir = 1;

	if (!npc || !OrbitalSys.initialized)
		return;

	if (npc->bounce_timer > 0.0)
	{
		npc->bounce_timer -= dt;
		if (npc->bounce_timer < 0.0)
			npc->bounce_timer = 0.0;
	}

	if (body_index < 1 || body_index >= OrbitalSys.num_bodies)
	{
		Orbital_StepNpcFlee (npc, dt);
		return;
	}

	if (npc->mode == ORBITAL_MODE_ORBIT_LOCK && npc->orbit_lock_body == body_index)
	{
		stepOrbitLock (npc, dt);
		return;
	}

	npc->mode = ORBITAL_MODE_AUTOPILOT;
	npc->orbit_lock_body = -1;
	npc->orbit_settled = FALSE;

	if (checkOrbitLockCandidate (npc, body_index, &lock_dir) == body_index)
	{
		npc->mode = ORBITAL_MODE_ORBIT_LOCK;
		npc->orbit_lock_body = body_index;
		npc->orbit_settled = FALSE;
		npc->orbit_dir = lock_dir;
		stepOrbitLock (npc, dt);
		return;
	}

	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[body_index];
		double aim_x, aim_y, aim_vx, aim_vy;
		computeOrbitInsertionPoint (npc, b, &aim_x, &aim_y, &aim_vx, &aim_vy);
		computeAutopilotCommand (npc, aim_x, aim_y, aim_vx, aim_vy, body_index, dt, &throttle);
		stepFlyByWireAttitude (npc, dt);
		npc->throttle = throttle;
		integrateShipVerlet (npc, throttle * npc->max_accel, dt);
	}
}

void
Orbital_StepNpcInterceptPoint (ORBITAL_SHIP *npc,
		double tx, double ty, double tvx, double tvy, double dt)
{
	double throttle = 0.0;
	double dist, lead_t, aim_x, aim_y;

	if (!npc || !OrbitalSys.initialized)
		return;

	if (npc->bounce_timer > 0.0)
	{
		npc->bounce_timer -= dt;
		if (npc->bounce_timer < 0.0)
			npc->bounce_timer = 0.0;
	}

	npc->mode = ORBITAL_MODE_AUTOPILOT;
	npc->orbit_lock_body = -1;
	npc->orbit_settled = FALSE;

	dist = hypot (tx - npc->x, ty - npc->y);
	lead_t = clampd (dist / 450.0, 0.0, 1.8);
	aim_x = tx + tvx * lead_t;
	aim_y = ty + tvy * lead_t;

	computeAutopilotCommand (npc, aim_x, aim_y, tvx, tvy, -1, dt, &throttle);
	stepFlyByWireAttitude (npc, dt);
	npc->throttle = throttle;
	integrateShipVerlet (npc, throttle * npc->max_accel, dt);
}

void
Orbital_StepNpcFlee (ORBITAL_SHIP *npc, double dt)
{
	double throttle = 0.0;
	double r, rx, ry;

	if (!npc || !OrbitalSys.initialized)
		return;

	if (npc->bounce_timer > 0.0)
	{
		npc->bounce_timer -= dt;
		if (npc->bounce_timer < 0.0)
			npc->bounce_timer = 0.0;
	}

	npc->mode = ORBITAL_MODE_AUTOPILOT;
	npc->orbit_lock_body = -1;
	npc->orbit_settled = FALSE;

	r = hypot (npc->x, npc->y);
	rx = (r > 1.0) ? (npc->x / r) : 1.0;
	ry = (r > 1.0) ? (npc->y / r) : 0.0;

	computeAutopilotCommand (npc,
			rx * (ORBITAL_SYSTEM_RADIUS * 1.2),
			ry * (ORBITAL_SYSTEM_RADIUS * 1.2),
			rx * 320.0, ry * 320.0,
			-1, dt, &throttle);
	stepFlyByWireAttitude (npc, dt);
	npc->throttle = throttle;
	integrateShipVerlet (npc, throttle * npc->max_accel, dt);
}
