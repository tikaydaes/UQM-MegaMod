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
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

ORBITAL_SYSTEM OrbitalSys;

/* Simulation constants tuned for expansive 4x solar systems, huge worlds relative
 * to the ship, calm majestic orbits, and true brachistochrone accel/decel burns */
#define SIM_SUBSTEPS            6
#define JUMP_GRAV_THRESHOLD     0.022  /* Extremely low |a_grav| OU/s^2 for open-space Jump (outer rim / nulls) */
#define LAGRANGE_SNAP_RADIUS    ORBITAL_LAGRANGE_SNAP_RADIUS /* Tight L1 capture radius (45 OU) */
#define LAGRANGE_SNAP_MAX_SPEED 28.0   /* Very slow relative speed required for L1 lock (OU/s) */
#define LAGRANGE_ESCAPE_COOLDOWN 2.5   /* Seconds after breaking L1 lock before it can re-arm */
#define FUEL_BURN_RATE_PER_SEC  3.2    /* Raw SIS fuel units/sec at full burn */
#define SCOOP_BASE_RATE         1.8    /* Raw SIS fuel units/sec baseline passive scoop */
#define SCOOP_SOLAR_BONUS       4.5    /* Extra raw SIS fuel units/sec near star solar wind */
#define SCOOP_CORONA_BONUS      28.0   /* Extra raw SIS fuel units/sec skimming the solar corona */
#define SCOOP_GASGIANT_BONUS    24.0   /* Extra raw SIS fuel units/sec skimming/orbiting a gas giant */
#define SCOOP_DEDICATED_BONUS   120.0  /* Extra raw SIS fuel units/sec in Dedicated Solar Scoop mode */
#define EMERGENCY_THRUST_RATIO  0.35   /* Fallback acceleration when FuelOnBoard == 0 */
#define TARGET_SWEEP_BASE_RATE  1.35   /* Base rad/s heading sweep; scales strongly with Turning Jets */
#define RETRO_ALIGN_TOL         0.24   /* rad tolerance before Down fires main thrusters */
#define AUTOPILOT_ALIGN_TOL     0.42   /* rad tolerance before Autopilot fires main thrusters */
#define AUTOPILOT_MAX_CRUISE    5200.0 /* High cruise cap so maxed thrusters hit blistering speeds */
#define ASSIST_IDLE_DELAY       3.0    /* Seconds of no directional keys before orbit assist arms */
#define ASSIST_FLASH_PERIOD     0.50   /* Seconds per highlight flash cycle (0.25s ON / 0.25s OFF) */
#define ASSIST_FLASH_DURATION   1.50   /* 3 full flashes before micro-adjusting into orbit */
#define BRAKE_FLIP_HOLD_TIME    0.40   /* Hold Down >= 0.40s for flip-and-burn; shorter taps fire front jets */
#define RETRO_JET_MAX_SPEED     1400.0 /* Max speed (OU/s) where front retro jets apply; above flips immediately */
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
	static const double cos60 = 0.5;
	static const double sin60 = 0.86602540378443864676;
	int i;
	OrbitalSys.num_lagrange = 0;

	/* Analytical Lagrange Jump Pockets:
	 * - Planets (around Star): L1, L2, L4, L5 (skipping L3)
	 * - Moons (around Planet): L1 only */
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

		/* L1: inner gravitational null between body and parent (planets & moons) */
		ratio = sqrt (b->mu / p->mu);
		frac = 1.0 / (1.0 + ratio);

		if (dist * frac > p->surf_radius + 20.0
				&& dist * (1.0 - frac) > b->surf_radius + 20.0
				&& OrbitalSys.num_lagrange < ORBITAL_MAX_LAGRANGE_PTS)
		{
			ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[OrbitalSys.num_lagrange++];
			lp->x = p->x + dx * frac;
			lp->y = p->y + dy * frac;
			lp->vx = p->vx + (b->vx - p->vx) * frac;
			lp->vy = p->vy + (b->vy - p->vy) * frac;
			lp->body_a = b->parent_index;
			lp->body_b = i;
			lp->kind = 1;
		}

		/* Planets orbiting the Star also generate L2, L4, and L5 (skip L3) */
		if (b->kind == ORBITAL_BODY_PLANET && p->kind == ORBITAL_BODY_STAR)
		{
			double r_hill = dist * cbrt (b->mu / (3.0 * p->mu));
			double min_l2_off = b->orbit_max + 45.0;
			double max_l2_dist = ORBITAL_SYSTEM_RADIUS * 0.96;
			double l2_dist;

			if (r_hill < min_l2_off)
				r_hill = min_l2_off;
			l2_dist = dist + r_hill;
			if (l2_dist > max_l2_dist)
				l2_dist = max_l2_dist;

			/* L2: anti-solar Hill-scale point outward past the planet */
			if (l2_dist >= dist + min_l2_off
					&& OrbitalSys.num_lagrange < ORBITAL_MAX_LAGRANGE_PTS)
			{
				double l2_scale = l2_dist / dist;
				ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[OrbitalSys.num_lagrange++];
				lp->x = p->x + dx * l2_scale;
				lp->y = p->y + dy * l2_scale;
				lp->vx = p->vx + (b->vx - p->vx) * l2_scale;
				lp->vy = p->vy + (b->vy - p->vy) * l2_scale;
				lp->body_a = b->parent_index;
				lp->body_b = i;
				lp->kind = 2;
			}

			/* L4 (+60 deg) & L5 (-60 deg): equilateral Trojan points on planet orbit */
			if (b->orbit_dist > p->surf_radius + 80.0
					&& b->orbit_dist < ORBITAL_SYSTEM_RADIUS * 0.98)
			{
				double rx = (dx / dist) * b->orbit_dist;
				double ry = (dy / dist) * b->orbit_dist;
				double rvx = b->vx - p->vx;
				double rvy = b->vy - p->vy;

				if (OrbitalSys.num_lagrange < ORBITAL_MAX_LAGRANGE_PTS)
				{
					ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[OrbitalSys.num_lagrange++];
					lp->x = p->x + (rx * cos60 - ry * sin60);
					lp->y = p->y + (rx * sin60 + ry * cos60);
					lp->vx = p->vx + (rvx * cos60 - rvy * sin60);
					lp->vy = p->vy + (rvx * sin60 + rvy * cos60);
					lp->body_a = b->parent_index;
					lp->body_b = i;
					lp->kind = 4;
				}

				if (OrbitalSys.num_lagrange < ORBITAL_MAX_LAGRANGE_PTS)
				{
					ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[OrbitalSys.num_lagrange++];
					lp->x = p->x + (rx * cos60 + ry * sin60);
					lp->y = p->y + (-rx * sin60 + ry * cos60);
					lp->vx = p->vx + (rvx * cos60 + rvy * sin60);
					lp->vy = p->vy + (-rvx * sin60 + rvy * cos60);
					lp->body_a = b->parent_index;
					lp->body_b = i;
					lp->kind = 5;
				}
			}
		}
	}
}

static double
shipHeadingSweepRate (const ORBITAL_SHIP *ship)
{
	return clampd (0.95 + ship->max_ang_accel * 0.28, 1.25, 8.5);
}

/* Progressive precision tap-turning for manual player steering:
 * brief arrow-key taps rotate at a crisp fine rate (further scaled down in
 * Bore-Sight and Bridge telephoto zoom), then smoothly ramp continuously up
 * to a controllable manual top speed (~5.0 rad/s cap) while AI/Autopilot/flip-and-burn
 * retain full shipHeadingSweepRate(). */
static double
manualTurnSweepRate (const ORBITAL_SHIP *ship)
{
	double manual_max = clampd (shipHeadingSweepRate (ship), 1.25, 5.0);
	double opt_scale = (OrbitalSys.manual_turn_optics_scale > 1.0)
			? clampd (OrbitalSys.manual_turn_optics_scale, 1.0, 3.6) : 1.0;
	double fine_rate = (OrbitalSys.boresight_mode ? 0.26 : 0.34) / opt_scale;
	double top_rate = manual_max / sqrt (opt_scale);
	double ramp_dur = clampd (0.24 + (manual_max - 1.25) * 0.11, 0.24, 0.66);
	double t = ship->turn_hold_time;

	if (top_rate <= fine_rate)
		return top_rate;
	if (t <= 0.05)
		return fine_rate;
	if (t >= 0.05 + ramp_dur)
		return top_rate;
	{
		double u = (t - 0.05) / ramp_dur;
		return fine_rate + (top_rate - fine_rate) * (u * u);
	}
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
	 * - 0/0 (sold off all drives/jets): ~7.3-10.7 OU/s^2 (even with 16 modules loaded!)
	 * - 1/1: ~32-46 OU/s^2 (~21-25s transfers)
	 * - 2/2 (starter): ~66-96 OU/s^2 (~15-30s transfers)
	 * - 11/8 (maxed): ~2,620-3,810 OU/s^2 (~3-10s blistering transfers) */
	if (num_thrusters == 0)
		base_accel = 9.4;
	else
		base_accel = 14.0 + (double)num_thrusters * 22.0
				+ (double)(num_thrusters * num_thrusters) * 2.5
				+ (double)(num_thrusters * num_thrusters * num_thrusters) * 2.1;

	if (num_jets == 0)
		base_ang = 1.15;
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

/* Fly-by-wire attitude controller with real rotational inertia, sub-stepped
 * critically damped micro-trimming (accurate to ~0.03 deg with zero discrete
 * oscillation/flicking even at maxed 8-jet torque!). */
static void
stepFlyByWireAttitude (ORBITAL_SHIP *ship, double dt)
{
	const int att_sub = 4;
	double sub_dt = dt / (double)att_sub;
	double alpha = ship->max_ang_accel;
	double wn, kp, kd;
	double last_torque = 0.0;
	double final_err;
	int s;

	if (alpha < 1.0)
		alpha = 1.0;

	/* Cap closed-loop natural frequency so PD loop is unconditionally stable
	 * and critically damped (zeta = 1.05, zero ringing) across 0..8 Turning Jets! */
	wn = sqrt (alpha * 3.5);
	if (wn > 10.5)
		wn = 10.5;
	kp = wn * wn;
	kd = 2.1 * wn;

	for (s = 0; s < att_sub; ++s)
	{
		double err = Orbital_WrapAngle (ship->target_heading - ship->heading);
		double stop_angle;
		double desired_torque;

		if (fabs (err) < 0.0005 && fabs (ship->ang_vel) < 0.005)
		{
			ship->heading = ship->target_heading;
			ship->ang_vel = 0.0;
			last_torque = 0.0;
			break;
		}

		stop_angle = (ship->ang_vel * fabs (ship->ang_vel)) / (2.0 * alpha);

		if (fabs (err) < 0.35 && fabs (stop_angle) < 0.35)
		{
			desired_torque = clampd (kp * err - kd * ship->ang_vel, -alpha, alpha);
		}
		else
		{
			desired_torque = (err - stop_angle >= 0.0) ? alpha : -alpha;
		}

		/* Symplectic velocity-position update for zero numerical energy gain */
		ship->ang_vel += desired_torque * sub_dt;
		ship->ang_vel = clampd (ship->ang_vel, -9.0, 9.0);
		ship->heading = Orbital_WrapAngle (ship->heading + ship->ang_vel * sub_dt);
		last_torque = desired_torque;
	}

	/* Visual RCS plumes only fire for macroscopic attitude slews (> ~1.4 deg or active spin),
	 * never chattering on/off during sub-degree micro-trimming! */
	final_err = fabs (Orbital_WrapAngle (ship->target_heading - ship->heading));
	if ((final_err > 0.025 || fabs (ship->ang_vel) > 0.35) && last_torque > alpha * 0.18)
		ship->rcs_cmd = 1;
	else if ((final_err > 0.025 || fabs (ship->ang_vel) > 0.35) && last_torque < -alpha * 0.18)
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

	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double dx, dy, dist, nx, ny, tx, ty, v_rad, v_tan, v_circ, speed_ratio;

		if (target_filter >= 0 && i != target_filter)
			continue;

		/* Slingshot safety: ONLY allow Solar Orbit capture around the Star (i == 0)
		 * when Autopilot explicitly targets the Star (target_filter == 0) OR manual
		 * flight has the Star targeted (target_filter < 0 && selected_target == 0). */
		if (i == 0 && target_filter != 0
				&& !(target_filter < 0 && OrbitalSys.selected_target == 0))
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
		 * from a steep dive or hyperbolic flyby into a circle!). Small moons &
		 * stations keep at least a 15 OU radial band so low-thrust hulls aren't
		 * shaken out of a 9 OU sliver by parent-planet tidal gravity. */
		{
			double rad_tol = (b->kind == ORBITAL_BODY_MOON)
					? (b->orbit_max - b->orbit_radius)
					: (b->orbit_radius * 0.16);
			double vr_tol = (b->kind == ORBITAL_BODY_MOON) ? 0.30 : 0.22;
			double vt_lo = (b->kind == ORBITAL_BODY_MOON) ? 0.72 : 0.78;
			double vt_hi = (b->kind == ORBITAL_BODY_MOON) ? 1.30 : 1.24;
			if (rad_tol < 15.0)
				rad_tol = 15.0;

			if (fabs (dist - b->orbit_radius) <= rad_tol
					&& fabs (v_rad) <= v_circ * vr_tol
					&& speed_ratio >= vt_lo && speed_ratio <= vt_hi)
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
	}

	return best_body;
}

