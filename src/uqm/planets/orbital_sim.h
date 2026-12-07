/*
 *  Precursor Orbital Mechanics Simulation Core for UQM MegaMod
 *
 *  Implements unified 2D multi-body Newtonian gravity (stationary or orbiting
 *  when optOrbitingPlanets is enabled), fly-by-wire attitude control with real
 *  rotational inertia, automated retrograde flip-and-burn, truly stable
 *  Precursor Orbit Lock, auto-stationary Lagrange Point Lock, Super Melee-style
 *  body bounces, fuel-sipping thrust with passive solar-wind matter scoops,
 *  intra-system low-gravity "Jump Available" detection, and a shared Newtonian
 *  autopilot used by both the Flagship and alien fleets/probes.
 */

#ifndef UQM_PLANETS_ORBITAL_SIM_H_
#define UQM_PLANETS_ORBITAL_SIM_H_

#include "planets.h"

#if defined(__cplusplus)
extern "C" {
#endif

/* Maximum bodies: 1 star + 16 planets + (16 * 4 moons) = 81 */
#define ORBITAL_MAX_BODIES (1 + MAX_PLANETS + (MAX_PLANETS * MAX_MOONS))
#define ORBITAL_MAX_PREDICT_PTS 180
#define ORBITAL_MAX_PLAN_PTS 256
#define ORBITAL_MAX_PLAN_HOPS 2
#define ORBITAL_MAX_LAGRANGE_PTS 96
#define ORBITAL_LAGRANGE_SNAP_RADIUS 45.0 /* Tight Lagrange capture radius matching visual ring (OU) */
#define ORBITAL_MAX_NPCS 64

/* Expansive solar-system scale multiplier over legacy UQM's 4096-unit map.
 * Planets sit far apart so engines execute real long acceleration & flip-and-burn
 * deceleration arcs while keeping inter-planet travel brisk and punchy. */
#define ORBITAL_WORLD_SCALE 4.0
#define ORBITAL_SYSTEM_RADIUS ((double)MAX_ZOOM_RADIUS * ORBITAL_WORLD_SCALE)

/* Special target indices */
#define ORBITAL_TARGET_NONE (-1)
#define ORBITAL_TARGET_RIM  (-2)
#define ORBITAL_TARGET_LAGRANGE_BASE 1000
#define ORBITAL_TARGET_IS_LAGRANGE(t) \
	((t) >= ORBITAL_TARGET_LAGRANGE_BASE \
	 && (t) < ORBITAL_TARGET_LAGRANGE_BASE + OrbitalSys.num_lagrange)
#define ORBITAL_TARGET_LAGRANGE_IDX(t) ((t) - ORBITAL_TARGET_LAGRANGE_BASE)
#define ORBITAL_TARGET_MAKE_LAGRANGE(idx) (ORBITAL_TARGET_LAGRANGE_BASE + (idx))

typedef enum
{
	ORBITAL_BODY_STAR = 0,
	ORBITAL_BODY_PLANET,
	ORBITAL_BODY_MOON
} ORBITAL_BODY_KIND;

typedef enum
{
	ORBITAL_MODE_MANUAL = 0,
	ORBITAL_MODE_RETRO_BRAKE,
	ORBITAL_MODE_ORBIT_LOCK,
	ORBITAL_MODE_LAGRANGE_LOCK,
	ORBITAL_MODE_AUTOPILOT
} ORBITAL_FLIGHT_MODE;

typedef enum
{
	ORBITAL_SCOOP_STOWED = 0,
	ORBITAL_SCOOP_DEPLOYING,
	ORBITAL_SCOOP_DEPLOYED,
	ORBITAL_SCOOP_UNDEPLOYING
} ORBITAL_SCOOP_STATE;

#define ORBITAL_SCOOP_DEPLOY_SEC    10.0
#define ORBITAL_SCOOP_UNDEPLOY_SEC  15.0

typedef struct
{
	ORBITAL_BODY_KIND kind;
	int index;              /* Index in ORBITAL_SYSTEM.bodies[] */
	int parent_index;       /* -1 for star, 0 for planet, planet body idx for moon */
	int planet_idx;         /* 0..NumPlanets-1 for planet or its moons; -1 for star */
	int moon_idx;           /* 0..NumMoons-1 for moon; -1 otherwise */

	double x, y;            /* World position in OU */
	double vx, vy;          /* Instantaneous orbital velocity in OU/s (0 when stationary) */
	double base_angle;      /* Starting orbital angle (radians) */
	double orb_omega;       /* Angular velocity (rad/s) when optOrbitingPlanets is enabled */
	double orbit_dist;      /* Visual orbital radius around parent */
	double mu;              /* Gravitational parameter G*M (OU^3 / s^2) */
	double surf_radius;     /* Physical collision radius (OU) */
	double orbit_radius;    /* Ideal stable circular orbit radius (OU) */
	double orbit_min;       /* Inner capture band radius (OU) */
	double orbit_max;       /* Outer capture band radius (OU) */
	double softening;       /* Gravitational softening length (OU) */

	BOOLEAN is_special;     /* Starbase, Sa-Matra, destroyed starbase, etc. */
	BOOLEAN is_gas_giant;
	BOOLEAN is_shielded;
	Color orbit_color;
	Color fill_color;

	/* Texture / icon rendering metadata */
	SIZE moon_diam;         /* Native textured sphere diameter (for cleanup & scaling) */
	BOOLEAN owns_orbit_tex; /* TRUE for moons whose PLANET_ORBIT is owned in desc_copy */
	BYTE special_frame_idx; /* Index in SpaceJunkFrame when is_special == TRUE */
	FRAME cached_frame;     /* Cached RescaleFrame when drawn larger than native */
	FRAME cached_overlay;   /* Cached RescaleFrame for rings / overlay */
	int cached_diam;        /* Pixel diameter of cached_frame */
	int cached_rot_idx;     /* Last rotPointIndex baked into cached_frame */

	PLANET_DESC desc_copy;  /* Preserved descriptor & moon texture orbit struct */
	PLANET_DESC *pLiveDesc; /* Pointer to SunDesc[0] or PlanetDesc[i] (NULL for moons) */
	char label[32];         /* Display label e.g. "PLANET III", "III-a", "STARBASE" */
} ORBITAL_BODY;

typedef struct
{
	double x, y;
	double vx, vy;          /* Co-orbital velocity of the Lagrange point (OU/s) */
	int body_a;             /* Usually star or planet */
	int body_b;             /* Usually planet or moon */
	BYTE kind;              /* 1=L1, 2=L2, 4=L4, 5=L5 */
} ORBITAL_LAGRANGE_PT;

typedef struct
{
	double x, y;
	double vx, vy;
	double heading;         /* Physical hull facing (radians, 0 = +X, +CW screen Y) */
	double target_heading;  /* Fly-by-wire locked heading angle (radians) */
	double ang_vel;         /* Physical angular velocity (rad/s) */

	double max_accel;       /* Main thruster max linear acceleration (OU/s^2) */
	double max_ang_accel;   /* Turning jets max angular acceleration (rad/s^2) */
	double mass_factor;     /* Hull weight / inertia multiplier */

	double throttle;        /* 0.0 .. 1.0 active main engine output */
	int rcs_cmd;            /* -1 = CW puff, 0 = none, +1 = CCW puff */
	BOOLEAN retro_rcs_firing; /* TRUE when forward retro jets are braking on short Down tap */
	double brake_hold_time;   /* Duration Down has been held (<0.35s = front jets, >=0.35s = flip) */
	double turn_hold_time;    /* Duration Left/Right has been continuously held (sec) */
	int turn_hold_dir;        /* -1 = left, 0 = none, +1 = right */
	BOOLEAN prev_brake_down;  /* Previous frame Down state for quick-tap edge detection */
	double flip_rearm_timer;  /* Quick-tap Down 180-deg reverse-flip rearm window (sec) */
	BOOLEAN pending_flip_active; /* TRUE while executing a max-speed 180-deg flip */
	BOOLEAN flip_is_return_toggle; /* TRUE for quick-tap return flip; FALSE for flip-and-burn completion */
	BOOLEAN flip_base_latched;   /* TRUE when flip_base_heading was latched from flip-and-burn desired_retro */
	double pending_flip_heading; /* Target heading of the active flip (rad) */
	double flip_base_heading;    /* Base heading recorded at complete stop for +/-pi toggling */
	BOOLEAN flip_toggled_state;  /* FALSE = flip_base_heading, TRUE = flip_base_heading + pi */
	BOOLEAN retro_holding;  /* TRUE when Down is holding stationary position */
	BOOLEAN orbit_settled;  /* TRUE once Orbit Lock has settled (zero continual thrust) */
	double orbit_angle;     /* Exact Keplerian angle while settled in Orbit Lock */
	double orbit_heading_offset; /* Desired heading offset relative to orbital tangent */
	double bounce_timer;    /* Brief timer after Super Melee-style bounce */

	ORBITAL_FLIGHT_MODE mode;
	int orbit_lock_body;    /* Body index when in Orbit Lock, else -1 */
	int orbit_dir;          /* +1 or -1 orbital circulation direction */
	int lagrange_lock_idx;  /* Index into lagrange[] when in LAGRANGE_LOCK, else -1 */
	double lagrange_cooldown; /* Brief cooldown after breaking out of L1 lock (sec) */
	int autopilot_target;   /* Body index, ORBITAL_TARGET_RIM, or ORBITAL_TARGET_NONE */

	/* Hands-off approach orbit-insertion assist (triggers after 3s idle + 3 flashes) */
	double manual_idle_time;   /* Seconds since last directional/manual flight input */
	int assist_body;           /* Candidate body highlighted for orbit assist (-1 = none) */
	double assist_flash_timer; /* Elapsed seconds in 3-flash countdown (0..1.5s) */
	BOOLEAN assist_active;     /* TRUE once 3 flashes complete & micro-adjusting */

	/* Dedicated Solar Scoop mode (only in Solar Orbit around bodies[0]) */
	ORBITAL_SCOOP_STATE scoop_deploy_state;
	double scoop_deploy_timer; /* elapsed sec in DEPLOYING (0..10) or UNDEPLOYING (0..15) */
} ORBITAL_SHIP;

typedef struct
{
	BOOLEAN active;
	void *group_key;        /* Pointer to IP_GROUP for stable identity */
	FRAME icon_frame;       /* Current rotated/tumbling UQM species icon frame */
	BOOLEAN is_probe;
	ORBITAL_SHIP ship;
} ORBITAL_NPC_SLOT;

typedef struct
{
	double x, y;
	BOOLEAN in_capture_band;
	BOOLEAN will_collide;
} ORBITAL_PREDICT_PT;

typedef struct
{
	double x, y;
	double t;                   /* Elapsed seconds from plan creation */
} ORBITAL_PLAN_PT;

typedef struct
{
	int body_idx;               /* Gravity-assist body index (0 = Star, >= 1 = Planet/Gas Giant) */
	int flank;                  /* +1 (CCW) or -1 (CW) flyby flank */
	double peri_r;              /* Lambert/MGA-solved periapsis radius from body center (OU) */
	double peri_ux, peri_uy;    /* Unit vector from body center to periapsis (0,0 = dynamic) */
	double exit_speed;          /* Target Oberth periapsis speed (OU/s, <=0 = auto) */
	double eta;                 /* Predicted seconds until this flyby periapsis */
	double x, y;                /* Predicted world coords of periapsis (before body arrives!) */
	BOOLEAN passed;             /* TRUE once flagship has swung past this hop */
} ORBITAL_SLINGSHOT_HOP;

/* Multi-candidate predictive AI autopilot trajectory plan solved via Izzo (2015)
 * Lambert transfers + Patched-Conics Powered Gravity-Assist (1-hop & 2-hop MGA)
 * + full N-body moving-orbit verification. */
typedef struct
{
	BOOLEAN valid;
	BOOLEAN locked_at_end;
	BOOLEAN slingshot_passed;       /* TRUE when all planned slingshot hops are completed */
	BOOLEAN lambert_solved;         /* TRUE when Lambert/MGA contributed optimal hop parameters */
	int target_body;
	int num_hops;                   /* 0 = Direct, 1 = single slingshot, 2 = 2-hop MGA chain */
	int active_hop;                 /* Index of current pending hop (0..num_hops-1) */
	ORBITAL_SLINGSHOT_HOP hops[ORBITAL_MAX_PLAN_HOPS];
	/* Convenience summary of primary (first/active) slingshot for HUD/minimap */
	int slingshot_body;             /* -1 = Direct, >= 0 = active/first gravity-assist body */
	int slingshot_flank;            /* +1 (CCW) or -1 (CW) */
	double slingshot_x, slingshot_y;/* Predicted slingshot periapsis world coords */
	double slingshot_eta;           /* Seconds until slingshot periapsis */
	double intercept_x, intercept_y;/* Predicted target body coords at insertion */
	double eta_sec;                 /* Predicted total seconds from plan start to Orbit Lock */
	double elapsed_sec;             /* Live seconds elapsed since this plan was computed */
	double direct_eta_sec;          /* Direct path ETA for comparison */
	int candidates_tested;
	int replan_count;               /* Number of mid-flight refreshes triggered by drift */
	int num_pts;
	ORBITAL_PLAN_PT pts[ORBITAL_MAX_PLAN_PTS];
} ORBITAL_FLIGHT_PLAN;

typedef struct
{
	BOOLEAN initialized;
	STAR_DESC *star_ptr;    /* Current star to detect system changes */
	double sim_time;        /* Elapsed inner-system orbital time (s) */
	SIZE planet_tex_diam;   /* Native planet sphere diameter allocated for FreeSolarSys */

	int num_bodies;
	ORBITAL_BODY bodies[ORBITAL_MAX_BODIES];

	int num_lagrange;
	ORBITAL_LAGRANGE_PT lagrange[ORBITAL_MAX_LAGRANGE_PTS];

	ORBITAL_SHIP flagship;
	int selected_target;    /* Currently targeted body index (or RIM / NONE) */
	BOOLEAN boresight_mode; /* When TRUE, continuously lock onto first body along heading */
	double manual_turn_optics_scale; /* >=1.0 telephoto optics scale from Bridge View zoom (1.0 default) */
	int nearest_body;       /* Closest planet/moon body index */
	double nearest_dist;

	/* Jump & fuel status */
	BOOLEAN jump_available; /* TRUE when |a_grav| < threshold or past rim or Lagrange lock */
	double local_grav_mag;
	double fuel_accum;      /* Fractional fuel accumulator (raw SIS fuel units) */
	BOOLEAN scoop_active;
	double scoop_rate;

	/* Live gravity-projected trajectory for HUD */
	int num_predict;
	ORBITAL_PREDICT_PT predict[ORBITAL_MAX_PREDICT_PTS];
	BOOLEAN predict_capture_ready;

	/* Predictive AI autopilot full-path flight plan (shown as dotted line) */
	ORBITAL_FLIGHT_PLAN plan;
	double plan_refresh_timer;

	/* Persistent state across Scan/Lander or Super Melee reentry */
	BOOLEAN saved_valid;
	STAR_DESC *saved_star;
	ORBITAL_SHIP saved_flagship;
	int saved_selected_target;
	int exit_orbit_and_cycle; /* +1/-1 when Tab/Shift+Tab pressed in Planet Scan/Orbit menu */

	/* Newtonian physics slots for alien IP groups */
	ORBITAL_NPC_SLOT npcs[ORBITAL_MAX_NPCS];
} ORBITAL_SYSTEM;

extern ORBITAL_SYSTEM OrbitalSys;

/* WORLD_TYPE_SPECIAL and PLANET_SHIELDED share bit 0x80 in UQM's plandata.h!
 * Distinguish actual orbital stations from Slave-Shielded planets (e.g. Earth). */
static inline BOOLEAN
Orbital_IsSpecialStation (BYTE data_index)
{
	return (BOOLEAN)(data_index == HIERARCHY_STARBASE
			|| data_index == SA_MATRA
			|| data_index == DESTROYED_STARBASE
			|| data_index == PRECURSOR_STARBASE);
}

static inline BOOLEAN
Orbital_IsShieldedPlanet (BYTE data_index)
{
	return (BOOLEAN)((data_index & PLANET_SHIELDED) != 0
			&& !Orbital_IsSpecialStation (data_index));
}

/* Lifecycle */
void Orbital_InitSystem (BOOLEAN reentry);
void Orbital_AttachBodyTexture (int body_index, PLANET_ORBIT orbit_tex, SIZE diam);
void Orbital_ResetSavedState (void);
void Orbital_SaveStateForTransition (void);
void Orbital_FreeSystem (void);

/* Characteristics & physics */
void Orbital_UpdateFlagshipCharacteristics (void);
void Orbital_StepBodies (double dt);
void Orbital_ComputeGravity (double x, double y, double *ax, double *ay);
double Orbital_WrapAngle (double a);

/* Izzo (2015) 2D Lambert Problem solver in central gravity mu:
 * Solves for departure (v1x, v1y) and arrival (v2x, v2y) velocities transferring
 * from (r1x, r1y) to (r2x, r2y) in time-of-flight tof (> 0).
 * dir_sign = +1 for CCW transfer, -1 for CW transfer. Returns TRUE on success. */
BOOLEAN Orbital_SolveLambert2D (double r1x, double r1y, double r2x, double r2y,
		double tof, double mu, int dir_sign,
		double *v1x, double *v1y, double *v2x, double *v2y);

/* Main per-frame simulation step (dt = 1/30 s) */
void Orbital_StepFlagship (double dt,
		BOOLEAN turn_left, BOOLEAN turn_right,
		BOOLEAN thrust_up, BOOLEAN brake_down);

/* Target selection & autopilot helpers */
void Orbital_CycleTarget (int direction);
int Orbital_FindBodyAlongHeading (double max_cone_rad);
void Orbital_ToggleBoresightMode (void);
void Orbital_SetTarget (int body_index, BOOLEAN engage_autopilot);
void Orbital_EngageAutopilot (void);
void Orbital_CancelAutopilot (void);
int Orbital_FindBodyAtWorldPos (double wx, double wy, double pick_radius);
int Orbital_FindBodyByPlanetMoon (int planet_idx, int moon_idx);

/* Syncing with vanilla UQM orbital entry (Scan/Lander & story scripts) */
PLANET_DESC *Orbital_PrepareOrbitEntry (int body_index);
BOOLEAN Orbital_CanEnterOrbit (void);
int Orbital_GetLockedBody (void);
BOOLEAN Orbital_ToggleSolarScoop (void);
BOOLEAN Orbital_IsScoopOrbitLocked (void);

/* Shared Newtonian AI stepping for alien IP fleets & probes */
void Orbital_ClearNpcs (void);
ORBITAL_SHIP *Orbital_GetOrCreateNpc (void *group_key,
		double init_x, double init_y, double race_speed_scale);
void Orbital_SetNpcIcon (void *group_key, FRAME icon_frame, BOOLEAN is_probe);
void Orbital_StepNpcTowardBody (ORBITAL_SHIP *npc, int body_index, double dt);
void Orbital_StepNpcInterceptPoint (ORBITAL_SHIP *npc,
		double tx, double ty, double tvx, double tvy, double dt);
void Orbital_StepNpcFlee (ORBITAL_SHIP *npc, double dt);

#if defined(__cplusplus)
}
#endif

#endif /* UQM_PLANETS_ORBITAL_SIM_H_ */