/* Check whether a very slowly coasting manual ship settled inside a Lagrange L1 null pocket */
static int
checkLagrangeLockCandidate (const ORBITAL_SHIP *ship)
{
	int i;

	if (ship->bounce_timer > 0.0 || ship->lagrange_cooldown > 0.0)
		return -1;

	/* Never hijack navigation inside any planet/moon/station orbit corridor */
	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double db = hypot (ship->x - b->x, ship->y - b->y);
		if (db < b->orbit_max + 20.0)
			return -1;
	}

	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[i];
		double d = hypot (ship->x - lp->x, ship->y - lp->y);
		if (d < LAGRANGE_SNAP_RADIUS)
		{
			double v_rel = hypot (ship->vx - lp->vx, ship->vy - lp->vy);
			if (v_rel <= LAGRANGE_SNAP_MAX_SPEED)
				return i;
		}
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
	{
		double r = b->surf_radius + 42.0;
		if (b->orbit_min > 1.0 && r > b->orbit_min * 0.92)
			r = b->orbit_min * 0.92;
		return r;
	}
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
		BOOLEAN is_slingshot_flyby,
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
				/* Only treat as a solar dive when actually inside the inner solar
				 * danger zone (< 1.9 * safe_r) and not already close to our target! */
				BOOLEAN diving_in = (BOOLEAN)(rd < safe_r * 1.9
						&& (rdx * rvx + rdy * rvy) < -15.0 * rd
						&& cur_L < safe_L
						&& dist > rd * 0.75);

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
	if (!is_slingshot_flyby && target_body_idx >= 0 && target_body_idx < OrbitalSys.num_bodies)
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

		double cap_r = (tb->kind == ORBITAL_BODY_MOON) ? (r_orb * 2.05) : (r_orb * 2.2);
		double max_r = (tb->kind == ORBITAL_BODY_MOON) ? (r_orb * 2.15) : (tb->orbit_max * 2.8);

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
				g_cap = ship->max_accel * ((tb->kind == ORBITAL_BODY_MOON) ? 0.85 : 0.55);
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
				double ax_des = (-rvx / v_rel) * ship->max_accel - gx_ext;
				double ay_des = (-rvy / v_rel) * ship->max_accel - gy_ext;
				double am = hypot (ax_des, ay_des);
				burn_x = (am > 1e-4) ? (ax_des / am) : (-rvx / v_rel);
				burn_y = (am > 1e-4) ? (ay_des / am) : (-rvy / v_rel);
				if (rd < r_orb * 0.96)
				{
					burn_x += rnx * 0.35;
					burn_y += rny * 0.35;
				}
			}
			else
			{
				/* Exact Hohmann transfer tangential speed from rd -> r_orb:
				 * guarantees periapsis (when rd > r_orb) or apoapsis (when rd < r_orb)
				 * lands dead-on r_orb without ever losing angular momentum into the surface!
				 * Moons keep a higher floor (0.94) so parent-planet tidal gravity cannot
				 * bend a slow spiral into the moon's surface. */
				double hohmann_ratio = sqrt ((2.0 * r_orb) / (rd + r_orb));
				double lo_cap = (tb->kind == ORBITAL_BODY_MOON) ? 0.94 : 0.88;
				double v_tan_des = v_circ_loc * clampd (hohmann_ratio, lo_cap, 1.14);
				double radial_nudge = clampd ((r_orb - rd) * 0.14,
						-v_circ_t * 0.10, v_circ_t * 0.14);
				double dvx = (tx * v_tan_des + rnx * radial_nudge) - rvx;
				double dvy = (ty * v_tan_des + rny * radial_nudge) - rvy;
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
			/* For low-thrust hulls (e.g. 0/0), expand non-target obstacle clearance
			 * to the body's gravity-dominance radius sqrt(mu / (0.65 * max_accel))
			 * so passing planets (including a target moon's parent planet!) cannot
			 * suck a slow ship off its approach trajectory! */
			if (!is_target && !is_slingshot_flyby && ship->max_accel < 20.0 && b->mu > 1.0)
			{
				double r_grav = sqrt (b->mu / (ship->max_accel * 0.65));
				double r_cap = (j == 0) ? 1400.0 : 900.0;
				if (target_body_idx >= 1 && target_body_idx < OrbitalSys.num_bodies
						&& OrbitalSys.bodies[target_body_idx].parent_index == j)
				{
					double m_cap = OrbitalSys.bodies[target_body_idx].orbit_dist * 0.78;
					if (r_cap > m_cap)
						r_cap = m_cap;
				}
				if (r_grav > r_cap)
					r_grav = r_cap;
				if (r_grav > safe_r)
					safe_r = r_grav;
			}
			if (is_slingshot_flyby && is_target)
			{
				if (b->kind == ORBITAL_BODY_STAR)
				{
					double r1 = b->surf_radius + 155.0;
					double r2 = b->orbit_radius * 0.92;
					safe_r = (r1 > r2) ? r1 : r2;
				}
				else
				{
					double r1 = b->surf_radius + 75.0;
					double r2 = b->orbit_radius * 0.92;
					safe_r = (r1 > r2) ? r1 : r2;
				}
			}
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

			{
				double bypass_spd = (dist < 900.0 && target_body_idx >= 0)
						? clampd (dist * 0.32, 55.0, 220.0)
						: 420.0;
				if (!is_slingshot_flyby && target_body_idx >= 0)
				{
					double v2_stop = 2.0 * ship->max_accel * 0.45 * dist;
					double min_v = 85.0;
					/* When a low-thrust ship is falling inward past a planet (e.g. Earth)
					 * toward a sunward moon/station, subtract nonlinear solar infall energy
					 * from the bypass speed so it doesn't scream past the station! */
					if (best_obs >= 1 && ship->max_accel < 20.0
							&& OrbitalSys.num_bodies > 0 && OrbitalSys.bodies[0].mu > 1.0)
					{
						const ORBITAL_BODY *sun = &OrbitalSys.bodies[0];
						double r_now = hypot (ship->x - sun->x, ship->y - sun->y);
						double r_aim = hypot (aim_x - sun->x, aim_y - sun->y);
						if (r_now > r_aim + 10.0)
						{
							double s2 = sun->softening * sun->softening;
							double g_sun_now = sun->mu * r_now
									/ ((r_now * r_now + s2) * sqrt (r_now * r_now + s2));
							double dv2_sun = 2.0 * sun->mu * (1.0 / sqrt (r_aim * r_aim + s2)
									- 1.0 / sqrt (r_now * r_now + s2));
							double dv2_ex = dv2_sun - 2.0 * g_sun_now * (r_now - r_aim);
							if (dv2_ex > 0.0)
								v2_stop -= dv2_ex;
							min_v = 45.0;
						}
					}
					{
						double v_stop = (v2_stop > 0.0) ? sqrt (v2_stop) : 0.0;
						if (v_stop < min_v)
							v_stop = min_v;
						if (bypass_spd > v_stop)
							bypass_spd = v_stop;
					}
				}
				aim_x = best_ox + sx * bypass_r + ux * (best_safe * 0.35);
				aim_y = best_oy + sy * bypass_r + uy * (best_safe * 0.35);
				dx = aim_x - ship->x;
				dy = aim_y - ship->y;
				dist = hypot (dx, dy);
				if (dist > 1.0)
				{
					ux = dx / dist;
					uy = dy / dist;
				}
				/* Aim bypass velocity ALONG the detour vector (ux, uy), NOT along
				 * the blocked line-of-sight straight through the obstacle! */
				aim_vx = obs->vx + ux * bypass_spd;
				aim_vy = obs->vy + uy * bypass_spd;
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
	/* During a planned gravity-assist slingshot flyby, skip deceleration envelope
	 * so the ship screams past periapsis at high prograde Oberth speed! */
	if (is_slingshot_flyby)
	{
		des_vx = aim_vx;
		des_vy = aim_vy;
	}
	else
	{
		double g_along, net_brake, eff_accel, term, v2_brake;
		Orbital_ComputeGravity (ship->x, ship->y, &gx, &gy);
		g_along = gx * ux + gy * uy;
		/* If external gravity pulls ALONG our approach (e.g. falling inward from
		 * the system edge toward an inner planet/station), subtract both local
		 * gravity AND the nonlinear solar gravity-well growth ahead so low-thrust
		 * 0/0 ships never overshoot an inner target into the Star! */
		net_brake = ship->max_accel * 0.62 - ((g_along > 0.0) ? (g_along * 0.90) : 0.0);
		eff_accel = (net_brake > ship->max_accel * 0.22) ? net_brake : (ship->max_accel * 0.22);
		v2_brake = 2.0 * eff_accel * dist;
		if (OrbitalSys.num_bodies > 0 && OrbitalSys.bodies[0].mu > 1.0)
		{
			const ORBITAL_BODY *sun = &OrbitalSys.bodies[0];
			double r_now = hypot (ship->x - sun->x, ship->y - sun->y);
			double r_aim = hypot (aim_x - sun->x, aim_y - sun->y);
			if (r_now > r_aim + 10.0)
			{
				double s2 = sun->softening * sun->softening;
				double g_sun_now = sun->mu * r_now / ((r_now * r_now + s2) * sqrt (r_now * r_now + s2));
				double dv2_sun = 2.0 * sun->mu * (1.0 / sqrt (r_aim * r_aim + s2)
						- 1.0 / sqrt (r_now * r_now + s2));
				double dv2_excess = dv2_sun - 2.0 * g_sun_now * (r_now - r_aim);
				if (dv2_excess > 0.0)
					v2_brake -= dv2_excess;
			}
		}
		if (v2_brake < 0.0)
			v2_brake = 0.0;
		term = eff_accel * flip_time;
		v_max_approach = -term + sqrt (term * term + v2_brake);
		v_max_approach = clampd (v_max_approach, 0.0, AUTOPILOT_MAX_CRUISE);

		/* Account for gravitational infall speed gain inside the target body's
		 * immediate gravity well so low-thrust ships brake slightly earlier instead
		 * of getting slingshotted past periapsis! */
		if (!avoiding_obstacle && target_body_idx >= 0 && target_body_idx < OrbitalSys.num_bodies)
		{
			const ORBITAL_BODY *tb = &OrbitalSys.bodies[target_body_idx];
			double bd = hypot (ship->x - tb->x, ship->y - tb->y);
			double max_infall_r = (ship->max_accel < 20.0) ? (tb->orbit_radius * 8.0) : (tb->orbit_radius * 4.5);
			if (ship->max_accel < 20.0 && max_infall_r < 480.0)
				max_infall_r = 480.0;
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

		/* Don't double-count approach speed on top of an aim_v that already points
		 * along the approach vector (ux, uy) during tangent orbital insertion or obstacle bypass! */
		{
			double add_approach;
			if (!avoiding_obstacle && target_body_idx >= 0 && target_body_idx < OrbitalSys.num_bodies)
			{
				double ref_vx = OrbitalSys.bodies[target_body_idx].vx;
				double ref_vy = OrbitalSys.bodies[target_body_idx].vy;
				double aim_along = (aim_vx - ref_vx) * ux + (aim_vy - ref_vy) * uy;
				add_approach = (aim_along > 0.0)
						? ((v_max_approach > aim_along) ? (v_max_approach - aim_along) : 0.0)
						: v_max_approach;
			}
			else if (avoiding_obstacle)
			{
				double aim_along = aim_vx * ux + aim_vy * uy;
				add_approach = (aim_along > 0.0)
						? ((v_max_approach > aim_along) ? (v_max_approach - aim_along) : 0.0)
						: v_max_approach;
			}
			else
			{
				add_approach = v_max_approach;
			}
			des_vx = aim_vx + ux * add_approach;
			des_vy = aim_vy + uy * add_approach;
		}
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
		if (!avoiding_obstacle && target_body_idx >= 0 && target_body_idx < OrbitalSys.num_bodies)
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
		grav_cap = ship->max_accel * ((target_body_idx >= 1
				&& target_body_idx < OrbitalSys.num_bodies
				&& OrbitalSys.bodies[target_body_idx].kind == ORBITAL_BODY_MOON)
				? 0.85 : 0.65);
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
			double bx_pred = b->x;
			double by_pred = b->y;
			double bvx_pred = b->vx;
			double bvy_pred = b->vy;
			double ldx, ldy, ldist, base_ang;
			double v_ref, b_kepler, r_aim;
			double tang_off, pt_ang, tx, ty, blend;

			/* Exact analytical curved-orbit intercept prediction:
			 * Project moving planets AND parent+moon circular orbits forward by
			 * estimated time-to-go so slow 0/0 ships aim directly where the target
			 * WILL BE upon arrival instead of chasing its tail across the solar system! */
			if (optOrbitingPlanets && b->kind != ORBITAL_BODY_STAR && dist > r_orb * 2.5)
			{
				double t_go = 0.0;
				double v_close = ((-dx) * (ship->vx - b->vx) + (-dy) * (ship->vy - b->vy)) / dist;
				double v_char = 0.52 * sqrt (ship->max_accel * dist);
				double v_est = (v_char > v_close * 0.65) ? v_char : (v_close * 0.65);
				double lead_blend = clampd ((dist - r_orb * 2.5) / (r_orb * 4.5), 0.0, 1.0);
				int iter_l;

				if (v_est < 52.0)
					v_est = 52.0;
				if (v_est > AUTOPILOT_MAX_CRUISE * 0.72)
					v_est = AUTOPILOT_MAX_CRUISE * 0.72;
				t_go = clampd ((dist / v_est) * lead_blend, 0.0, 210.0);

				for (iter_l = 0; iter_l < 2; ++iter_l)
				{
					if (b->kind == ORBITAL_BODY_PLANET && b->orbit_dist > 1.0)
					{
						double ang0 = atan2 (b->y, b->x);
						double omega = (b->x * b->vy - b->y * b->vx) / (b->orbit_dist * b->orbit_dist);
						double ang_f = ang0 + omega * t_go;
						bx_pred = cos (ang_f) * b->orbit_dist;
						by_pred = sin (ang_f) * b->orbit_dist;
						bvx_pred = -sin (ang_f) * b->orbit_dist * omega;
						bvy_pred = cos (ang_f) * b->orbit_dist * omega;
					}
					else if (b->kind == ORBITAL_BODY_MOON
							&& b->parent_index >= 1 && b->parent_index < OrbitalSys.num_bodies
							&& b->orbit_dist > 1.0)
					{
						const ORBITAL_BODY *p = &OrbitalSys.bodies[b->parent_index];
						double px_f = p->x, py_f = p->y, pvx_f = p->vx, pvy_f = p->vy;
						double rx = b->x - p->x, ry = b->y - p->y;
						double rvx = b->vx - p->vx, rvy = b->vy - p->vy;
						double ang_m = atan2 (ry, rx);
						double omega_m = (rx * rvy - ry * rvx) / (b->orbit_dist * b->orbit_dist);
						double ang_mf = ang_m + omega_m * t_go;
						if (p->orbit_dist > 1.0)
						{
							double ang_p = atan2 (p->y, p->x);
							double omega_p = (p->x * p->vy - p->y * p->vx) / (p->orbit_dist * p->orbit_dist);
							double ang_pf = ang_p + omega_p * t_go;
							px_f = cos (ang_pf) * p->orbit_dist;
							py_f = sin (ang_pf) * p->orbit_dist;
							pvx_f = -sin (ang_pf) * p->orbit_dist * omega_p;
							pvy_f = cos (ang_pf) * p->orbit_dist * omega_p;
						}
						bx_pred = px_f + cos (ang_mf) * b->orbit_dist;
						by_pred = py_f + sin (ang_mf) * b->orbit_dist;
						bvx_pred = pvx_f - sin (ang_mf) * b->orbit_dist * omega_m;
						bvy_pred = pvy_f + cos (ang_mf) * b->orbit_dist * omega_m;
					}
					else
					{
						break;
					}
					{
						double pd = hypot (ship->x - bx_pred, ship->y - by_pred);
						double vc2 = 0.52 * sqrt (ship->max_accel * pd);
						double ve2 = (vc2 > v_close * 0.65) ? vc2 : (v_close * 0.65);
						if (ve2 < 52.0) ve2 = 52.0;
						if (ve2 > AUTOPILOT_MAX_CRUISE * 0.72) ve2 = AUTOPILOT_MAX_CRUISE * 0.72;
						t_go = clampd ((pd / ve2) * lead_blend, 0.0, 210.0);
					}
				}
			}

			ldx = ship->x - bx_pred;
			ldy = ship->y - by_pred;
			ldist = hypot (ldx, ldy);
			base_ang = atan2 (ldy, ldx);
			/* Exact Keplerian B-plane impact parameter: preserve target orbital
			 * angular momentum L_circ = r_orb * v_circ so slow/low-thrust approaches
			 * are bent smoothly by gravity onto the tangent of r_orb (v_rad ~ 0)
			 * instead of diving into the planet's surface! */
			v_ref = (rel_spd > v_circ * 0.55) ? rel_spd : (v_circ * 0.55);
			b_kepler = r_orb * (v_circ / v_ref);
			r_aim = (b_kepler > r_orb) ? b_kepler : r_orb;

			if (b->kind == ORBITAL_BODY_MOON && r_aim > r_orb * 1.45)
				r_aim = r_orb * 1.45;
			if (r_aim > ldist * 0.88)
				r_aim = ldist * 0.88;
			if (r_aim < r_orb)
				r_aim = r_orb;

			tang_off = acos (clampd (r_aim / (ldist > r_aim ? ldist : r_aim), -1.0, 1.0));

			/* When approaching a moon/station from the SIDE of the planet-moon axis
			 * (not already directly outside it), prefer the OUTER flank away from the
			 * parent planet so tidal gravity pulls us into orbit instead of the L1 saddle! */
			if (b->kind == ORBITAL_BODY_MOON
					&& b->parent_index >= 1 && b->parent_index < OrbitalSys.num_bodies)
			{
				const ORBITAL_BODY *pb = &OrbitalSys.bodies[b->parent_index];
				double pmx = bx_pred - pb->x;
				double pmy = by_pred - pb->y;
				double pmd = hypot (pmx, pmy);
				if (pmd > 10.0 && ldist > 10.0)
				{
					double proj_out = (ldx * pmx + ldy * pmy) / (pmd * ldist);
					if (ldist > r_orb * 2.5 && fabs (proj_out) < 0.40)
					{
						double ang_p = base_ang + tang_off;
						double ang_m = base_ang - tang_off;
						double dp_p = hypot ((bx_pred + cos (ang_p) * r_aim) - pb->x,
								(by_pred + sin (ang_p) * r_aim) - pb->y);
						double dp_m = hypot ((bx_pred + cos (ang_m) * r_aim) - pb->x,
								(by_pred + sin (ang_m) * r_aim) - pb->y);
						if (fabs (dp_p - dp_m) > r_aim * 0.45)
							dir = (dp_p >= dp_m) ? 1.0 : -1.0;
					}
				}
			}

			pt_ang = base_ang + dir * tang_off;
			tx = -sin (pt_ang) * dir;
			ty = cos (pt_ang) * dir;
			blend = clampd (1.0 - (dist - r_orb * 1.38) / (r_orb * 3.0), 0.0, 1.0);

			*aim_x = bx_pred + cos (pt_ang) * r_aim;
			*aim_y = by_pred + sin (pt_ang) * r_aim;
			*aim_vx = bvx_pred + tx * v_circ * blend;
			*aim_vy = bvy_pred + ty * v_circ * blend;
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

	if (ship->orbit_lock_body < 0 || ship->orbit_lock_body >= OrbitalSys.num_bodies)
	{
		ship->mode = ORBITAL_MODE_MANUAL;
		ship->orbit_lock_body = -1;
		ship->orbit_settled = FALSE;
		ship->orbit_heading_offset = 0.0;
		return;
	}

	b = &OrbitalSys.bodies[ship->orbit_lock_body];
	v_circ = bodyCircularSpeed (b, b->orbit_radius);

	if (ship->orbit_settled)
	{
		/* True stable Keplerian circular orbit around (b->x, b->y) —
		 * zero continual main thruster firing or RCS spam; automatically holds
		 * whatever orbit_heading_offset the player spun to relative to orbit direction! */
		double omega = (v_circ / b->orbit_radius) * (double)ship->orbit_dir;
		double tang_heading, desired_heading, h_err;
		ship->orbit_angle = Orbital_WrapAngle (ship->orbit_angle + omega * dt);

		nx = cos (ship->orbit_angle);
		ny = sin (ship->orbit_angle);
		tx = -ny * (double)ship->orbit_dir;
		ty = nx * (double)ship->orbit_dir;

		ship->x = b->x + nx * b->orbit_radius;
		ship->y = b->y + ny * b->orbit_radius;
		ship->vx = b->vx + tx * v_circ;
		ship->vy = b->vy + ty * v_circ;

		tang_heading = atan2 (ty, tx);
		desired_heading = Orbital_WrapAngle (tang_heading + ship->orbit_heading_offset);
		ship->target_heading = desired_heading;

		/* Co-rotate with the orbital frame and smoothly hold the chosen relative angle */
		ship->heading = Orbital_WrapAngle (ship->heading + omega * dt);
		h_err = Orbital_WrapAngle (desired_heading - ship->heading);
		if (fabs (h_err) < 0.002)
		{
			ship->heading = desired_heading;
			ship->ang_vel = omega;
		}
		else
		{
			double dh = h_err * (1.0 - exp (-14.0 * dt));
			ship->heading = Orbital_WrapAngle (ship->heading + dh);
			ship->ang_vel = omega + ((dt > 1e-6) ? (dh / dt) : 0.0);
		}
		ship->throttle = 0.0;
		ship->rcs_cmd = 0;
		return;
	}

	/* Phase 1: Smooth polar circularization settle onto orbit_radius.
	 * Once captured in Orbit Lock, orbital motion itself smoothly settles radius,
	 * tangential speed, and relative heading without needing thrusters or jets. */
	dx = ship->x - b->x;
	dy = ship->y - b->y;
	dist = hypot (dx, dy);
	if (dist < 1e-3)
	{
		dx = b->orbit_radius;
		dy = 0.0;
		dist = b->orbit_radius;
	}

	{
		double ang = atan2 (dy, dx);
		double rvx = ship->vx - b->vx;
		double rvy = ship->vy - b->vy;
		double v_tan = (-rvx * sin (ang) + rvy * cos (ang)) * (double)ship->orbit_dir;
		double omega_circ = (v_circ / (b->orbit_radius > 1.0 ? b->orbit_radius : 1.0))
				* (double)ship->orbit_dir;
		double omega_cur = (dist > 10.0)
				? ((v_tan / dist) * (double)ship->orbit_dir)
				: omega_circ;
		double blend_r = 1.0 - exp (-4.5 * dt);
		double r_new = dist + (b->orbit_radius - dist) * blend_r;
		double omega_new = omega_cur + (omega_circ - omega_cur) * blend_r;
		double ang_new = Orbital_WrapAngle (ang + omega_new * dt);
		double tang_heading, desired_heading, h_err, dh;

		nx = cos (ang_new);
		ny = sin (ang_new);
		tx = -ny * (double)ship->orbit_dir;
		ty = nx * (double)ship->orbit_dir;

		ship->x = b->x + nx * r_new;
		ship->y = b->y + ny * r_new;
		ship->vx = b->vx + tx * (fabs (omega_new) * r_new);
		ship->vy = b->vy + ty * (fabs (omega_new) * r_new);

		/* Orbit carries the ship while tracking desired_heading = tangent + offset */
		tang_heading = atan2 (ty, tx);
		desired_heading = Orbital_WrapAngle (tang_heading + ship->orbit_heading_offset);
		ship->target_heading = desired_heading;
		ship->heading = Orbital_WrapAngle (ship->heading + omega_new * dt);
		h_err = Orbital_WrapAngle (desired_heading - ship->heading);
		dh = h_err * (1.0 - exp (-8.0 * dt));
		ship->heading = Orbital_WrapAngle (ship->heading + dh);
		ship->ang_vel = omega_new + ((dt > 1e-6) ? (dh / dt) : 0.0);
		ship->throttle = 0.0;
		ship->rcs_cmd = 0;

		radial_err = b->orbit_radius - r_new;
		if (fabs (radial_err) < 0.20)
		{
			ship->orbit_settled = TRUE;
			ship->orbit_angle = ang_new;
			ship->x = b->x + nx * b->orbit_radius;
			ship->y = b->y + ny * b->orbit_radius;
			if (fabs (h_err) < 0.04)
			{
				ship->heading = desired_heading;
				ship->ang_vel = omega_circ;
			}
		}
	}
}

/* Auto-stationary Lagrange Point Lock: smoothly damps relative velocity to zero
 * at the Lagrange pocket (L1/L2/L4/L5, co-moving with orbiting bodies) and holds
 * silently once settled. */
static void
stepLagrangeLock (ORBITAL_SHIP *ship, double dt)
{
	const ORBITAL_LAGRANGE_PT *lp;
	double dx, dy, dist, rvx, rvy, rel_spd;

	if (ship->lagrange_lock_idx < 0 || ship->lagrange_lock_idx >= OrbitalSys.num_lagrange)
	{
		ship->mode = ORBITAL_MODE_MANUAL;
		ship->lagrange_lock_idx = -1;
		return;
	}

	lp = &OrbitalSys.lagrange[ship->lagrange_lock_idx];
	/* Account for lp advancing by lp->v * dt during Orbital_StepBodies() before
	 * ship position updates, so fast-moving L2/L4/L5 pockets settle with zero lag. */
	dx = lp->x - (ship->x + lp->vx * dt);
	dy = lp->y - (ship->y + lp->vy * dt);
	dist = hypot (dx, dy);
	rvx = ship->vx - lp->vx;
	rvy = ship->vy - lp->vy;
	rel_spd = hypot (rvx, rvy);

	stepFlyByWireAttitude (ship, dt);

	if (dist < 3.0 && rel_spd < 3.0)
	{
		ship->x = lp->x;
		ship->y = lp->y;
		ship->vx = lp->vx;
		ship->vy = lp->vy;
		ship->throttle = 0.0;
		ship->rcs_cmd = 0;
		return;
	}

	/* Gentle exponential settle onto the moving Lagrange equilibrium point */
	rvx += (dx * 3.8 - rvx * 5.0) * dt;
	rvy += (dy * 3.8 - rvy * 5.0) * dt;
	ship->vx = lp->vx + rvx;
	ship->vy = lp->vy + rvy;
	ship->x += ship->vx * dt;
	ship->y += ship->vy * dt;
	ship->throttle = (rel_spd > 10.0) ? 0.12 : 0.0;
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
			&& OrbitalSys.flagship.lagrange_lock_idx >= 0
			&& OrbitalSys.flagship.lagrange_lock_idx < OrbitalSys.num_lagrange)
	{
		const ORBITAL_LAGRANGE_PT *lp =
				&OrbitalSys.lagrange[OrbitalSys.flagship.lagrange_lock_idx];
		if (hypot (pvx - lp->vx, pvy - lp->vy) < 4.0)
			return;
	}

	/* When locked in orbit around a star/planet/moon, predict the true stabilized
	 * orbital path around that body instead of uncontrolled multi-body drift. */
	if (OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK
			&& OrbitalSys.flagship.orbit_lock_body >= 0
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
			if ((b_idx >= 1 || OrbitalSys.selected_target == 0)
					&& fabs (d - b->orbit_radius) <= b->orbit_radius * 0.16)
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

/* ============================================================================
 * Izzo (2015) 2D Lambert Solver + Patched-Conics Powered Gravity-Assist (MGA)
 * + Full N-Body Moving-Orbit Predictive Planner & Exact Execution
 *
 * 1. Solves Lambert's 2-point boundary value problem in central gravity mu
 *    using Dario Izzo's universal-variable Halley/Battin formulation (~1-2 us).
 * 2. Searches Direct, 1-hop (Star / Gas Giant / Planet), and 2-hop chained
 *    Multi-Gravity-Assist (MGA) transfers across moving orbits, computing
 *    exact optimal periapsis altitude r_p, periapsis vector, and Oberth speed.
 * 3. Verifies shortlisted candidates in full 15 Hz N-body moving-orbit physics
 *    (even for maxed 11/8 ships!) and executes the winning plan verbatim while
 *    exposing the entire cross-space dotted path to insertion.
 * ============================================================================ */

static double
lambertHypergeo2F1 (double z)
{
	/* _2F_1(3, 1; 2.5; z) series for near-parabolic Battin TOF (|z| < 0.5) */
	double sj = 1.0;
	double cj = 1.0;
	int j;
	for (j = 0; j < 24; ++j)
	{
		double dj = (double)j;
		cj *= ((3.0 + dj) * (1.0 + dj) / ((2.5 + dj) * (1.0 + dj))) * z;
		sj += cj;
		if (fabs (cj) < 1e-12)
			break;
	}
	return sj;
}

static double
lambertEvalTOF (double x, double lambda, double *out_y)
{
	double omx2 = 1.0 - x * x;
	double y2 = 1.0 - lambda * lambda * omx2;
	double y = (y2 > 0.0) ? sqrt (y2) : 0.0;

	if (out_y)
		*out_y = y;

	if (fabs (x - 1.0) < 0.01)
	{
		/* Near-parabolic Battin hypergeometric form (zero 0/0 cancellation at x=1) */
		double eta = y - lambda * x;
		double s1 = 0.5 * (1.0 - lambda - x * eta);
		double q = (4.0 / 3.0) * lambertHypergeo2F1 (s1);
		return 0.5 * (eta * eta * eta * q + 4.0 * lambda * eta);
	}
	if (x < 1.0)
	{
		double sq = sqrt (omx2);
		double f = (y - x * lambda) * sq;
		double g = x * y + lambda * omx2;
		double psi = atan2 (f, g);
		return (psi / sq - x + lambda * y) / omx2;
	}
	else
	{
		double xm1 = x * x - 1.0;
		double sq = sqrt (xm1);
		double f = (y - x * lambda) * sq;
		double g = x * y - lambda * xm1;
		double arg = f + g;
		double psi = (arg > 1e-12) ? log (arg) : 0.0;
		return (x - lambda * y - psi / sq) / xm1;
	}
}

BOOLEAN
Orbital_SolveLambert2D (double r1x, double r1y, double r2x, double r2y,
		double tof, double mu, int dir_sign,
		double *v1x, double *v1y, double *v2x, double *v2y)
{
	double r1, r2, c, s, lambda2, lambda, lambda3, z_cross, T_target;
	double T0, Tp, x, y = 1.0;
	double lo = -0.9999, hi = 1.0;
	double sgn = (dir_sign >= 0) ? 1.0 : -1.0;
	int iter;

	if (tof <= 1e-4 || mu <= 1e-6)
		return FALSE;

	r1 = hypot (r1x, r1y);
	r2 = hypot (r2x, r2y);
	c = hypot (r2x - r1x, r2y - r1y);
	s = 0.5 * (r1 + r2 + c);
	if (r1 < 1e-2 || r2 < 1e-2 || c < 1e-2 || s < 1e-2)
		return FALSE;

	lambda2 = 1.0 - c / s;
	if (lambda2 < 0.0)
		lambda2 = 0.0;
	lambda = sqrt (lambda2);

	z_cross = r1x * r2y - r1y * r2x;
	if (sgn * z_cross < 0.0)
		lambda = -lambda;
	lambda3 = lambda * lambda * lambda;

	T_target = sqrt (2.0 * mu / (s * s * s)) * tof;
	if (T_target <= 1e-9 || !isfinite (T_target))
		return FALSE;

	T0 = acos (clampd (lambda, -1.0, 1.0)) + lambda * sqrt (1.0 - lambda2);
	Tp = (2.0 / 3.0) * (1.0 - lambda3);

	/* Safeguarded initial guess & monotone bracket [lo, hi] where T(lo) > T_target > T(hi) */
	if (T_target >= T0)
	{
		x = pow (T0 / T_target, 2.0 / 3.0) - 1.0;
		lo = -0.99999;
		hi = 0.0;
	}
	else if (T_target <= Tp)
	{
		x = (Tp * (Tp - T_target)) / (0.4 * (1.0 - lambda2 * lambda2 * lambda) * T_target) + 1.0;
		if (x < 1.0)
			x = 1.05;
		lo = 1.0;
		hi = x * 2.0 + 2.0;
		while (lambertEvalTOF (hi, lambda, NULL) > T_target && hi < 1e5)
			hi *= 2.0;
	}
	else
	{
		double ratio = log (T_target / T0) / log (Tp / T0);
		x = pow (T0 / T_target, log (2.0) / log (Tp / T0)) - 1.0;
		if (!isfinite (x) || x <= 0.0 || x >= 1.0)
			x = clampd (ratio, 0.01, 0.99);
		lo = 0.0;
		hi = 1.0;
	}
	x = clampd (x, lo + 1e-9, hi - 1e-9);

	/* Safeguarded Halley / Newton iteration (converges to 1e-10 in ~4-6 steps) */
	for (iter = 0; iter < 24; ++iter)
	{
		double T_cur = lambertEvalTOF (x, lambda, &y);
		double err = T_cur - T_target;
		double dT, d2T, x_next;

		if (fabs (err) < 1e-9 * (1.0 + T_target))
			break;

		if (err > 0.0)
			lo = x;
		else
			hi = x;

		if (fabs (1.0 - x * x) > 0.005 && y > 1e-6)
		{
			double omx2 = 1.0 - x * x;
			dT = (3.0 * T_cur * x - 2.0 + 2.0 * lambda3 * x / y) / omx2;
			d2T = (3.0 * T_cur + 5.0 * x * dT + 2.0 * (1.0 - lambda2) * lambda3 / (y * y * y)) / omx2;
			if (fabs (dT) > 1e-10)
			{
				double denom = 2.0 * dT * dT - err * d2T;
				if (fabs (denom) > 1e-12)
					x_next = x - (2.0 * err * dT) / denom;
				else
					x_next = x - err / dT;
			}
			else
			{
				x_next = 0.5 * (lo + hi);
			}
		}
		else
		{
			x_next = 0.5 * (lo + hi);
		}

		if (!isfinite (x_next) || x_next <= lo || x_next >= hi)
			x_next = 0.5 * (lo + hi);
		x = x_next;
	}

	lambertEvalTOF (x, lambda, &y);
	{
		double gamma = sqrt (mu * s * 0.5);
		double rho = (r1 - r2) / c;
		double sig2 = 1.0 - rho * rho;
		double sigma = (sig2 > 0.0) ? sqrt (sig2) : 0.0;
		double vr1 = gamma * ((lambda * y - x) - rho * (lambda * y + x)) / r1;
		double vr2 = -gamma * ((lambda * y - x) + rho * (lambda * y + x)) / r2;
		double vt1 = gamma * sigma * (y + lambda * x) / r1;
		double vt2 = gamma * sigma * (y + lambda * x) / r2;
		double ur1x = r1x / r1, ur1y = r1y / r1;
		double ut1x = -ur1y * sgn, ut1y = ur1x * sgn;
		double ur2x = r2x / r2, ur2y = r2y / r2;
		double ut2x = -ur2y * sgn, ut2y = ur2x * sgn;

		if (v1x) *v1x = vr1 * ur1x + vt1 * ut1x;
		if (v1y) *v1y = vr1 * ur1y + vt1 * ut1y;
		if (v2x) *v2x = vr2 * ur2x + vt2 * ut2x;
		if (v2y) *v2y = vr2 * ur2y + vt2 * ut2y;
	}
	return TRUE;
}

typedef struct
{
	double x, y, vx, vy;
	double ang0;
	double omega;
} PLAN_BODY_SNAP;

static double orbital_cal_days = 0.0;
static BOOLEAN orbital_cal_valid = FALSE;

static void
snapshotBodiesForPlan (PLAN_BODY_SNAP *snap)
{
	int i;
	BOOLEAN use_calendar = (BOOLEAN)(optOrbitingPlanets && GLOBAL (GameClock.day_in_ticks) > 0);
	double days = use_calendar
			? (orbital_cal_valid ? orbital_cal_days : (double)daysElapsed ())
			: 0.0;
	double rad_per_uqm = (2.0 * M_PI) / (double)FULL_CIRCLE;
	/* Match GameClockTick() calendar progression rate (CLOCK_BASE_FRAMERATE = 24 ticks/s) */
	double days_per_sec = use_calendar
			? ((double)CLOCK_BASE_FRAMERATE / (double)GLOBAL (GameClock.day_in_ticks))
			: 0.0;

	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		snap[i].x = b->x;
		snap[i].y = b->y;
		snap[i].vx = b->vx;
		snap[i].vy = b->vy;
		snap[i].ang0 = b->base_angle;
		snap[i].omega = 0.0;

		if (optOrbitingPlanets && i >= 1)
		{
			if (use_calendar && b->desc_copy.orb_speed != 0.0)
			{
				snap[i].ang0 = b->base_angle + days * b->desc_copy.orb_speed * rad_per_uqm;
				snap[i].omega = days_per_sec * b->desc_copy.orb_speed * rad_per_uqm;
			}
			else
			{
				snap[i].ang0 = b->base_angle + OrbitalSys.sim_time * b->orb_omega;
				snap[i].omega = b->orb_omega;
			}
		}
	}
}

/* Pure analytical body state at future epoch t_off (O(1), zero side effects) */
static void
planBodyStateAtTime (const PLAN_BODY_SNAP *snap, int idx, double t_off,
		double *ox, double *oy, double *ovx, double *ovy)
{
	const ORBITAL_BODY *b = &OrbitalSys.bodies[idx];
	if (!optOrbitingPlanets || idx == 0)
	{
		*ox = snap[idx].x;
		*oy = snap[idx].y;
		*ovx = snap[idx].vx;
		*ovy = snap[idx].vy;
		return;
	}
	if (b->kind == ORBITAL_BODY_PLANET)
	{
		double ang = snap[idx].ang0 + snap[idx].omega * t_off;
		*ox = cos (ang) * b->orbit_dist;
		*oy = sin (ang) * b->orbit_dist;
		*ovx = -sin (ang) * b->orbit_dist * snap[idx].omega;
		*ovy = cos (ang) * b->orbit_dist * snap[idx].omega;
		return;
	}
	if (b->kind == ORBITAL_BODY_MOON && b->parent_index >= 1)
	{
		double px, py, pvx, pvy;
		double ang = snap[idx].ang0 + snap[idx].omega * t_off;
		planBodyStateAtTime (snap, b->parent_index, t_off, &px, &py, &pvx, &pvy);
		*ox = px + cos (ang) * b->orbit_dist;
		*oy = py + sin (ang) * b->orbit_dist;
		*ovx = pvx - sin (ang) * b->orbit_dist * snap[idx].omega;
		*ovy = pvy + cos (ang) * b->orbit_dist * snap[idx].omega;
		return;
	}
	*ox = snap[idx].x;
	*oy = snap[idx].y;
	*ovx = snap[idx].vx;
	*ovy = snap[idx].vy;
}

static void
applyBodiesAtPlanTime (const PLAN_BODY_SNAP *snap, double t_off)
{
	int i;
	if (!optOrbitingPlanets)
		return;

	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double ang;
		if (b->kind != ORBITAL_BODY_PLANET)
			continue;
		ang = snap[i].ang0 + snap[i].omega * t_off;
		b->x = cos (ang) * b->orbit_dist;
		b->y = sin (ang) * b->orbit_dist;
		b->vx = -sin (ang) * b->orbit_dist * snap[i].omega;
		b->vy = cos (ang) * b->orbit_dist * snap[i].omega;
	}
	for (i = 1; i < OrbitalSys.num_bodies; ++i)
	{
		ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		const ORBITAL_BODY *p;
		double ang;
		if (b->kind != ORBITAL_BODY_MOON || b->parent_index < 1)
			continue;
		p = &OrbitalSys.bodies[b->parent_index];
		ang = snap[i].ang0 + snap[i].omega * t_off;
		b->x = p->x + cos (ang) * b->orbit_dist;
		b->y = p->y + sin (ang) * b->orbit_dist;
		b->vx = p->vx - sin (ang) * b->orbit_dist * snap[i].omega;
		b->vy = p->vy + cos (ang) * b->orbit_dist * snap[i].omega;
	}
}

static void
restoreBodiesFromPlan (const PLAN_BODY_SNAP *snap)
{
	int i;
	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		OrbitalSys.bodies[i].x = snap[i].x;
		OrbitalSys.bodies[i].y = snap[i].y;
		OrbitalSys.bodies[i].vx = snap[i].vx;
		OrbitalSys.bodies[i].vy = snap[i].vy;
	}
	if (optOrbitingPlanets)
		computeLagrangeNulls ();
}

static double
slingshotMinSafeRadius (int body_idx)
{
	const ORBITAL_BODY *b = &OrbitalSys.bodies[body_idx];
	if (body_idx == 0)
	{
		double r1 = b->surf_radius + 215.0;
		double r2 = b->orbit_max * 1.05;
		return (r1 > r2) ? r1 : r2;
	}
	if (b->is_gas_giant)
	{
		double r1 = b->surf_radius + 125.0;
		double r2 = b->orbit_max * 1.12;
		return (r1 > r2) ? r1 : r2;
	}
	{
		double r1 = b->surf_radius + 95.0;
		double r2 = b->orbit_max * 1.12;
		return (r1 > r2) ? r1 : r2;
	}
}

/* Patched-Conics Powered Flyby (ESA pykep / Oberth B-plane equation):
 * Given incoming & outgoing heliocentric velocities at flyby body_idx,
 * solves for the exact optimal periapsis radius r_p >= r_min, unit periapsis
 * direction (pux, puy), flyby flank (+1 CCW / -1 CW), Oberth periapsis exit
 * speed, and required powered-flyby delta-V at periapsis. */
static double
evalPoweredFlyby (int body_idx, double bvx, double bvy,
		double vin_x, double vin_y, double vout_x, double vout_y,
		double *out_rp, double *out_pux, double *out_puy,
		int *out_flank, double *out_vp_out)
{
	const ORBITAL_BODY *b = &OrbitalSys.bodies[body_idx];
	double vix = vin_x - bvx, viy = vin_y - bvy;
	double vox = vout_x - bvx, voy = vout_y - bvy;
	double vi = hypot (vix, viy);
	double vo = hypot (vox, voy);
	double r_min = slingshotMinSafeRadius (body_idx);
	double r_max = (body_idx == 0) ? (r_min + 260.0) : (r_min + 220.0);
	double cos_d, delta, d_max, rp, vp_in, vp_out, dv_turn = 0.0;
	double iux, iuy, oux, ouy, px, py, pm;

	if (vi < 1.0 || vo < 1.0 || b->mu <= 1.0)
	{
		*out_rp = r_min;
		*out_pux = 0.0;
		*out_puy = 0.0;
		*out_flank = 1;
		*out_vp_out = 260.0;
		return 1e6;
	}

	iux = vix / vi;
	iuy = viy / vi;
	oux = vox / vo;
	ouy = voy / vo;
	cos_d = clampd (iux * oux + iuy * ouy, -1.0, 1.0);
	delta = acos (cos_d);

	/* Gravity pulls inward from periapsis toward body center, so
	 * (v_out - v_in) points toward the body -> periapsis vector is (v_in_hat - v_out_hat) */
	px = iux - oux;
	py = iuy - ouy;
	pm = hypot (px, py);
	if (pm > 1e-4)
	{
		*out_pux = px / pm;
		*out_puy = py / pm;
	}
	else
	{
		*out_pux = -iuy;
		*out_puy = iux;
	}
	/* Cross product of approach direction with periapsis vector gives flank sign */
	*out_flank = ((iux * (*out_puy) - iuy * (*out_pux)) >= 0.0) ? 1 : -1;

	/* Maximum natural hyperbolic deflection at r_min */
	{
		double e_in_min = 1.0 + (r_min * vi * vi) / b->mu;
		double e_out_min = 1.0 + (r_min * vo * vo) / b->mu;
		d_max = asin (1.0 / e_in_min) + asin (1.0 / e_out_min);
	}

	if (delta >= d_max)
	{
		rp = r_min;
		dv_turn = 2.0 * ((vi < vo) ? vi : vo) * sin (0.5 * (delta - d_max));
	}
	else if (delta < 0.05)
	{
		rp = r_max;
	}
	else
	{
		/* Bisect exact periapsis radius r_p where asin(1/e_in) + asin(1/e_out) == delta */
		double lo = r_min, hi = r_max;
		int k;
		for (k = 0; k < 12; ++k)
		{
			double mid = 0.5 * (lo + hi);
			double dm = asin (1.0 / (1.0 + (mid * vi * vi) / b->mu))
					+ asin (1.0 / (1.0 + (mid * vo * vo) / b->mu));
			if (dm > delta)
				lo = mid;
			else
				hi = mid;
		}
		rp = 0.5 * (lo + hi);
	}

	vp_in = sqrt (vi * vi + (2.0 * b->mu) / rp);
	vp_out = sqrt (vo * vo + (2.0 * b->mu) / rp);
	*out_rp = rp;
	*out_vp_out = clampd (vp_out, 210.0, AUTOPILOT_MAX_CRUISE * 0.80);
	return fabs (vp_out - vp_in) + dv_turn;
}

/* Analytical 1-hop MGA (Izzo Lambert + Powered Flyby) porkchop search for body sl_body */
static BOOLEAN
searchMGA1Hop (const PLAN_BODY_SNAP *snap, int target_body, int sl_body,
		double t_ref, ORBITAL_SLINGSHOT_HOP *out_hop, double *out_score)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double mu_sun = OrbitalSys.bodies[0].mu;
	double best_cost = 1e18;
	BOOLEAN found = FALSE;
	int i1, i2, d1, d2;
	double r_min = slingshotMinSafeRadius (sl_body);
	double t_lo = clampd (t_ref * 0.22, 1.5, 45.0);
	double t_hi = clampd (t_ref * 0.88, t_lo + 2.0, 95.0);

	if (mu_sun <= 1.0)
		return FALSE;

	memset (out_hop, 0, sizeof (*out_hop));
	out_hop->body_idx = sl_body;
	out_hop->flank = 1;
	out_hop->peri_r = r_min + 20.0;

	/* Special case: Star Oberth Slingshot (solve Ship -> periapsis P & P -> Target) */
	if (sl_body == 0)
	{
		int fl;
		double r_p = r_min + 20.0;
		for (fl = -1; fl <= 1; fl += 2)
		{
			for (i1 = 0; i1 < 4; ++i1)
			{
				double dt1 = t_lo + (t_hi - t_lo) * ((double)i1 / 3.0);
				for (i2 = 0; i2 < 4; ++i2)
				{
					double dt2 = t_lo + (t_hi - t_lo) * ((double)i2 / 3.0);
					double tx, ty, tvx, tvy;
					double dx_s, dy_s, sd, sux, suy, px, py;
					double v1x, v1y, vin_x, vin_y, vout_x, vout_y, v2x, v2y;
					double dv_dep, dv_fly, dv_arr, burn_t, cost;

					planBodyStateAtTime (snap, target_body, dt1 + dt2, &tx, &ty, &tvx, &tvy);
					dx_s = -fs->x;
					dy_s = -fs->y;
					sd = hypot (dx_s, dy_s);
					if (sd < 10.0)
						continue;
					sux = dx_s / sd;
					suy = dy_s / sd;
					px = (-suy * (double)fl) * r_p;
					py = (sux * (double)fl) * r_p;

					if (!Orbital_SolveLambert2D (fs->x, fs->y, px, py, dt1, mu_sun, fl,
							&v1x, &v1y, &vin_x, &vin_y))
						continue;
					if (!Orbital_SolveLambert2D (px, py, tx, ty, dt2, mu_sun, fl,
							&vout_x, &vout_y, &v2x, &v2y))
						continue;

					dv_dep = hypot (v1x - fs->vx, v1y - fs->vy);
					dv_fly = hypot (vout_x - vin_x, vout_y - vin_y);
					dv_arr = hypot (v2x - tvx, v2y - tvy);
					burn_t = (dv_dep + dv_fly + dv_arr)
							/ (fs->max_accel > 2.0 ? (fs->max_accel * 0.72) : 2.0);
					cost = (dt1 + dt2) + ((burn_t > (dt1 + dt2) * 0.85) ? (burn_t - (dt1 + dt2) * 0.85) * 1.4 : 0.0)
							+ dv_fly * 0.004;
					if (cost < best_cost)
					{
						best_cost = cost;
						found = TRUE;
						out_hop->body_idx = 0;
						out_hop->flank = fl;
						out_hop->peri_r = r_p;
						out_hop->peri_ux = px / r_p;
						out_hop->peri_uy = py / r_p;
						out_hop->exit_speed = clampd (hypot (vout_x, vout_y),
								240.0, AUTOPILOT_MAX_CRUISE * 0.78);
					}
				}
			}
		}
		if (out_score)
			*out_score = best_cost;
		return found;
	}

	/* Planetary / Gas-Giant Powered Gravity Assist (Izzo Lambert Leg 1 + Leg 2 + B-Plane r_p) */
	for (i1 = 0; i1 < 4; ++i1)
	{
		double dt1 = t_lo + (t_hi - t_lo) * ((double)i1 / 3.0);
		double bx, by, bvx, bvy;
		planBodyStateAtTime (snap, sl_body, dt1, &bx, &by, &bvx, &bvy);

		for (i2 = 0; i2 < 4; ++i2)
		{
			double dt2 = t_lo + (t_hi - t_lo) * ((double)i2 / 3.0);
			double tx, ty, tvx, tvy;
			planBodyStateAtTime (snap, target_body, dt1 + dt2, &tx, &ty, &tvx, &tvy);

			for (d1 = -1; d1 <= 1; d1 += 2)
			{
				double v1x, v1y, vin_x, vin_y;
				if (!Orbital_SolveLambert2D (fs->x, fs->y, bx, by, dt1, mu_sun, d1,
						&v1x, &v1y, &vin_x, &vin_y))
					continue;
				/* Skip wildly supersonic unphysical transfers */
				if (hypot (v1x, v1y) > AUTOPILOT_MAX_CRUISE * 1.35)
					continue;

				for (d2 = -1; d2 <= 1; d2 += 2)
				{
					double vout_x, vout_y, v2x, v2y;
					double rp, pux, puy, vp_out, dv_fly, dv_dep, dv_arr, burn_t, cost;
					int flk;

					if (!Orbital_SolveLambert2D (bx, by, tx, ty, dt2, mu_sun, d2,
							&vout_x, &vout_y, &v2x, &v2y))
						continue;
					if (hypot (vout_x, vout_y) > AUTOPILOT_MAX_CRUISE * 1.35)
						continue;

					dv_fly = evalPoweredFlyby (sl_body, bvx, bvy,
							vin_x, vin_y, vout_x, vout_y,
							&rp, &pux, &puy, &flk, &vp_out);
					dv_dep = hypot (v1x - fs->vx, v1y - fs->vy);
					dv_arr = hypot (v2x - tvx, v2y - tvy);
					burn_t = (dv_dep + dv_fly + dv_arr)
							/ (fs->max_accel > 2.0 ? (fs->max_accel * 0.72) : 2.0);
					cost = (dt1 + dt2)
							+ ((burn_t > (dt1 + dt2) * 0.85) ? (burn_t - (dt1 + dt2) * 0.85) * 1.4 : 0.0)
							+ dv_fly * 0.005;

					if (cost < best_cost)
					{
						best_cost = cost;
						found = TRUE;
						out_hop->body_idx = sl_body;
						out_hop->flank = flk;
						out_hop->peri_r = rp;
						out_hop->peri_ux = pux;
						out_hop->peri_uy = puy;
						out_hop->exit_speed = vp_out;
					}
				}
			}
		}
	}

	if (out_score)
		*out_score = best_cost;
	return found;
}

/* Analytical 2-hop MGA Chain Search (Ship -> B1 -> B2 -> Target) via 3 chained Lambert legs */
static BOOLEAN
searchMGA2Hop (const PLAN_BODY_SNAP *snap, int target_body, int b1, int b2,
		double t_ref, ORBITAL_SLINGSHOT_HOP out_hops[2], double *out_score)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double mu_sun = OrbitalSys.bodies[0].mu;
	double best_cost = 1e18;
	BOOLEAN found = FALSE;
	int i1, i2, i3;
	double t_lo = clampd (t_ref * 0.18, 1.4, 30.0);
	double t_hi = clampd (t_ref * 0.55, t_lo + 1.8, 55.0);

	if (mu_sun <= 1.0 || b1 == b2 || b1 == target_body || b2 == target_body)
		return FALSE;

	memset (out_hops, 0, sizeof (ORBITAL_SLINGSHOT_HOP) * 2);

	for (i1 = 0; i1 < 3; ++i1)
	{
		double dt1 = t_lo + (t_hi - t_lo) * ((double)i1 * 0.5);
		double x1, y1, vx1, vy1;
		int d1;
		planBodyStateAtTime (snap, b1, dt1, &x1, &y1, &vx1, &vy1);
		if (b1 == 0)
		{
			double sd = hypot (fs->x, fs->y);
			double r_p = slingshotMinSafeRadius (0) + 20.0;
			if (sd < 10.0) continue;
			x1 = (fs->y / sd) * r_p;
			y1 = (-fs->x / sd) * r_p;
		}
		d1 = ((fs->x * y1 - fs->y * x1) >= 0.0) ? 1 : -1;

		{
			double v0x, v0y, v1in_x, v1in_y;
			if (!Orbital_SolveLambert2D (fs->x, fs->y, x1, y1, dt1, mu_sun, d1,
					&v0x, &v0y, &v1in_x, &v1in_y))
				continue;
			if (hypot (v0x, v0y) > AUTOPILOT_MAX_CRUISE * 1.3)
				continue;

			for (i2 = 0; i2 < 3; ++i2)
			{
				double dt2 = t_lo + (t_hi - t_lo) * ((double)i2 * 0.5);
				double x2, y2, vx2, vy2;
				int d2;
				double v1out_x, v1out_y, v2in_x, v2in_y;
				planBodyStateAtTime (snap, b2, dt1 + dt2, &x2, &y2, &vx2, &vy2);
				if (b2 == 0)
				{
					double sd = hypot (x1, y1);
					double r_p = slingshotMinSafeRadius (0) + 20.0;
					if (sd < 10.0) continue;
					x2 = (y1 / sd) * r_p;
					y2 = (-x1 / sd) * r_p;
				}
				d2 = ((x1 * y2 - y1 * x2) >= 0.0) ? 1 : -1;
				if (!Orbital_SolveLambert2D (x1, y1, x2, y2, dt2, mu_sun, d2,
						&v1out_x, &v1out_y, &v2in_x, &v2in_y))
					continue;
				if (hypot (v1out_x, v1out_y) > AUTOPILOT_MAX_CRUISE * 1.3)
					continue;

				for (i3 = 0; i3 < 3; ++i3)
				{
					double dt3 = t_lo + (t_hi - t_lo) * ((double)i3 * 0.5);
					double tx, ty, tvx, tvy;
					int d3, fl1, fl2;
					double v2out_x, v2out_y, v3in_x, v3in_y;
					double rp1, pu1x, pu1y, vp1, dv1;
					double rp2, pu2x, pu2y, vp2, dv2;
					double dv_dep, dv_arr, total_t, burn_t, cost;

					planBodyStateAtTime (snap, target_body, dt1 + dt2 + dt3, &tx, &ty, &tvx, &tvy);
					d3 = ((x2 * ty - y2 * tx) >= 0.0) ? 1 : -1;
					if (!Orbital_SolveLambert2D (x2, y2, tx, ty, dt3, mu_sun, d3,
							&v2out_x, &v2out_y, &v3in_x, &v3in_y))
						continue;
					if (hypot (v2out_x, v2out_y) > AUTOPILOT_MAX_CRUISE * 1.3)
						continue;

					dv1 = evalPoweredFlyby (b1, vx1, vy1, v1in_x, v1in_y, v1out_x, v1out_y,
							&rp1, &pu1x, &pu1y, &fl1, &vp1);
					dv2 = evalPoweredFlyby (b2, vx2, vy2, v2in_x, v2in_y, v2out_x, v2out_y,
							&rp2, &pu2x, &pu2y, &fl2, &vp2);
					dv_dep = hypot (v0x - fs->vx, v0y - fs->vy);
					dv_arr = hypot (v3in_x - tvx, v3in_y - tvy);
					total_t = dt1 + dt2 + dt3;
					burn_t = (dv_dep + dv1 + dv2 + dv_arr)
							/ (fs->max_accel > 2.0 ? (fs->max_accel * 0.72) : 2.0);
					cost = total_t
							+ ((burn_t > total_t * 0.85) ? (burn_t - total_t * 0.85) * 1.4 : 0.0)
							+ (dv1 + dv2) * 0.005;

					if (cost < best_cost)
					{
						best_cost = cost;
						found = TRUE;
						out_hops[0].body_idx = b1;
						out_hops[0].flank = fl1;
						out_hops[0].peri_r = rp1;
						out_hops[0].peri_ux = pu1x;
						out_hops[0].peri_uy = pu1y;
						out_hops[0].exit_speed = vp1;

						out_hops[1].body_idx = b2;
						out_hops[1].flank = fl2;
						out_hops[1].peri_r = rp2;
						out_hops[1].peri_ux = pu2x;
						out_hops[1].peri_uy = pu2y;
						out_hops[1].exit_speed = vp2;
					}
				}
			}
		}
	}

	if (out_score)
		*out_score = best_cost;
	return found;
}

static void
syncPlanSummary (ORBITAL_FLIGHT_PLAN *pl)
{
	int cur = pl->active_hop;
	if (pl->num_hops <= 0)
	{
		pl->slingshot_body = -1;
		pl->slingshot_flank = 1;
		pl->slingshot_passed = FALSE;
		pl->slingshot_x = 0.0;
		pl->slingshot_y = 0.0;
		pl->slingshot_eta = 0.0;
		return;
	}
	if (cur >= pl->num_hops)
	{
		int last = pl->num_hops - 1;
		pl->slingshot_body = pl->hops[last].body_idx;
		pl->slingshot_flank = pl->hops[last].flank;
		pl->slingshot_passed = TRUE;
		pl->slingshot_x = pl->hops[last].x;
		pl->slingshot_y = pl->hops[last].y;
		pl->slingshot_eta = pl->hops[last].eta;
	}
	else
	{
		pl->slingshot_body = pl->hops[cur].body_idx;
		pl->slingshot_flank = pl->hops[cur].flank;
		pl->slingshot_passed = FALSE;
		pl->slingshot_x = pl->hops[cur].x;
		pl->slingshot_y = pl->hops[cur].y;
		pl->slingshot_eta = pl->hops[cur].eta;
	}
}

/* Unified Autopilot controller shared verbatim between candidate rollout planning
 * and live flight execution so the Flagship flies the exact predicted trajectory
 * across 0-hop (Direct), 1-hop, or 2-hop MGA gravity-assist chains. */
static void
stepAutopilotWithPlan (ORBITAL_SHIP *ship,
		int target_body,
		ORBITAL_SLINGSHOT_HOP *hops,
		int num_hops,
		int *active_hop,
		double dt,
		double *out_throttle)
{
	*out_throttle = 0.0;

	if (target_body == ORBITAL_TARGET_RIM)
	{
		double r = hypot (ship->x, ship->y);
		double rx = (r > 1.0) ? (ship->x / r) : cos (ship->heading);
		double ry = (r > 1.0) ? (ship->y / r) : sin (ship->heading);
		double esc_x = rx;
		double esc_y = ry;
		double v_out = ship->vx * rx + ship->vy * ry;
		double v_est = (v_out > 260.0) ? v_out : 260.0;
		int i;
		int best_obs = -1;
		double best_proj = 1e18;
		double best_avoid_r = 0.0;
		double best_px = 0.0, best_py = 0.0, best_perp = 0.0;

		/* Gentle obstacle-avoidance deflection around any celestial body sitting
		 * directly ahead of the outward escape ray (never reverses thrust!) */
		for (i = 0; i < OrbitalSys.num_bodies; ++i)
		{
			const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
			double avoid_r = autopilotClearanceRadius (b, FALSE) + 60.0;
			double proj0 = (b->x - ship->x) * rx + (b->y - ship->y) * ry;
			double t_est, ox, oy, proj, px, py, perp;

			if (proj0 <= -avoid_r * 0.25)
				continue;

			t_est = (proj0 > 0.0) ? clampd (proj0 / v_est, 0.0, 2.2) : 0.0;
			ox = b->x + b->vx * t_est;
			oy = b->y + b->vy * t_est;
			proj = (ox - ship->x) * rx + (oy - ship->y) * ry;
			if (proj <= 0.0)
				continue;

			px = ship->x + rx * proj - ox;
			py = ship->y + ry * proj - oy;
			perp = hypot (px, py);

			if (perp < avoid_r && proj < best_proj)
			{
				best_obs = i;
				best_proj = proj;
				best_avoid_r = avoid_r;
				best_px = px;
				best_py = py;
				best_perp = perp;
			}
		}

		if (best_obs >= 0)
		{
			const ORBITAL_BODY *obs = &OrbitalSys.bodies[best_obs];
			double tx = -ry;
			double ty = rx;
			double side_off = best_px * tx + best_py * ty;
			double sgn;
			double sx, sy;
			double lat_need = best_avoid_r - best_perp;
			double proj_eff = (best_proj > best_avoid_r * 0.55)
					? best_proj : (best_avoid_r * 0.55);
			double deflect_ratio = lat_need / proj_eff;

			if (fabs (side_off) > 12.0)
			{
				sgn = (side_off >= 0.0) ? 1.0 : -1.0;
			}
			else
			{
				double rvx = ship->vx - obs->vx;
				double rvy = ship->vy - obs->vy;
				sgn = ((rvx * tx + rvy * ty) >= 0.0) ? 1.0 : -1.0;
			}
			sx = tx * sgn;
			sy = ty * sgn;

			if (v_out > 200.0 && best_proj < v_out * 2.5)
			{
				double urgency = clampd (1.0 + (v_out * 1.1) / (best_proj + best_avoid_r),
						1.0, 2.8);
				deflect_ratio *= urgency;
			}
			/* Cap lateral deflection (< ~55 deg) so escape burn ALWAYS stays outward */
			deflect_ratio = clampd (deflect_ratio, 0.0, 1.40);

			esc_x = rx + sx * deflect_ratio;
			esc_y = ry + sy * deflect_ratio;
		}

		{
			double desired_heading = atan2 (esc_y, esc_x);
			double max_slew = shipHeadingSweepRate (ship) * dt;
			double slew_err = Orbital_WrapAngle (desired_heading - ship->target_heading);
			double align_err;

			ship->target_heading = Orbital_WrapAngle (
					ship->target_heading + clampd (slew_err, -max_slew, max_slew));

			align_err = fabs (Orbital_WrapAngle (desired_heading - ship->heading));
			if (align_err < AUTOPILOT_ALIGN_TOL)
				*out_throttle = 1.0;
		}
		return;
	}

	if (ORBITAL_TARGET_IS_LAGRANGE (target_body))
	{
		int lidx = ORBITAL_TARGET_LAGRANGE_IDX (target_body);
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[lidx];
		double aim_x = lp->x;
		double aim_y = lp->y;
		double aim_vx = optOrbitingPlanets ? lp->vx : 0.0;
		double aim_vy = optOrbitingPlanets ? lp->vy : 0.0;

		/* When planets orbit, lead the co-moving Lagrange point smoothly on long legs */
		if (optOrbitingPlanets && lp->body_b >= 1 && lp->body_b < OrbitalSys.num_bodies)
		{
			double dx = lp->x - ship->x;
			double dy = lp->y - ship->y;
			double dist = hypot (dx, dy);
			if (dist > ORBITAL_LAGRANGE_SNAP_RADIUS * 3.0)
			{
				const ORBITAL_BODY *b = &OrbitalSys.bodies[lp->body_b];
				double v_close = (dx * (ship->vx - lp->vx) + dy * (ship->vy - lp->vy)) / dist;
				double v_char = 0.52 * sqrt (ship->max_accel * dist);
				double v_est = (v_char > v_close * 0.65) ? v_char : (v_close * 0.65);
				double lead_blend = clampd ((dist - ORBITAL_LAGRANGE_SNAP_RADIUS * 3.0)
						/ (ORBITAL_LAGRANGE_SNAP_RADIUS * 6.0), 0.0, 1.0);
				double t_go;
				if (v_est < 52.0) v_est = 52.0;
				if (v_est > AUTOPILOT_MAX_CRUISE * 0.72) v_est = AUTOPILOT_MAX_CRUISE * 0.72;
				t_go = clampd ((dist / v_est) * lead_blend, 0.0, 120.0);

				if (b->kind == ORBITAL_BODY_PLANET && b->orbit_dist > 1.0)
				{
					double omega = (b->x * b->vy - b->y * b->vx) / (b->orbit_dist * b->orbit_dist);
					double lp_r = hypot (lp->x, lp->y);
					double lp_ang = atan2 (lp->y, lp->x) + omega * t_go;
					aim_x = cos (lp_ang) * lp_r;
					aim_y = sin (lp_ang) * lp_r;
					aim_vx = -sin (lp_ang) * lp_r * omega;
					aim_vy = cos (lp_ang) * lp_r * omega;
				}
				else
				{
					double t_lin = clampd (t_go, 0.0, 8.0);
					aim_x = lp->x + lp->vx * t_lin;
					aim_y = lp->y + lp->vy * t_lin;
				}
			}
		}

		computeAutopilotCommand (ship, aim_x, aim_y, aim_vx, aim_vy,
				-1, FALSE, dt, out_throttle);
		return;
	}

	if (target_body < 0 || target_body >= OrbitalSys.num_bodies)
		return;

	/* Phase 1: Execute sequential MGA gravity-assist hops (1-hop or 2-hop chain) */
	while (*active_hop < num_hops)
	{
		ORBITAL_SLINGSHOT_HOP *hop = &hops[*active_hop];
		int sb_idx = hop->body_idx;
		int next_idx = (*active_hop + 1 < num_hops) ? hops[*active_hop + 1].body_idx : target_body;
		const ORBITAL_BODY *sb;
		const ORBITAL_BODY *nb;
		double r_graze, d_sb, d_nb, rdot_sb, geo_dot;

		if (hop->passed || sb_idx < 0 || sb_idx >= OrbitalSys.num_bodies || sb_idx == next_idx)
		{
			hop->passed = TRUE;
			(*active_hop)++;
			continue;
		}

		sb = &OrbitalSys.bodies[sb_idx];
		nb = &OrbitalSys.bodies[next_idx];
		r_graze = (hop->peri_r >= slingshotMinSafeRadius (sb_idx))
				? hop->peri_r
				: (slingshotMinSafeRadius (sb_idx) + 15.0);
		d_sb = hypot (ship->x - sb->x, ship->y - sb->y);
		d_nb = hypot (ship->x - nb->x, ship->y - nb->y);
		rdot_sb = (ship->x - sb->x) * (ship->vx - sb->vx)
				+ (ship->y - sb->y) * (ship->vy - sb->vy);
		geo_dot = (nb->x - ship->x) * (sb->x - ship->x)
				+ (nb->y - ship->y) * (sb->y - ship->y);

		/* Advance to next hop (or final target insertion) once past periapsis */
		if ((d_sb < r_graze * 2.5 && rdot_sb > 0.0)
				|| (geo_dot < 0.0 && d_sb > r_graze * 1.35)
				|| d_nb < d_sb * 0.75)
		{
			hop->passed = TRUE;
			(*active_hop)++;
			continue;
		}

		{
			double spd_now = hypot (ship->vx - sb->vx, ship->vy - sb->vy);
			double lead_t = clampd (d_sb / (spd_now > 160.0 ? spd_now : 160.0), 0.0, 12.0);
			double sbx = sb->x + sb->vx * lead_t;
			double sby = sb->y + sb->vy * lead_t;
			double sdx = sbx - ship->x;
			double sdy = sby - ship->y;
			double sd = hypot (sdx, sdy);
			double sux = (sd > 1.0) ? (sdx / sd) : 1.0;
			double suy = (sd > 1.0) ? (sdy / sd) : 0.0;
			double flk = (hop->flank >= 0) ? 1.0 : -1.0;
			double dyn_px = -suy * flk;
			double dyn_py = sux * flk;
			double pux, puy, px, py;
			double ex, ey, ed, eux, euy;
			double v_circ_g, v_sling, close_w, dir_x, dir_y, dir_m;

			/* Blend Lambert-solved B-plane periapsis unit vector with live approach flank */
			if (hypot (hop->peri_ux, hop->peri_uy) > 0.5)
			{
				double bx_u = hop->peri_ux * 0.65 + dyn_px * 0.35;
				double by_u = hop->peri_uy * 0.65 + dyn_py * 0.35;
				double bm = hypot (bx_u, by_u);
				pux = (bm > 1e-4) ? (bx_u / bm) : dyn_px;
				puy = (bm > 1e-4) ? (by_u / bm) : dyn_py;
			}
			else
			{
				pux = dyn_px;
				puy = dyn_py;
			}
			/* Hyperbolic B-plane gravitational focusing compensation:
			 * Aim wide at b_impact = r_p * sqrt(1 + 2*mu / (r_p * v^2)) from afar
			 * so gravity bends periapsis cleanly onto r_graze instead of pulling
			 * the ship into the star/planet surface! */
			{
				double v_ref = (spd_now > 160.0) ? spd_now : 160.0;
				double focus = sqrt (1.0 + (2.0 * sb->mu) / (r_graze * v_ref * v_ref));
				double b_impact = r_graze * clampd (focus, 1.0, 1.85);
				double far_w = clampd ((d_sb - r_graze * 1.6) / (r_graze * 3.5), 0.0, 1.0);
				double r_aim_sl = r_graze + (b_impact - r_graze) * far_w;
				px = sbx + pux * r_aim_sl;
				py = sby + puy * r_aim_sl;
			}

			ex = nb->x - px;
			ey = nb->y - py;
			ed = hypot (ex, ey);
			eux = (ed > 1.0) ? (ex / ed) : sux;
			euy = (ed > 1.0) ? (ey / ed) : suy;

			v_circ_g = bodyCircularSpeed (sb, r_graze);
			v_sling = (hop->exit_speed > 50.0)
					? hop->exit_speed
					: clampd (v_circ_g * 2.1 + ship->max_accel * 1.1,
							220.0, AUTOPILOT_MAX_CRUISE * 0.75);

			close_w = clampd (1.0 - (d_sb - r_graze * 1.5) / (r_graze * 6.0), 0.0, 1.0);
			dir_x = sux * (1.0 - close_w) + eux * close_w;
			dir_y = suy * (1.0 - close_w) + euy * close_w;
			dir_m = hypot (dir_x, dir_y);
			if (dir_m > 1e-4)
			{
				dir_x /= dir_m;
				dir_y /= dir_m;
			}

			computeAutopilotCommand (ship, px, py,
					sb->vx + dir_x * v_sling,
					sb->vy + dir_y * v_sling,
					sb_idx, TRUE, dt, out_throttle);
			return;
		}
	}

	/* Phase 2: Final orbital insertion onto target body */
	{
		const ORBITAL_BODY *tb = &OrbitalSys.bodies[target_body];
		double aim_x, aim_y, aim_vx, aim_vy;
		computeOrbitInsertionPoint (ship, tb, &aim_x, &aim_y, &aim_vx, &aim_vy);
		computeAutopilotCommand (ship, aim_x, aim_y, aim_vx, aim_vy,
				target_body, FALSE, dt, out_throttle);
	}
}

static BOOLEAN
rolloutPlanCandidate (const PLAN_BODY_SNAP *snap,
		int target_body,
		const ORBITAL_SLINGSHOT_HOP *in_hops,
		int num_hops,
		int initial_active_hop,
		double max_time,
		ORBITAL_FLIGHT_PLAN *out_plan,
		int *out_bounces)
{
	/* Static scratch buffer keeps stack small while capturing exact 30 Hz path
	 * across the full 32,768 OU system (up to 260s for 0/0 hulls!) */
	static ORBITAL_PLAN_PT raw_pts[8000];
	ORBITAL_SHIP sim = OrbitalSys.flagship;
	ORBITAL_SLINGSHOT_HOP sim_hops[ORBITAL_MAX_PLAN_HOPS];
	int active_hop = initial_active_hop;
	double dt = 1.0 / 30.0; /* Exact 30 Hz match to live Orbital_StepFlagship()! */
	int max_steps = (int)(max_time / dt);
	int raw_n = 0;
	int bounces = 0;
	int step, hk;
	double t = 0.0;
	BOOLEAN locked = FALSE;
	BOOLEAN low_fuel = (BOOLEAN)(!optInfiniteFuel && GLOBAL_SIS (FuelOnBoard) == 0);

	if (max_steps > 7900)
		max_steps = 7900;
	if (num_hops > ORBITAL_MAX_PLAN_HOPS)
		num_hops = ORBITAL_MAX_PLAN_HOPS;

	memset (out_plan, 0, sizeof (*out_plan));
	memset (sim_hops, 0, sizeof (sim_hops));
	for (hk = 0; hk < num_hops; ++hk)
	{
		sim_hops[hk] = in_hops[hk];
		sim_hops[hk].passed = (BOOLEAN)(hk < initial_active_hop);
	}

	out_plan->target_body = target_body;
	out_plan->num_hops = num_hops;
	out_plan->active_hop = initial_active_hop;

	sim.mode = ORBITAL_MODE_AUTOPILOT;
	sim.orbit_lock_body = -1;
	sim.orbit_settled = FALSE;
	sim.lagrange_lock_idx = -1;
	sim.autopilot_target = target_body;

	raw_pts[raw_n].x = sim.x;
	raw_pts[raw_n].y = sim.y;
	raw_pts[raw_n].t = 0.0;
	raw_n++;

	for (step = 0; step < max_steps; ++step)
	{
		double thr = 0.0;
		double eff_accel;
		double prev_bounce = sim.bounce_timer;
		int prev_hop = active_hop;

		/* Match Orbital_StepFlagship() order exactly: advance bodies FIRST for this frame */
		applyBodiesAtPlanTime (snap, t + dt);
		if (optOrbitingPlanets && ORBITAL_TARGET_IS_LAGRANGE (target_body))
			computeLagrangeNulls ();

		if (sim.bounce_timer > 0.0)
		{
			sim.bounce_timer -= dt;
			if (sim.bounce_timer < 0.0)
				sim.bounce_timer = 0.0;
		}

		if (target_body == ORBITAL_TARGET_RIM)
		{
			if (hypot (sim.x, sim.y) > ORBITAL_SYSTEM_RADIUS * 1.02)
			{
				locked = TRUE;
				break;
			}
		}
		else if (ORBITAL_TARGET_IS_LAGRANGE (target_body))
		{
			int lidx = ORBITAL_TARGET_LAGRANGE_IDX (target_body);
			const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[lidx];
			double lp_vx = optOrbitingPlanets ? lp->vx : 0.0;
			double lp_vy = optOrbitingPlanets ? lp->vy : 0.0;
			if (sim.bounce_timer <= 0.0
					&& hypot (sim.x - lp->x, sim.y - lp->y) < ORBITAL_LAGRANGE_SNAP_RADIUS
					&& hypot (sim.vx - lp_vx, sim.vy - lp_vy) <= LAGRANGE_SNAP_MAX_SPEED)
			{
				locked = TRUE;
				break;
			}
		}
		else
		{
			int lock_dir = 1;
			if (checkOrbitLockCandidate (&sim, target_body, &lock_dir) == target_body)
			{
				locked = TRUE;
				break;
			}
		}

		stepAutopilotWithPlan (&sim, target_body, sim_hops, num_hops, &active_hop, dt, &thr);

		/* Record exact world coordinates & ETA of each slingshot periapsis as it occurs */
		while (prev_hop < active_hop && prev_hop < num_hops)
		{
			sim_hops[prev_hop].x = sim.x;
			sim_hops[prev_hop].y = sim.y;
			sim_hops[prev_hop].eta = t;
			prev_hop++;
		}

		stepFlyByWireAttitude (&sim, dt);
		sim.throttle = thr;
		eff_accel = sim.max_accel * (low_fuel ? EMERGENCY_THRUST_RATIO : 1.0);
		/* Use the EXACT same 4-substep Verlet integrator as live Orbital_StepFlagship()! */
		integrateShipVerlet (&sim, thr * eff_accel, dt);

		if (sim.bounce_timer > prev_bounce + 0.05)
			++bounces;
		else
		{
			int bj;
			for (bj = 0; bj < OrbitalSys.num_bodies; ++bj)
			{
				const ORBITAL_BODY *ob = &OrbitalSys.bodies[bj];
				double bd = hypot (sim.x - ob->x, sim.y - ob->y) - ob->surf_radius;
				double safe_margin;
				if (bj == target_body)
					safe_margin = (ob->kind == ORBITAL_BODY_MOON) ? 10.0 : 18.0;
				else if (ob->kind == ORBITAL_BODY_STAR)
					safe_margin = 55.0;
				else if (ob->kind == ORBITAL_BODY_MOON)
					safe_margin = 12.0;
				else
					safe_margin = 26.0;
				if (bd < safe_margin)
				{
					++bounces;
					break;
				}
			}
		}

		/* NEVER allow a slingshot plan to bounce off any star, planet, or moon!
		 * Abort the candidate immediately so Super Melee bounce energy can never
		 * be exploited as part of a planned slingshot maneuver. */
		if (num_hops > 0 && bounces > 0)
		{
			locked = FALSE;
			break;
		}

		t += dt;
		if (raw_n < 8000)
		{
			raw_pts[raw_n].x = sim.x;
			raw_pts[raw_n].y = sim.y;
			raw_pts[raw_n].t = t;
			raw_n++;
		}
	}

	applyBodiesAtPlanTime (snap, t);
	if (optOrbitingPlanets && ORBITAL_TARGET_IS_LAGRANGE (target_body))
		computeLagrangeNulls ();
	out_plan->valid = TRUE;
	out_plan->locked_at_end = locked;
	out_plan->eta_sec = t;
	out_plan->elapsed_sec = 0.0;
	for (hk = 0; hk < num_hops; ++hk)
	{
		out_plan->hops[hk] = sim_hops[hk];
		out_plan->hops[hk].passed = (BOOLEAN)(hk < initial_active_hop);
	}
	syncPlanSummary (out_plan);

	if (target_body >= 0 && target_body < OrbitalSys.num_bodies)
	{
		out_plan->intercept_x = OrbitalSys.bodies[target_body].x;
		out_plan->intercept_y = OrbitalSys.bodies[target_body].y;
	}
	else if (ORBITAL_TARGET_IS_LAGRANGE (target_body))
	{
		int lidx = ORBITAL_TARGET_LAGRANGE_IDX (target_body);
		out_plan->intercept_x = OrbitalSys.lagrange[lidx].x;
		out_plan->intercept_y = OrbitalSys.lagrange[lidx].y;
	}
	else
	{
		out_plan->intercept_x = sim.x;
		out_plan->intercept_y = sim.y;
	}

	/* Resample raw_pts cleanly into ORBITAL_MAX_PLAN_PTS evenly distributed waypoints */
	if (raw_n <= ORBITAL_MAX_PLAN_PTS)
	{
		int k;
		for (k = 0; k < raw_n; ++k)
			out_plan->pts[k] = raw_pts[k];
		out_plan->num_pts = raw_n;
	}
	else
	{
		int k;
		for (k = 0; k < ORBITAL_MAX_PLAN_PTS; ++k)
		{
			int idx = (k * (raw_n - 1)) / (ORBITAL_MAX_PLAN_PTS - 1);
			out_plan->pts[k] = raw_pts[idx];
		}
		out_plan->num_pts = ORBITAL_MAX_PLAN_PTS;
	}

	if (out_bounces)
		*out_bounces = bounces;
	return locked;
}

static void
considerSlingshotCandidate (const PLAN_BODY_SNAP *snap, int target_body,
		const ORBITAL_SLINGSHOT_HOP *hops, int num_hops, double max_time,
		BOOLEAN from_lambert, ORBITAL_FLIGHT_PLAN *best, int *best_bounces, int *tested)
{
	ORBITAL_FLIGHT_PLAN cand;
	int cand_bounces = 0;
	double cap_t = (best->locked_at_end && *best_bounces == 0)
			? (best->eta_sec * 1.02)
			: max_time;
	if (cap_t > max_time)
		cap_t = max_time;

	rolloutPlanCandidate (snap, target_body, hops, num_hops, 0, cap_t, &cand, &cand_bounces);
	cand.lambert_solved = from_lambert;
	(*tested)++;

	/* NEVER accept a slingshot plan that bounces off or grazes any body!
	 * Only strictly bounce-free, Orbit-Lock-verified routes may be selected. */
	if (!cand.locked_at_end || cand_bounces > 0)
		return;

	if (!best->locked_at_end
			|| *best_bounces > 0
			|| (cand.eta_sec + 0.45 < best->eta_sec
					&& cand.eta_sec < best->eta_sec * 0.96))
	{
		*best = cand;
		*best_bounces = 0;
	}
}

static void
computeBestFlightPlan (int target_body)
{
	PLAN_BODY_SNAP snap[ORBITAL_MAX_BODIES];
	ORBITAL_FLIGHT_PLAN best;
	int best_bounces = 9999;
	int tested = 0;
	double max_time;
	double dist_to_target = 0.0;
	double direct_eta = 9999.0;

	memset (&OrbitalSys.plan, 0, sizeof (OrbitalSys.plan));
	OrbitalSys.plan_refresh_timer = 0.0;

	if (!OrbitalSys.initialized)
		return;
	if (target_body != ORBITAL_TARGET_RIM
			&& !ORBITAL_TARGET_IS_LAGRANGE (target_body)
			&& (target_body < 0 || target_body >= OrbitalSys.num_bodies))
		return;

	snapshotBodiesForPlan (snap);

	if (target_body >= 0 && target_body < OrbitalSys.num_bodies)
	{
		dist_to_target = hypot (OrbitalSys.bodies[target_body].x - OrbitalSys.flagship.x,
				OrbitalSys.bodies[target_body].y - OrbitalSys.flagship.y);
	}
	else if (ORBITAL_TARGET_IS_LAGRANGE (target_body))
	{
		int lidx = ORBITAL_TARGET_LAGRANGE_IDX (target_body);
		dist_to_target = hypot (OrbitalSys.lagrange[lidx].x - OrbitalSys.flagship.x,
				OrbitalSys.lagrange[lidx].y - OrbitalSys.flagship.y);
	}
	else
	{
		dist_to_target = ORBITAL_SYSTEM_RADIUS;
	}

	/* Scale horizon to ship capability across full 32,768 OU systems (0/0 up to 260s) */
	if (OrbitalSys.flagship.max_accel < 20.0)
		max_time = 260.0;
	else if (OrbitalSys.flagship.max_accel < 140.0)
		max_time = 95.0;
	else
		max_time = 42.0;

	/* Candidate 0: Direct path */
	rolloutPlanCandidate (snap, target_body, NULL, 0, 0, max_time, &best, &best_bounces);
	direct_eta = best.eta_sec;
	tested = 1;

	/* Evaluate Lambert/MGA 1-hop & 2-hop gravity-assist slingshots whenever flying a
	 * meaningful cross-space leg (including maxed 11/8 ships!) */
	if (target_body >= 1 && target_body < OrbitalSys.num_bodies && dist_to_target > 1100.0)
	{
		int sl_list[3];
		int sl_count = 0;
		double best_s1 = -1.0, best_s2 = -1.0;
		int idx1 = -1, idx2 = -1;
		int j, ci;
		const ORBITAL_BODY *tb = &OrbitalSys.bodies[target_body];
		double dx = tb->x - OrbitalSys.flagship.x;
		double dy = tb->y - OrbitalSys.flagship.y;
		double ux = dx / dist_to_target;
		double uy = dy / dist_to_target;
		double t_ref = best.locked_at_end ? best.eta_sec
				: clampd (dist_to_target / 180.0, 6.0, max_time * 0.7);

		/* Always consider the Star as a high-G Oberth slingshot! */
		sl_list[sl_count++] = 0;

		/* Rank up to 2 most massive corridor planets/Gas Giants for gravity assist */
		for (j = 1; j < OrbitalSys.num_bodies; ++j)
		{
			const ORBITAL_BODY *b = &OrbitalSys.bodies[j];
			double proj, perp, score;
			if (j == target_body || j == tb->parent_index || b->mu < 7.0e5)
				continue;
			proj = (b->x - OrbitalSys.flagship.x) * ux + (b->y - OrbitalSys.flagship.y) * uy;
			if (proj < 200.0 || proj > dist_to_target - 200.0)
				continue;
			perp = fabs (-(b->x - OrbitalSys.flagship.x) * uy + (b->y - OrbitalSys.flagship.y) * ux);
			if (perp > dist_to_target * 0.72)
				continue;
			score = b->mu / (420.0 + perp);
			if (score > best_s1)
			{
				best_s2 = best_s1;
				idx2 = idx1;
				best_s1 = score;
				idx1 = j;
			}
			else if (score > best_s2)
			{
				best_s2 = score;
				idx2 = j;
			}
		}
		if (idx1 >= 1) sl_list[sl_count++] = idx1;
		if (idx2 >= 1) sl_list[sl_count++] = idx2;

		/* 1-Hop MGA Slingshots: Izzo Lambert + Powered Flyby B-plane + opposite-flank verify */
		for (ci = 0; ci < sl_count; ++ci)
		{
			ORBITAL_SLINGSHOT_HOP mga_hop, alt_hop;
			double mga_score = 1e18;
			BOOLEAN got_mga = searchMGA1Hop (snap, target_body, sl_list[ci], t_ref,
					&mga_hop, &mga_score);

			if (got_mga)
			{
				considerSlingshotCandidate (snap, target_body, &mga_hop, 1, max_time,
						TRUE, &best, &best_bounces, &tested);
				/* Also test opposite flank cleanly in case N-body curvature favors it */
				memset (&alt_hop, 0, sizeof (alt_hop));
				alt_hop.body_idx = sl_list[ci];
				alt_hop.flank = -mga_hop.flank;
				alt_hop.peri_r = mga_hop.peri_r;
				considerSlingshotCandidate (snap, target_body, &alt_hop, 1, max_time,
						FALSE, &best, &best_bounces, &tested);
			}
			else
			{
				int fl;
				for (fl = -1; fl <= 1; fl += 2)
				{
					memset (&alt_hop, 0, sizeof (alt_hop));
					alt_hop.body_idx = sl_list[ci];
					alt_hop.flank = fl;
					alt_hop.peri_r = slingshotMinSafeRadius (sl_list[ci]) + 15.0;
					considerSlingshotCandidate (snap, target_body, &alt_hop, 1, max_time,
							FALSE, &best, &best_bounces, &tested);
				}
			}
		}

		/* 2-Hop MGA Chain (e.g. Star -> Gas Giant -> Target or Planet -> Star -> Target) */
		if (sl_count >= 2 && dist_to_target > 1800.0)
		{
			ORBITAL_SLINGSHOT_HOP best_chain[2], tmp_chain[2];
			double best_chain_score = 1e18, tmp_score = 1e18;
			BOOLEAN got_chain = FALSE;

			if (searchMGA2Hop (snap, target_body, sl_list[0], sl_list[1], t_ref,
					tmp_chain, &tmp_score) && tmp_score < best_chain_score)
			{
				best_chain_score = tmp_score;
				best_chain[0] = tmp_chain[0];
				best_chain[1] = tmp_chain[1];
				got_chain = TRUE;
			}
			if (searchMGA2Hop (snap, target_body, sl_list[1], sl_list[0], t_ref,
					tmp_chain, &tmp_score) && tmp_score < best_chain_score)
			{
				best_chain_score = tmp_score;
				best_chain[0] = tmp_chain[0];
				best_chain[1] = tmp_chain[1];
				got_chain = TRUE;
			}
			if (got_chain)
			{
				considerSlingshotCandidate (snap, target_body, best_chain, 2, max_time,
						TRUE, &best, &best_bounces, &tested);
			}
		}
	}

	restoreBodiesFromPlan (snap);

	best.direct_eta_sec = direct_eta;
	best.candidates_tested = tested;
	OrbitalSys.plan = best;
}

/* Compute live distance between flagship and the planned trajectory at elapsed time t */
static double
planDeviationAtTime (const ORBITAL_FLIGHT_PLAN *pl, double x, double y, double t_el)
{
	int k;
	if (!pl->valid || pl->num_pts < 2)
		return 0.0;
	if (t_el <= pl->pts[0].t)
		return hypot (x - pl->pts[0].x, y - pl->pts[0].y);
	for (k = 1; k < pl->num_pts; ++k)
	{
		if (pl->pts[k].t >= t_el)
		{
			double dt_seg = pl->pts[k].t - pl->pts[k - 1].t;
			double f = (dt_seg > 1e-6) ? clampd ((t_el - pl->pts[k - 1].t) / dt_seg, 0.0, 1.0) : 1.0;
			double px = pl->pts[k - 1].x + (pl->pts[k].x - pl->pts[k - 1].x) * f;
			double py = pl->pts[k - 1].y + (pl->pts[k].y - pl->pts[k - 1].y) * f;
			return hypot (x - px, y - py);
		}
	}
	return hypot (x - pl->pts[pl->num_pts - 1].x, y - pl->pts[pl->num_pts - 1].y);
}

static void
refreshActiveFlightPlan (void)
{
	PLAN_BODY_SNAP snap[ORBITAL_MAX_BODIES];
	ORBITAL_FLIGHT_PLAN updated;
	int dummy_bounces = 0;
	int prev_replans = OrbitalSys.plan.replan_count;
	double max_time;

	if (!OrbitalSys.initialized
			|| OrbitalSys.flagship.mode != ORBITAL_MODE_AUTOPILOT
			|| !OrbitalSys.plan.valid)
		return;

	snapshotBodiesForPlan (snap);
	max_time = (OrbitalSys.flagship.max_accel < 20.0) ? 260.0
			: ((OrbitalSys.flagship.max_accel < 140.0) ? 95.0 : 42.0);

	rolloutPlanCandidate (snap,
			OrbitalSys.plan.target_body,
			OrbitalSys.plan.hops,
			OrbitalSys.plan.num_hops,
			OrbitalSys.plan.active_hop,
			max_time, &updated, &dummy_bounces);
	restoreBodiesFromPlan (snap);

	updated.direct_eta_sec = OrbitalSys.plan.direct_eta_sec;
	updated.candidates_tested = OrbitalSys.plan.candidates_tested;
	updated.lambert_solved = OrbitalSys.plan.lambert_solved;
	updated.replan_count = prev_replans + 1;
	OrbitalSys.plan = updated;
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
	OrbitalSys.manual_turn_optics_scale = 1.0;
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
			sun->mu = 2.6e7;
			break;
		case GIANT_STAR:
			sun->surf_radius = 275.0;
			sun->mu = 1.8e7;
			break;
		case DWARF_STAR:
		default:
			sun->surf_radius = 215.0;
			sun->mu = 1.15e7;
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
		/* Derive Day-0 base_angle from immutable pDesc->angle so reentry never double-rotates */
		pb->base_angle = ((double)pDesc->angle / (double)FULL_CIRCLE) * 2.0 * M_PI - M_PI * 0.5;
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

				/* Expansive moon spacing around planets so moons/stations sit cleanly
				 * outside the planet's crushing inner tidal well even for 0/0 hulls */
				moon_dist = pb->orbit_max + 400.0 + (double)m_idx * 300.0;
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
		OrbitalSys.flagship.turn_hold_time = 0.0;
		OrbitalSys.flagship.turn_hold_dir = 0;
		OrbitalSys.flagship.prev_brake_down = FALSE;
		OrbitalSys.flagship.flip_rearm_timer = 0.0;
		OrbitalSys.flagship.pending_flip_active = FALSE;
		OrbitalSys.flagship.flip_is_return_toggle = FALSE;
		OrbitalSys.flagship.flip_base_latched = FALSE;
		OrbitalSys.flagship.flip_toggled_state = FALSE;
		OrbitalSys.flagship.scoop_deploy_state = ORBITAL_SCOOP_STOWED;
		OrbitalSys.flagship.scoop_deploy_timer = 0.0;
		OrbitalSys.selected_target = OrbitalSys.saved_selected_target;
		if (OrbitalSys.selected_target != ORBITAL_TARGET_RIM
				&& OrbitalSys.selected_target != ORBITAL_TARGET_NONE
				&& !(OrbitalSys.selected_target >= 0
						&& OrbitalSys.selected_target < OrbitalSys.num_bodies)
				&& !ORBITAL_TARGET_IS_LAGRANGE (OrbitalSys.selected_target))
			OrbitalSys.selected_target = (OrbitalSys.num_bodies > 1) ? 1 : ORBITAL_TARGET_RIM;
	}
	else
	{
		memset (&OrbitalSys.flagship, 0, sizeof (OrbitalSys.flagship));
		OrbitalSys.flagship.scoop_deploy_state = ORBITAL_SCOOP_STOWED;
		OrbitalSys.flagship.scoop_deploy_timer = 0.0;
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
		OrbitalSys.flagship.lagrange_cooldown = 0.0;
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
	/* Sync frame-0 body positions & analytical velocities to current calendar epoch */
	Orbital_StepBodies (0.0);
	memset (&OrbitalSys.plan, 0, sizeof (OrbitalSys.plan));
	OrbitalSys.plan_refresh_timer = 0.0;
	computeTrajectoryPrediction ();
}

void
Orbital_ResetSavedState (void)
{
	OrbitalSys.saved_valid = FALSE;
	OrbitalSys.saved_star = NULL;
	OrbitalSys.exit_orbit_and_cycle = 0;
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

	if (!OrbitalSys.initialized || dt < 0.0)
		return;

	if (!optOrbitingPlanets)
	{
		for (i = 0; i < OrbitalSys.num_bodies; ++i)
		{
			OrbitalSys.bodies[i].vx = 0.0;
			OrbitalSys.bodies[i].vy = 0.0;
		}
		for (i = 0; i < OrbitalSys.num_lagrange; ++i)
		{
			OrbitalSys.lagrange[i].vx = 0.0;
			OrbitalSys.lagrange[i].vy = 0.0;
		}
		return;
	}

	OrbitalSys.sim_time += dt;

	{
		BOOLEAN use_calendar = (BOOLEAN)(GLOBAL (GameClock.day_in_ticks) > 0);
		double days = 0.0;
		double rad_per_uqm = (2.0 * M_PI) / (double)FULL_CIRCLE;
		double days_per_sec = use_calendar
				? ((double)CLOCK_BASE_FRAMERATE / (double)GLOBAL (GameClock.day_in_ticks))
				: 0.0;

		if (use_calendar)
		{
			double raw_days = (double)daysElapsed ();
			double tick_tol = 3.0 / (double)GLOBAL (GameClock.day_in_ticks);
			if (!orbital_cal_valid || dt == 0.0
					|| fabs (raw_days - (orbital_cal_days + dt * days_per_sec)) > tick_tol)
			{
				orbital_cal_days = raw_days;
				orbital_cal_valid = TRUE;
			}
			else
			{
				orbital_cal_days += dt * days_per_sec;
			}
			days = orbital_cal_days;
		}
		else
		{
			orbital_cal_valid = FALSE;
		}

		for (i = 1; i < OrbitalSys.num_bodies; ++i)
		{
			ORBITAL_BODY *b = &OrbitalSys.bodies[i];
			double ang, omega;

			if (b->kind != ORBITAL_BODY_PLANET)
				continue;

			if (use_calendar && b->desc_copy.orb_speed != 0.0)
			{
				ang = b->base_angle + days * b->desc_copy.orb_speed * rad_per_uqm;
				omega = days_per_sec * b->desc_copy.orb_speed * rad_per_uqm;
			}
			else
			{
				ang = b->base_angle + OrbitalSys.sim_time * b->orb_omega;
				omega = b->orb_omega;
			}
			b->x = cos (ang) * b->orbit_dist;
			b->y = sin (ang) * b->orbit_dist;
			/* Smooth analytical orbital velocity matching applyBodiesAtPlanTime() exactly
			 * (avoids 24 Hz clock vs 30 Hz IP frame-beat velocity jitter!) */
			b->vx = -sin (ang) * b->orbit_dist * omega;
			b->vy = cos (ang) * b->orbit_dist * omega;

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
			double ang, omega;

			if (b->kind != ORBITAL_BODY_MOON || b->parent_index < 1)
				continue;

			p = &OrbitalSys.bodies[b->parent_index];
			if (use_calendar && b->desc_copy.orb_speed != 0.0)
			{
				ang = b->base_angle + days * b->desc_copy.orb_speed * rad_per_uqm;
				omega = days_per_sec * b->desc_copy.orb_speed * rad_per_uqm;
			}
			else
			{
				ang = b->base_angle + OrbitalSys.sim_time * b->orb_omega;
				omega = b->orb_omega;
			}
			b->x = p->x + cos (ang) * b->orbit_dist;
			b->y = p->y + sin (ang) * b->orbit_dist;
			b->vx = p->vx - sin (ang) * b->orbit_dist * omega;
			b->vy = p->vy + cos (ang) * b->orbit_dist * omega;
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
	if (fs->lagrange_cooldown > 0.0)
	{
		fs->lagrange_cooldown -= dt;
		if (fs->lagrange_cooldown < 0.0)
			fs->lagrange_cooldown = 0.0;
	}
	if (!(fs->pending_flip_active && fs->flip_is_return_toggle) && fs->flip_rearm_timer > 0.0)
	{
		fs->flip_rearm_timer -= dt;
		if (fs->flip_rearm_timer < 0.0)
			fs->flip_rearm_timer = 0.0;
	}

	/* Advance Dedicated Solar Scoop state machine (only valid in Solar Orbit around Star) */
	if (fs->mode == ORBITAL_MODE_ORBIT_LOCK && fs->orbit_lock_body == 0)
	{
		if (fs->scoop_deploy_state == ORBITAL_SCOOP_DEPLOYING)
		{
			fs->scoop_deploy_timer += dt;
			if (fs->scoop_deploy_timer + 1e-6 >= ORBITAL_SCOOP_DEPLOY_SEC)
			{
				fs->scoop_deploy_state = ORBITAL_SCOOP_DEPLOYED;
				fs->scoop_deploy_timer = 0.0;
			}
		}
		else if (fs->scoop_deploy_state == ORBITAL_SCOOP_UNDEPLOYING)
		{
			fs->scoop_deploy_timer += dt;
			if (fs->scoop_deploy_timer + 1e-6 >= ORBITAL_SCOOP_UNDEPLOY_SEC)
			{
				fs->scoop_deploy_state = ORBITAL_SCOOP_STOWED;
				fs->scoop_deploy_timer = 0.0;
			}
		}
	}
	else if (fs->scoop_deploy_state != ORBITAL_SCOOP_STOWED)
	{
		fs->scoop_deploy_state = ORBITAL_SCOOP_STOWED;
		fs->scoop_deploy_timer = 0.0;
	}

	/* Track manual directional key inactivity for hands-off orbit insertion assist */
	if (turn_left || turn_right || thrust_up || brake_down || fs->pending_flip_active)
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
		OrbitalSys.plan.valid = FALSE;
	}

	/* Thrusting or braking breaks Orbit Lock or Lagrange Lock cleanly
	 * (blocked while Dedicated Solar Scoop is deploying/deployed/undeploying!) */
	if ((thrust_up || brake_down)
			&& (fs->mode == ORBITAL_MODE_ORBIT_LOCK
			|| fs->mode == ORBITAL_MODE_LAGRANGE_LOCK)
			&& !(fs->mode == ORBITAL_MODE_ORBIT_LOCK && Orbital_IsScoopOrbitLocked ()))
	{
		if (fs->mode == ORBITAL_MODE_LAGRANGE_LOCK)
			fs->lagrange_cooldown = LAGRANGE_ESCAPE_COOLDOWN;
		else if (fs->mode == ORBITAL_MODE_ORBIT_LOCK)
		{
			fs->target_heading = fs->heading;
			fs->ang_vel = 0.0;
		}
		fs->mode = ORBITAL_MODE_MANUAL;
		fs->orbit_lock_body = -1;
		fs->orbit_settled = FALSE;
		fs->orbit_heading_offset = 0.0;
		fs->lagrange_lock_idx = -1;
	}

	fs->throttle = 0.0;
	fs->rcs_cmd = 0;
	fs->retro_rcs_firing = FALSE;
	fs->retro_holding = FALSE;
	if (!brake_down)
		fs->brake_hold_time = 0.0;

	/* Quick-tap Down 180-deg reverse-flip edge & steering cancel logic */
	{
		BOOLEAN brake_pressed = (BOOLEAN)(brake_down && !fs->prev_brake_down);
		BOOLEAN brake_released = (BOOLEAN)(!brake_down && fs->prev_brake_down);
		fs->prev_brake_down = brake_down;

		if (fs->mode == ORBITAL_MODE_ORBIT_LOCK
				|| fs->mode == ORBITAL_MODE_LAGRANGE_LOCK
				|| fs->mode == ORBITAL_MODE_AUTOPILOT)
		{
			fs->pending_flip_active = FALSE;
			fs->flip_is_return_toggle = FALSE;
			fs->flip_base_latched = FALSE;
			fs->flip_rearm_timer = 0.0;
		}
		else
		{
			/* Steering immediately cancels all pending flipping */
			if (turn_left || turn_right)
			{
				if (fs->pending_flip_active)
					fs->target_heading = fs->heading;
				fs->pending_flip_active = FALSE;
				fs->flip_is_return_toggle = FALSE;
				fs->flip_base_latched = FALSE;
				fs->flip_rearm_timer = 0.0;
			}

			/* Quick-tap return flip ONLY triggers when armed after complete deceleration
			 * (or refreshed by a prior return-flip toggle), never mid-flight flip-and-burn! */
			if (brake_pressed && !turn_left && !turn_right && fs->flip_rearm_timer > 0.0)
			{
				fs->flip_toggled_state = (BOOLEAN)!fs->flip_toggled_state;
				fs->pending_flip_heading = Orbital_WrapAngle (
						fs->flip_base_heading + (fs->flip_toggled_state ? M_PI : 0.0));
				fs->pending_flip_active = TRUE;
				fs->flip_is_return_toggle = TRUE;
				fs->flip_base_latched = FALSE;
				fs->flip_rearm_timer = 1.6;
				fs->brake_hold_time = 0.0;
			}

			if (brake_released)
			{
				if (fs->flip_is_return_toggle && fs->pending_flip_active)
				{
					fs->flip_rearm_timer = 1.6;
				}
				else if (!turn_left && !turn_right && hypot (fs->vx, fs->vy) <= 15.0)
				{
					/* Complete deceleration reached: preserve latched pre-stop retrograde
					 * heading if we flipped to stop, else record current heading. */
					if (!fs->flip_base_latched)
						fs->flip_base_heading = fs->heading;
					fs->flip_base_latched = FALSE;
					fs->flip_toggled_state = FALSE;
					fs->flip_rearm_timer = 1.6;
				}
				else
				{
					/* Still moving: do NOT arm return flip (keep any mid-turn flip-and-burn active!) */
					fs->flip_base_latched = FALSE;
					fs->flip_rearm_timer = 0.0;
				}
			}
		}
	}

	/* Update progressive precision tap-turn hold timer */
	{
		int want_dir = (turn_left && !turn_right) ? -1
				: ((turn_right && !turn_left) ? 1 : 0);
		if (want_dir != 0 && want_dir == fs->turn_hold_dir)
		{
			fs->turn_hold_time += dt;
		}
		else if (want_dir != 0)
		{
			fs->turn_hold_dir = want_dir;
			fs->turn_hold_time = dt;
		}
		else
		{
			fs->turn_hold_dir = 0;
			fs->turn_hold_time = 0.0;
		}
	}

	/* 1. Mode execution */
	if (fs->mode == ORBITAL_MODE_ORBIT_LOCK)
	{
		/* Let the player spin freely in orbit and hold that exact angle
		 * relative to the orbital direction (planet-facing, outward, etc.) */
		double sweep_rate = manualTurnSweepRate (fs);
		if (turn_left)
			fs->orbit_heading_offset = Orbital_WrapAngle (
					fs->orbit_heading_offset - sweep_rate * dt);
		if (turn_right)
			fs->orbit_heading_offset = Orbital_WrapAngle (
					fs->orbit_heading_offset + sweep_rate * dt);
		stepOrbitLock (fs, dt);
	}
	else if (fs->mode == ORBITAL_MODE_LAGRANGE_LOCK)
	{
		double sweep_rate = manualTurnSweepRate (fs);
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
			int dummy_hop = 0;
			if (!OrbitalSys.plan.valid || OrbitalSys.plan.target_body != ORBITAL_TARGET_RIM)
				computeBestFlightPlan (ORBITAL_TARGET_RIM);
			stepAutopilotWithPlan (fs, ORBITAL_TARGET_RIM, NULL, 0, &dummy_hop, dt, &auto_throttle);
		}
		else if (ORBITAL_TARGET_IS_LAGRANGE (fs->autopilot_target))
		{
			int lidx = ORBITAL_TARGET_LAGRANGE_IDX (fs->autopilot_target);
			const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[lidx];
			double lp_vx = optOrbitingPlanets ? lp->vx : 0.0;
			double lp_vy = optOrbitingPlanets ? lp->vy : 0.0;
			double d_lp = hypot (fs->x - lp->x, fs->y - lp->y);
			double v_lp = hypot (fs->vx - lp_vx, fs->vy - lp_vy);
			if (fs->bounce_timer <= 0.0
					&& d_lp < ORBITAL_LAGRANGE_SNAP_RADIUS
					&& v_lp <= LAGRANGE_SNAP_MAX_SPEED)
			{
				fs->mode = ORBITAL_MODE_LAGRANGE_LOCK;
				fs->lagrange_lock_idx = lidx;
				fs->autopilot_target = ORBITAL_TARGET_NONE;
				OrbitalSys.plan.valid = FALSE;
				stepLagrangeLock (fs, dt);
			}
			else
			{
				int dummy_hop = 0;
				if (!OrbitalSys.plan.valid
						|| OrbitalSys.plan.target_body != fs->autopilot_target)
				{
					computeBestFlightPlan (fs->autopilot_target);
				}
				stepAutopilotWithPlan (fs, fs->autopilot_target,
						NULL, 0, &dummy_hop, dt, &auto_throttle);
			}
		}
		else if (fs->autopilot_target >= 0 && fs->autopilot_target < OrbitalSys.num_bodies)
		{
			int lock_dir = 1;
			if (checkOrbitLockCandidate (fs, fs->autopilot_target, &lock_dir)
					== fs->autopilot_target)
			{
				fs->mode = ORBITAL_MODE_ORBIT_LOCK;
				fs->orbit_lock_body = fs->autopilot_target;
				fs->orbit_settled = FALSE;
				fs->orbit_dir = lock_dir;
				fs->orbit_heading_offset = (M_PI * 0.5) * (double)lock_dir;
				fs->autopilot_target = ORBITAL_TARGET_NONE;
				OrbitalSys.plan.valid = FALSE;
				stepOrbitLock (fs, dt);
			}
			else
			{
				int prev_hop;
				if (!OrbitalSys.plan.valid
						|| OrbitalSys.plan.target_body != fs->autopilot_target)
				{
					computeBestFlightPlan (fs->autopilot_target);
				}
				prev_hop = OrbitalSys.plan.active_hop;
				stepAutopilotWithPlan (fs, fs->autopilot_target,
						OrbitalSys.plan.hops,
						OrbitalSys.plan.num_hops,
						&OrbitalSys.plan.active_hop,
						dt, &auto_throttle);
				if (OrbitalSys.plan.active_hop != prev_hop)
					syncPlanSummary (&OrbitalSys.plan);
			}
		}
		else
		{
			fs->mode = ORBITAL_MODE_MANUAL;
			fs->autopilot_target = ORBITAL_TARGET_NONE;
			OrbitalSys.plan.valid = FALSE;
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
			fs->brake_hold_time += dt;

			if (fs->pending_flip_active && fs->flip_is_return_toggle
					&& fs->brake_hold_time < BRAKE_FLIP_HOLD_TIME)
			{
				/* Quick-tap Down reverse-flip toggle: spin cleanly at max turn speed
				 * without retro-jet / flip-and-burn override; hold main drive until aligned */
				fs->mode = ORBITAL_MODE_MANUAL;
				fs->target_heading = fs->pending_flip_heading;
				stepFlyByWireAttitude (fs, dt);
				if (thrust_up
						&& fabs (Orbital_WrapAngle (fs->pending_flip_heading - fs->heading)) < 0.30)
					fs->throttle = 1.0;
				if (fabs (Orbital_WrapAngle (fs->pending_flip_heading - fs->heading)) < 0.03
						&& fabs (fs->ang_vel) < 0.25)
				{
					fs->pending_flip_active = FALSE;
					fs->flip_is_return_toggle = FALSE;
				}
			}
			else
			{
				double speed = hypot (fs->vx, fs->vy);
				double sweep_rate = shipHeadingSweepRate (fs);
				fs->pending_flip_active = FALSE;
				fs->flip_is_return_toggle = FALSE;
				fs->mode = ORBITAL_MODE_RETRO_BRAKE;

				if (fs->brake_hold_time < BRAKE_FLIP_HOLD_TIME
						&& speed > 12.0 && speed <= RETRO_JET_MAX_SPEED)
				{
					/* Short tap of Down: fire forward-facing retro jets to gently shed speed
					 * WITHOUT flipping the ship around (allow steering if Left/Right held). */
					double retro_a = fs->max_accel * RETRO_JET_ACCEL_RATIO;
					double dv = retro_a * dt;
					double man_rate = manualTurnSweepRate (fs);
					if (turn_left)
						fs->target_heading = Orbital_WrapAngle (fs->target_heading - man_rate * dt);
					if (turn_right)
						fs->target_heading = Orbital_WrapAngle (fs->target_heading + man_rate * dt);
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
					/* Sustained hold of Down (or > RETRO_JET_MAX_SPEED): flip 180 deg retrograde
					 * and fire main thrusters; mark pending_flip_active so releasing Down mid-turn
					 * still completes the full 180-deg turn cleanly at max turn speed! */
					double desired_retro = atan2 (-fs->vy, -fs->vx);
					double slew_err = Orbital_WrapAngle (desired_retro - fs->target_heading);
					double max_slew = sweep_rate * dt;
					double align_err;

					fs->pending_flip_active = TRUE;
					fs->flip_is_return_toggle = FALSE;
					fs->pending_flip_heading = desired_retro;
					fs->flip_base_heading = desired_retro;
					fs->flip_base_latched = TRUE;

					fs->target_heading = Orbital_WrapAngle (
							fs->target_heading + clampd (slew_err, -max_slew, max_slew));
					stepFlyByWireAttitude (fs, dt);
					align_err = fabs (Orbital_WrapAngle (desired_retro - fs->heading));
					if (align_err < 0.03 && fabs (fs->ang_vel) < 0.25)
						fs->pending_flip_active = FALSE;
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
		}
		else
		{
			double sweep_rate = manualTurnSweepRate (fs);

			fs->mode = ORBITAL_MODE_MANUAL;

			if (fs->pending_flip_active)
			{
				fs->target_heading = fs->pending_flip_heading;
			}
			else
			{
				if (turn_left)
					fs->target_heading = Orbital_WrapAngle (fs->target_heading - sweep_rate * dt);
				if (turn_right)
					fs->target_heading = Orbital_WrapAngle (fs->target_heading + sweep_rate * dt);
			}

			if (thrust_up && !fs->pending_flip_active)
				fs->throttle = 1.0;

			/* When coasting manually, check auto Orbit Lock, hands-off Orbit Assist
			 * (after 3s of no directional keys + 3 highlight flashes), and Lagrange Lock */
			if (!thrust_up && !brake_down)
			{
				int lock_dir = 1;
				int filter_body = fs->assist_active ? fs->assist_body : -1;
				int cand = checkOrbitLockCandidate (fs, filter_body, &lock_dir);
				if (cand >= 0)
				{
					fs->mode = ORBITAL_MODE_ORBIT_LOCK;
					fs->orbit_lock_body = cand;
					fs->orbit_settled = FALSE;
					fs->orbit_dir = lock_dir;
					fs->orbit_heading_offset = (M_PI * 0.5) * (double)lock_dir;
					fs->autopilot_target = ORBITAL_TARGET_NONE;
					fs->assist_body = -1;
					fs->assist_flash_timer = 0.0;
					fs->assist_active = FALSE;
					fs->pending_flip_active = FALSE;
					fs->flip_is_return_toggle = FALSE;
					fs->flip_base_latched = FALSE;
					fs->flip_rearm_timer = 0.0;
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
								fs->assist_body, FALSE, dt, &assist_thr);
						/* Gentle micro-adjustment thrust cap for smooth orbit insertion */
						if (assist_thr > 0.48)
							assist_thr = 0.48;
						fs->throttle = assist_thr;
					}
				}
				else
				{
					int lp_idx = (!turn_left && !turn_right)
							? checkLagrangeLockCandidate (fs) : -1;
					if (lp_idx >= 0)
					{
						fs->mode = ORBITAL_MODE_LAGRANGE_LOCK;
						fs->lagrange_lock_idx = lp_idx;
						fs->autopilot_target = ORBITAL_TARGET_NONE;
						fs->assist_body = -1;
						fs->assist_flash_timer = 0.0;
						fs->assist_active = FALSE;
						fs->pending_flip_active = FALSE;
						fs->flip_is_return_toggle = FALSE;
						fs->flip_base_latched = FALSE;
						fs->flip_rearm_timer = 0.0;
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
			{
				stepFlyByWireAttitude (fs, dt);
				if (fs->pending_flip_active)
				{
					double flip_err = fabs (Orbital_WrapAngle (
							fs->pending_flip_heading - fs->heading));
					if (thrust_up && flip_err < 0.30)
						fs->throttle = 1.0;
					if (flip_err < 0.03 && fabs (fs->ang_vel) < 0.25)
					{
						fs->pending_flip_active = FALSE;
						fs->flip_is_return_toggle = FALSE;
					}
				}
			}
		}
	}

	/* 2. Fuel consumption & passive solar-wind / corona / gas-giant matter scoops */
	{
		double effective_accel = fs->max_accel;
		double r_star = (OrbitalSys.num_bodies > 0)
				? hypot (fs->x - OrbitalSys.bodies[0].x, fs->y - OrbitalSys.bodies[0].y)
				: hypot (fs->x, fs->y);
		DWORD max_fuel = GetFuelTankCapacity ();

		if (!optInfiniteFuel && GLOBAL_SIS (FuelOnBoard) == 0 && fs->throttle > 0.0)
			effective_accel *= EMERGENCY_THRUST_RATIO;

		thrust_accel = fs->throttle * effective_accel;

		if (!optInfiniteFuel && fs->throttle > 0.0 && GLOBAL_SIS (FuelOnBoard) > 0)
			OrbitalSys.fuel_accum -= fs->throttle * FUEL_BURN_RATE_PER_SEC * dt;

		if (!optInfiniteFuel && GLOBAL_SIS (FuelOnBoard) < max_fuel)
		{
			double wind_factor = 1.0 / (1.0 + (r_star / 1200.0) * (r_star / 1200.0));
			double corona_bonus = 0.0;
			double gg_bonus = 0.0;
			double rate;
			int i;

			if (OrbitalSys.num_bodies > 0)
			{
				double alt_star = r_star - OrbitalSys.bodies[0].surf_radius;
				double corona_factor;
				if (alt_star < 0.0)
					alt_star = 0.0;
				corona_factor = 1.0 / (1.0 + (alt_star / 260.0) * (alt_star / 260.0));
				corona_bonus = SCOOP_CORONA_BONUS * corona_factor;
			}

			for (i = 1; i < OrbitalSys.num_bodies; ++i)
			{
				const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
				if (b->is_gas_giant)
				{
					double alt_gg = hypot (fs->x - b->x, fs->y - b->y) - b->surf_radius;
					if (alt_gg < 0.0)
						alt_gg = 0.0;
					if (alt_gg < 700.0)
					{
						double gg_factor = 1.0 / (1.0 + (alt_gg / 110.0) * (alt_gg / 110.0));
						double cand = SCOOP_GASGIANT_BONUS * gg_factor;
						if (cand > gg_bonus)
							gg_bonus = cand;
					}
				}
			}

			rate = SCOOP_BASE_RATE + SCOOP_SOLAR_BONUS * wind_factor
					+ corona_bonus + gg_bonus;
			if (fs->scoop_deploy_state == ORBITAL_SCOOP_DEPLOYED)
				rate += SCOOP_DEDICATED_BONUS;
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
			{
				DeltaSISGauges (0, delta, 0);
				if (delta > 0)
				{
					GLOBAL_SIS (ScoopedFuelOnBoard) += (DWORD)delta;
					if (GLOBAL_SIS (ScoopedFuelOnBoard) > GLOBAL_SIS (FuelOnBoard))
						GLOBAL_SIS (ScoopedFuelOnBoard) = GLOBAL_SIS (FuelOnBoard);
				}
			}
		}

		if (fs->scoop_deploy_state == ORBITAL_SCOOP_DEPLOYED
				&& !optInfiniteFuel
				&& GLOBAL_SIS (FuelOnBoard) >= max_fuel)
		{
			fs->scoop_deploy_state = ORBITAL_SCOOP_UNDEPLOYING;
			fs->scoop_deploy_timer = 0.0;
			OrbitalSys.scoop_active = FALSE;
			OrbitalSys.scoop_rate = 0.0;
		}
	}

	/* 3. Integrate position & velocity (when not in Orbit Lock or Lagrange Lock) */
	if (fs->mode != ORBITAL_MODE_ORBIT_LOCK
			&& fs->mode != ORBITAL_MODE_LAGRANGE_LOCK)
	{
		integrateShipVerlet (fs, thrust_accel, dt);
	}

	/* 3b. Advance elapsed clock along the locked-in 30 Hz trajectory AFTER Verlet
	 * integration so (fs->x, fs->y) matches plan.pts[t + dt] synchronously.
	 * Only refresh if the live ship genuinely drifts off the planned curve
	 * (e.g. fuel depletion or external perturbation) — never from high-speed chord sag! */
	if (fs->mode == ORBITAL_MODE_AUTOPILOT && OrbitalSys.plan.valid)
	{
		OrbitalSys.plan.elapsed_sec += dt;
		OrbitalSys.plan_refresh_timer += dt;
		if (OrbitalSys.plan_refresh_timer >= 0.50)
		{
			double dev = planDeviationAtTime (&OrbitalSys.plan,
					fs->x, fs->y, OrbitalSys.plan.elapsed_sec);
			double dev_tol = 40.0 + hypot (fs->vx, fs->vy) * 0.035;
			BOOLEAN past_horizon = (BOOLEAN)(!OrbitalSys.plan.locked_at_end
					&& OrbitalSys.plan.elapsed_sec >= OrbitalSys.plan.eta_sec - 2.0);
			OrbitalSys.plan_refresh_timer = 0.0;
			if (dev > dev_tol || past_horizon)
				refreshActiveFlightPlan ();
		}
	}

	/* 4. Update nearest body, live Bore-Sight target lock, Jump Available, and UQM globals */
	if (OrbitalSys.boresight_mode && fs->mode != ORBITAL_MODE_AUTOPILOT)
	{
		int bs_hit = Orbital_FindBodyAlongHeading (0.095);
		if (bs_hit >= 0)
			OrbitalSys.selected_target = bs_hit;
	}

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
	int cur = OrbitalSys.selected_target;

	OrbitalSys.boresight_mode = FALSE;

	if (OrbitalSys.num_bodies <= 0)
	{
		OrbitalSys.selected_target = ORBITAL_TARGET_RIM;
		return;
	}

	if (ORBITAL_TARGET_IS_LAGRANGE (cur) || cur >= ORBITAL_TARGET_LAGRANGE_BASE)
	{
		OrbitalSys.selected_target = (direction >= 0)
				? ((OrbitalSys.num_bodies > 1) ? 1 : 0)
				: (OrbitalSys.num_bodies - 1);
		return;
	}

	if (cur == ORBITAL_TARGET_NONE)
	{
		int locked = Orbital_GetLockedBody ();
		if (locked >= 0)
			cur = locked;
	}

	if (direction >= 0)
	{
		if (cur == ORBITAL_TARGET_NONE || cur == ORBITAL_TARGET_RIM)
			OrbitalSys.selected_target = 0;
		else if (cur + 1 < OrbitalSys.num_bodies)
			OrbitalSys.selected_target = cur + 1;
		else
			OrbitalSys.selected_target = ORBITAL_TARGET_RIM;
	}
	else
	{
		if (cur == ORBITAL_TARGET_NONE || cur == 0)
			OrbitalSys.selected_target = ORBITAL_TARGET_RIM;
		else if (cur == ORBITAL_TARGET_RIM)
			OrbitalSys.selected_target = OrbitalSys.num_bodies - 1;
		else
			OrbitalSys.selected_target = cur - 1;
	}
}

/* Return the FIRST (nearest) selectable body or Lagrange point along the Flagship's
 * current facing ray (NOT velocity vector): prioritizes direct ray intersections first,
 * then nearest body/Lagrange point inside the tight forward bore-sight cone `max_cone_rad`. */
int
Orbital_FindBodyAlongHeading (double max_cone_rad)
{
	const ORBITAL_SHIP *fs = &OrbitalSys.flagship;
	double hx = cos (fs->heading);
	double hy = sin (fs->heading);
	int best_direct = ORBITAL_TARGET_NONE;
	double best_direct_proj = 1e18;
	int best_cone = ORBITAL_TARGET_NONE;
	double best_cone_proj = 1e18;
	double best_cone_ang = 1e18;
	int i;

	if (!OrbitalSys.initialized)
		return ORBITAL_TARGET_NONE;

	for (i = 0; i < OrbitalSys.num_bodies; ++i)
	{
		const ORBITAL_BODY *b = &OrbitalSys.bodies[i];
		double dx = b->x - fs->x;
		double dy = b->y - fs->y;
		double proj = dx * hx + dy * hy;
		double perp, ang, hit_r;

		if (proj <= 1.0)
			continue;

		perp = fabs (dx * (-hy) + dy * hx);
		hit_r = (b->orbit_radius > b->surf_radius) ? (b->orbit_radius * 1.15) : (b->surf_radius * 1.5);
		if (perp <= hit_r)
		{
			if (proj < best_direct_proj)
			{
				best_direct_proj = proj;
				best_direct = i;
			}
			continue;
		}

		ang = atan2 (perp, proj);
		if (ang <= max_cone_rad)
		{
			/* Pick the FIRST (nearest) body along the facing cone; break close ties by angle */
			if (proj < best_cone_proj * 0.92
					|| (proj <= best_cone_proj * 1.08 && ang < best_cone_ang))
			{
				best_cone_proj = proj;
				best_cone_ang = ang;
				best_cone = i;
			}
		}
	}

	for (i = 0; i < OrbitalSys.num_lagrange; ++i)
	{
		const ORBITAL_LAGRANGE_PT *lp = &OrbitalSys.lagrange[i];
		double dx, dy, proj, perp, ang, hit_r;

		if (fs->mode == ORBITAL_MODE_LAGRANGE_LOCK && fs->lagrange_lock_idx == i)
			continue;

		dx = lp->x - fs->x;
		dy = lp->y - fs->y;
		proj = dx * hx + dy * hy;

		if (proj <= 1.0)
			continue;

		perp = fabs (dx * (-hy) + dy * hx);
		hit_r = ORBITAL_LAGRANGE_SNAP_RADIUS * 1.4;
		if (perp <= hit_r)
		{
			if (proj < best_direct_proj)
			{
				best_direct_proj = proj;
				best_direct = ORBITAL_TARGET_MAKE_LAGRANGE (i);
			}
			continue;
		}

		ang = atan2 (perp, proj);
		if (ang <= max_cone_rad)
		{
			if (proj < best_cone_proj * 0.92
					|| (proj <= best_cone_proj * 1.08 && ang < best_cone_ang))
			{
				best_cone_proj = proj;
				best_cone_ang = ang;
				best_cone = ORBITAL_TARGET_MAKE_LAGRANGE (i);
			}
		}
	}

	if (best_direct >= 0)
		return best_direct;
	return best_cone;
}

void
Orbital_ToggleBoresightMode (void)
{
	OrbitalSys.boresight_mode = (BOOLEAN)!OrbitalSys.boresight_mode;
	if (OrbitalSys.boresight_mode)
	{
		int hit = Orbital_FindBodyAlongHeading (0.095);
		if (hit >= 0)
			OrbitalSys.selected_target = hit;
	}
}

void
Orbital_SetTarget (int body_index, BOOLEAN engage_autopilot)
{
	if (body_index == ORBITAL_TARGET_RIM
			|| (body_index >= 0 && body_index < OrbitalSys.num_bodies)
			|| ORBITAL_TARGET_IS_LAGRANGE (body_index))
	{
		OrbitalSys.boresight_mode = FALSE;
		OrbitalSys.selected_target = body_index;
		if (engage_autopilot && !Orbital_IsScoopOrbitLocked ())
			Orbital_EngageAutopilot ();
	}
}

void
Orbital_EngageAutopilot (void)
{
	if (Orbital_IsScoopOrbitLocked ())
		return;
	if (OrbitalSys.selected_target != ORBITAL_TARGET_RIM
			&& !(OrbitalSys.selected_target >= 0
					&& OrbitalSys.selected_target < OrbitalSys.num_bodies)
			&& !ORBITAL_TARGET_IS_LAGRANGE (OrbitalSys.selected_target))
		return;
	if (OrbitalSys.selected_target == OrbitalSys.flagship.orbit_lock_body
			&& OrbitalSys.flagship.mode == ORBITAL_MODE_ORBIT_LOCK)
		return;
	if (ORBITAL_TARGET_IS_LAGRANGE (OrbitalSys.selected_target)
			&& OrbitalSys.flagship.mode == ORBITAL_MODE_LAGRANGE_LOCK
			&& OrbitalSys.flagship.lagrange_lock_idx
					== ORBITAL_TARGET_LAGRANGE_IDX (OrbitalSys.selected_target))
		return;

	if (OrbitalSys.flagship.mode == ORBITAL_MODE_LAGRANGE_LOCK)
		OrbitalSys.flagship.lagrange_cooldown = LAGRANGE_ESCAPE_COOLDOWN;

	OrbitalSys.flagship.orbit_lock_body = -1;
	OrbitalSys.flagship.orbit_settled = FALSE;
	OrbitalSys.flagship.orbit_heading_offset = 0.0;
	OrbitalSys.flagship.lagrange_lock_idx = -1;
	OrbitalSys.flagship.pending_flip_active = FALSE;
	OrbitalSys.flagship.flip_is_return_toggle = FALSE;
	OrbitalSys.flagship.flip_base_latched = FALSE;
	OrbitalSys.flagship.flip_rearm_timer = 0.0;
	OrbitalSys.flagship.autopilot_target = OrbitalSys.selected_target;
	OrbitalSys.flagship.mode = ORBITAL_MODE_AUTOPILOT;
	computeBestFlightPlan (OrbitalSys.selected_target);
}

void
Orbital_CancelAutopilot (void)
{
	if (OrbitalSys.flagship.mode == ORBITAL_MODE_AUTOPILOT)
	{
		OrbitalSys.flagship.mode = ORBITAL_MODE_MANUAL;
		OrbitalSys.flagship.autopilot_target = ORBITAL_TARGET_NONE;
	}
	OrbitalSys.plan.valid = FALSE;
}

int
Orbital_FindBodyAtWorldPos (double wx, double wy, double pick_radius)
{
	int i;
	int best = ORBITAL_TARGET_NONE;
	double best_d = 1e9;

	for (i = 0; i < OrbitalSys.num_bodies; ++i)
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
			|| OrbitalSys.flagship.orbit_lock_body < 0
			|| OrbitalSys.flagship.orbit_lock_body >= OrbitalSys.num_bodies)
		return ORBITAL_TARGET_NONE;
	return OrbitalSys.flagship.orbit_lock_body;
}

BOOLEAN
Orbital_IsScoopOrbitLocked (void)
{
	return (BOOLEAN)(OrbitalSys.flagship.scoop_deploy_state != ORBITAL_SCOOP_STOWED);
}

BOOLEAN
Orbital_ToggleSolarScoop (void)
{
	ORBITAL_SHIP *fs = &OrbitalSys.flagship;

	if (!OrbitalSys.initialized
			|| fs->mode != ORBITAL_MODE_ORBIT_LOCK
			|| fs->orbit_lock_body != 0)
		return FALSE;

	switch (fs->scoop_deploy_state)
	{
		case ORBITAL_SCOOP_STOWED:
			if (!optInfiniteFuel
					&& GLOBAL_SIS (FuelOnBoard) >= GetFuelTankCapacity ())
				return FALSE;
			fs->scoop_deploy_state = ORBITAL_SCOOP_DEPLOYING;
			fs->scoop_deploy_timer = 0.0;
			return TRUE;
		case ORBITAL_SCOOP_DEPLOYED:
		case ORBITAL_SCOOP_DEPLOYING:
			fs->scoop_deploy_state = ORBITAL_SCOOP_UNDEPLOYING;
			fs->scoop_deploy_timer = 0.0;
			return TRUE;
		case ORBITAL_SCOOP_UNDEPLOYING:
			return TRUE;
	}
	return FALSE;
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
		computeAutopilotCommand (npc, aim_x, aim_y, aim_vx, aim_vy, body_index, FALSE, dt, &throttle);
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

	computeAutopilotCommand (npc, aim_x, aim_y, tvx, tvy, -1, FALSE, dt, &throttle);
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
			-1, FALSE, dt, &throttle);
	stepFlyByWireAttitude (npc, dt);
	npc->throttle = throttle;
	integrateShipVerlet (npc, throttle * npc->max_accel, dt);
}
